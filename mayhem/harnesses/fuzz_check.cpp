// JSON problem with vehicle `steps` -> Input::check (CLI: `vroom -c -i problem.json`),
// the GLPK-based ETA/violation checker.
#include "fuzz_json_common.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  return run_json_problem(data, size, Mode::CHECK);
}
