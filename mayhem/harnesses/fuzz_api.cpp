// libvroom public C++ API (as in libvroom_examples/libvroom.cpp): build a
// problem with a custom matrix through Input::add_vehicle/add_job/
// add_shipment/set_*_matrix, then Input::solve. Bypasses JSON syntax so the
// fuzzer spends its time in the heuristics and local-search operators.
#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <fuzzer/FuzzedDataProvider.h>

#include "structures/vroom/input/input.h"
#include "structures/vroom/job.h"
#include "structures/vroom/vehicle.h"
#include "utils/exception.h"
#include "utils/output_json.h"

namespace {

vroom::Amount make_amount(FuzzedDataProvider& fdp, unsigned size, int64_t max) {
  vroom::Amount a(size);
  for (unsigned i = 0; i < size; ++i) {
    a[i] = fdp.ConsumeIntegralInRange<int64_t>(0, max);
  }
  return a;
}

vroom::Skills make_skills(FuzzedDataProvider& fdp) {
  vroom::Skills s;
  const unsigned n = fdp.ConsumeIntegralInRange<unsigned>(0, 2);
  for (unsigned i = 0; i < n; ++i) {
    s.insert(fdp.ConsumeIntegralInRange<vroom::Skill>(0, 3));
  }
  return s;
}

std::vector<vroom::TimeWindow> make_tws(FuzzedDataProvider& fdp) {
  std::vector<vroom::TimeWindow> tws;
  const unsigned n = fdp.ConsumeIntegralInRange<unsigned>(0, 2);
  for (unsigned i = 0; i < n; ++i) {
    const auto a = fdp.ConsumeIntegralInRange<vroom::UserDuration>(0, 20000);
    const auto b = fdp.ConsumeIntegralInRange<vroom::UserDuration>(0, 20000);
    tws.emplace_back(a, b); // the ctor validates start <= end itself
  }
  if (tws.empty()) {
    tws.emplace_back();
  }
  return tws;
}

std::optional<vroom::Location> maybe_location(FuzzedDataProvider& fdp,
                                              vroom::Index n) {
  if (!fdp.ConsumeBool()) {
    return std::nullopt;
  }
  return vroom::Location(fdp.ConsumeIntegralInRange<vroom::Index>(0, n - 1));
}

} // namespace

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  FuzzedDataProvider fdp(data, size);
  try {
    vroom::Input input(vroom::io::Servers{}, vroom::ROUTER::OSRM, false);

    const auto n = fdp.ConsumeIntegralInRange<vroom::Index>(1, 12);
    const unsigned amount_size = fdp.ConsumeIntegralInRange<unsigned>(0, 3);

    vroom::Matrix<vroom::UserDuration> durations(n);
    for (vroom::Index i = 0; i < n; ++i) {
      for (vroom::Index j = 0; j < n; ++j) {
        durations[i][j] =
          (i == j) ? 0 : fdp.ConsumeIntegralInRange<vroom::UserDuration>(0, 5000);
      }
    }
    const bool with_costs = fdp.ConsumeBool();
    vroom::Matrix<vroom::UserCost> costs(n);
    if (with_costs) {
      for (vroom::Index i = 0; i < n; ++i) {
        for (vroom::Index j = 0; j < n; ++j) {
          costs[i][j] = fdp.ConsumeIntegralInRange<vroom::UserCost>(0, 5000);
        }
      }
    }

    const unsigned nb_vehicles = fdp.ConsumeIntegralInRange<unsigned>(1, 3);
    for (unsigned v = 0; v < nb_vehicles; ++v) {
      auto start = maybe_location(fdp, n);
      auto end = maybe_location(fdp, n);
      if (!start && !end) {
        start = vroom::Location(0);
      }
      std::vector<vroom::Break> breaks;
      const unsigned nb_breaks = fdp.ConsumeIntegralInRange<unsigned>(0, 2);
      for (unsigned b = 0; b < nb_breaks; ++b) {
        std::optional<vroom::Amount> max_load;
        if (fdp.ConsumeBool()) {
          max_load = make_amount(fdp, amount_size, 20);
        }
        breaks.emplace_back(100 * v + b,
                            make_tws(fdp),
                            fdp.ConsumeIntegralInRange<vroom::UserDuration>(0, 2000),
                            "",
                            max_load);
      }
      const auto tws = make_tws(fdp);
      input.add_vehicle(vroom::Vehicle(v,
                                       start,
                                       end,
                                       vroom::DEFAULT_PROFILE,
                                       make_amount(fdp, amount_size, 20),
                                       make_skills(fdp),
                                       tws.front(),
                                       breaks));
    }

    const unsigned nb_jobs = fdp.ConsumeIntegralInRange<unsigned>(0, 10);
    vroom::Id next_id = 1;
    for (unsigned j = 0; j < nb_jobs; ++j) {
      const vroom::Location loc(fdp.ConsumeIntegralInRange<vroom::Index>(0, n - 1));
      const auto setup = fdp.ConsumeIntegralInRange<vroom::UserDuration>(0, 600);
      const auto service = fdp.ConsumeIntegralInRange<vroom::UserDuration>(0, 1200);
      const auto skills = make_skills(fdp);
      const auto priority = fdp.ConsumeIntegralInRange<vroom::Priority>(0, 100);
      if (fdp.ConsumeIntegralInRange<unsigned>(0, 3) == 0) {
        // Shipment: pickup + delivery with the same amount.
        const auto amount = make_amount(fdp, amount_size, 10);
        const vroom::Location dloc(fdp.ConsumeIntegralInRange<vroom::Index>(0, n - 1));
        const vroom::Job pickup(next_id++, vroom::JOB_TYPE::PICKUP, loc, setup,
                                service, amount, skills, priority, make_tws(fdp));
        const vroom::Job delivery(next_id++, vroom::JOB_TYPE::DELIVERY, dloc,
                                  setup, service, amount, skills, priority,
                                  make_tws(fdp));
        input.add_shipment(pickup, delivery);
      } else {
        const auto delivery = make_amount(fdp, amount_size, 10);
        const auto pickup = make_amount(fdp, amount_size, 10);
        input.add_job(vroom::Job(next_id++, loc, setup, service, delivery,
                                 pickup, skills, priority, make_tws(fdp)));
      }
    }

    input.set_durations_matrix(vroom::DEFAULT_PROFILE, std::move(durations));
    if (with_costs) {
      input.set_costs_matrix(vroom::DEFAULT_PROFILE, std::move(costs));
    }

    const vroom::Solution sol = input.solve(/*exploration_level=*/0,
                                            /*nb_thread=*/1);
    auto doc = vroom::io::to_json(sol, input.report_distances());
    (void)doc;
  } catch (const std::exception&) {
    // vroom::Exception (InputException etc.) derives from std::exception.
  }
  return 0;
}
