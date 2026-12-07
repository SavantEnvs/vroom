// Shared body of the JSON-problem harnesses: the same path as the CLI
// (src/main.cpp): io::parse -> Input::solve / Input::check -> io::to_json.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>

#include "structures/vroom/input/input.h"
#include "utils/exception.h"
#include "utils/input_parser.h"
#include "utils/output_json.h"

enum class Mode { SOLVE, CHECK };

static inline int run_json_problem(const uint8_t* data, size_t size, Mode mode) {
  const std::string problem(reinterpret_cast<const char*>(data), size);
  try {
    // No routing servers: inputs without custom matrices fail with
    // "Invalid profile" instead of opening a socket, as the CLI would with no
    // reachable router.
    vroom::Input input(vroom::io::Servers{}, vroom::ROUTER::OSRM, false);
    vroom::io::parse(input, problem, /*geometry=*/false);
    const vroom::Solution sol = (mode == Mode::SOLVE)
                                  ? input.solve(/*exploration_level=*/0,
                                                /*nb_thread=*/1)
                                  : input.check(/*nb_thread=*/1);
    auto doc = vroom::io::to_json(sol, input.report_distances());
    (void)doc;
  } catch (const std::exception&) {
    // vroom::Exception derives from std::exception; main.cpp reports both
    // as an error JSON and exits non-zero, which is not a crash.
  }
  return 0;
}
