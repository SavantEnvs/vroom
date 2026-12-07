// JSON problem -> Input::solve (CLI: `vroom -i problem.json`).
#include "fuzz_json_common.h"

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
  return run_json_problem(data, size, Mode::SOLVE);
}
