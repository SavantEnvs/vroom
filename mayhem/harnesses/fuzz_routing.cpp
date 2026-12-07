// Routing-server HTTP response -> HttpWrapper::get_matrices / add_geometry
// (CLI: `vroom -r osrm|ors|valhalla -g -i problem.json` against a server).
//
// The routing server is a network peer: VROOM sends it a matrix query and,
// with geometry on, one route query per vehicle route, and parses what comes
// back (routing/http_wrapper.cpp, osrm_routed / ors / valhalla wrappers,
// polylineencoder for Valhalla shapes). HttpWrapper::run_query is not
// virtual, so the harness runs a real loopback HTTP server: VROOM connects to
// it through its own asio code, exactly as it would to a remote router.
//
// Input layout: byte 0 picks the router (OSRM GET, OSRM POST, ORS, Valhalla);
// the remaining bytes are the HTTP response body served to EVERY query of
// this input (matrix and route queries alike). The problem itself is fixed:
// one vehicle, two jobs, four distinct coordinates, geometry requested.
//
// State kept across inputs: the listening socket and its accept thread. The
// only thing they serve is g_body, which is replaced at the start of every
// input, so each input's result depends only on that input.
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "structures/vroom/input/input.h"
#include "utils/exception.h"
#include "utils/input_parser.h"
#include "utils/output_json.h"

namespace {

std::mutex g_mutex;
std::string g_body;
std::string g_port;

// Read one HTTP request (headers, then Content-Length bytes of body if any)
// so the client never sees a reset before it has finished writing.
void read_request(int fd) {
  std::string req;
  char buf[4096];
  std::size_t header_end = std::string::npos;
  while (header_end == std::string::npos) {
    const ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) {
      return;
    }
    req.append(buf, static_cast<std::size_t>(n));
    header_end = req.find("\r\n\r\n");
  }
  std::size_t want = 0;
  const char* cl = "Content-Length: ";
  if (const auto p = req.find(cl); p != std::string::npos && p < header_end) {
    want = std::strtoul(req.c_str() + p + std::strlen(cl), nullptr, 10);
  }
  std::size_t have = req.size() - (header_end + 4);
  while (have < want) {
    const ssize_t n = recv(fd, buf, sizeof(buf), 0);
    if (n <= 0) {
      return;
    }
    have += static_cast<std::size_t>(n);
  }
}

void serve(int lfd) {
  for (;;) {
    const int fd = accept(lfd, nullptr, nullptr);
    if (fd < 0) {
      continue;
    }
    read_request(fd);
    std::string body;
    {
      const std::scoped_lock lock(g_mutex);
      body = g_body;
    }
    std::string resp = "HTTP/1.1 200 OK\r\nContent-Type: application/json\r\n"
                       "Connection: close\r\nContent-Length: " +
                       std::to_string(body.size()) + "\r\n\r\n" + body;
    std::size_t off = 0;
    while (off < resp.size()) {
      const ssize_t n =
        send(fd, resp.data() + off, resp.size() - off, MSG_NOSIGNAL);
      if (n <= 0) {
        break;
      }
      off += static_cast<std::size_t>(n);
    }
    shutdown(fd, SHUT_WR);
    // Drain until the client closes, then close our end.
    char buf[256];
    while (recv(fd, buf, sizeof(buf), 0) > 0) {
    }
    close(fd);
  }
}

void start_server() {
  const int lfd = socket(AF_INET, SOCK_STREAM, 0);
  if (lfd < 0) {
    std::abort();
  }
  const int one = 1;
  setsockopt(lfd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  addr.sin_port = 0; // ephemeral
  socklen_t len = sizeof(addr);
  if (bind(lfd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0 ||
      listen(lfd, 16) != 0 ||
      getsockname(lfd, reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
    std::abort(); // no loopback: the target cannot work at all
  }
  g_port = std::to_string(ntohs(addr.sin_port));
  std::thread(serve, lfd).detach();
}

// Coordinates only, so VROOM must ask the routing server for the matrix;
// "-g" (geometry) makes it also ask for each route's legs and geometry.
const char* const PROBLEM = R"({
  "vehicles": [{"id": 1, "start": [2.35044, 48.71764], "end": [2.41808, 49.22619]}],
  "jobs": [{"id": 1, "location": [1.98935, 48.701]},
           {"id": 2, "location": [2.03655, 48.61128]}]
})";

constexpr vroom::ROUTER ROUTERS[] = {vroom::ROUTER::OSRM,
                                     vroom::ROUTER::OSRM_POST,
                                     vroom::ROUTER::ORS,
                                     vroom::ROUTER::VALHALLA};

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  static std::once_flag started;
  std::call_once(started, start_server);
  const vroom::ROUTER router = (size > 0) ? ROUTERS[data[0] % 4] : ROUTERS[0];
  {
    const std::scoped_lock lock(g_mutex);
    g_body = (size > 0) ? std::string(reinterpret_cast<const char*>(data + 1),
                                      size - 1)
                        : std::string();
  }
  try {
    vroom::io::Servers servers;
    servers.emplace("car", vroom::Server("127.0.0.1", g_port));
    vroom::Input input(servers, router, false);
    vroom::io::parse(input, PROBLEM, /*geometry=*/true);
    const vroom::Solution sol =
      input.solve(/*exploration_level=*/0, /*nb_thread=*/1);
    auto doc = vroom::io::to_json(sol, input.report_distances());
    (void)doc;
  } catch (const std::exception&) {
    // RoutingException / InputException: main.cpp reports these as an error
    // JSON and exits non-zero, which is not a crash.
  }
  return 0;
}
