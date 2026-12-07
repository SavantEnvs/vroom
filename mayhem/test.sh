#!/usr/bin/env bash
#
# mayhem/test.sh — RUN this repo's OWN functional test suite (already built by mayhem/build.sh).
# exit 0 = pass. EDIT per repo. PATCH-grade oracle: after an agent patches the source, the grader
# rebuilds (build.sh) then runs this. DELETE this file if the repo has no meaningful tests.
#
# IMPORTANT:
#  * Must assert BEHAVIOR/OUTPUT, not just exit status. The oracle has to check asserted values /
#    golden-output diffs / known-answer results — so a PATCH that "fixes" a bug by making the program
#    exit(0) (or any no-op) FAILS here. Running inputs and checking only "exit 0 / didn't crash" is
#    NOT a functional test (it's trivially reward-hackable) — use the project's real assertion suite.
#  * Do NOT build here — mayhem/build.sh already compiled the test suite (with the project's normal
#    flags). This script only RUNS the pre-built tests and reports counts. If the test runner is
#    missing, that's a build.sh bug — fail loudly rather than silently rebuilding.
#  * REQUIRED OUTPUT — a CTRF (https://ctrf.io) summary so Mayhem/the PATCH grader reads the counts:
#      - writes a CTRF JSON report to ${CTRF_REPORT:-$SRC/ctrf-report.json}, and
#      - prints a one-line `CTRF {...}` marker to stdout (same JSON, compact).
#    Only `results.summary` (with tests/passed/failed/pending/skipped/other) is required.
#    Use the emit_ctrf helper below; it computes tests = passed+failed+skipped and sets the exit
#    code (0 iff failed==0). Map your framework's output to passed/failed/skipped.
set -uo pipefail
[ -n "${SOURCE_DATE_EPOCH:-}" ] || unset SOURCE_DATE_EPOCH
: "${MAYHEM_JOBS:=$(nproc)}"   # build parallelism; env-overridable, falls back to nproc (use -j"$MAYHEM_JOBS")
cd "$SRC"

# emit_ctrf <tool> <passed> <failed> [skipped] [pending] [other]
# Writes a CTRF report (file + stdout `CTRF {...}` marker) and returns non-zero iff failed>0.
emit_ctrf() {
  local tool="$1" passed="$2" failed="$3" skipped="${4:-0}" pending="${5:-0}" other="${6:-0}"
  local tests=$(( passed + failed + skipped + pending + other ))
  cat > "${CTRF_REPORT:-$SRC/ctrf-report.json}" <<JSON
{
  "results": {
    "tool": { "name": "$tool" },
    "summary": {
      "tests": $tests,
      "passed": $passed,
      "failed": $failed,
      "pending": $pending,
      "skipped": $skipped,
      "other": $other
    }
  }
}
JSON
  printf 'CTRF {"results":{"tool":{"name":"%s"},"summary":{"tests":%d,"passed":%d,"failed":%d,"pending":%d,"skipped":%d,"other":%d}}}\n' \
    "$tool" "$tests" "$passed" "$failed" "$pending" "$skipped" "$other"
  [ "$failed" -eq 0 ]
}

# Upstream ships no unit-test suite; its documented known answers are the docs/example_*_sol.json
# solutions. This runs the normally-built CLI (bin/vroom-oracle, from build.sh) on known problems and
# asserts the solution values (costs, step order, arrivals, unassigned counts, error codes).
VROOM="$SRC/bin/vroom-oracle"
[ -x "$VROOM" ] || { echo "missing $VROOM — mayhem/build.sh did not build it" >&2; emit_ctrf vroom-known-answers 0 1; exit 1; }
command -v jq >/dev/null || { echo "jq missing" >&2; emit_ctrf vroom-known-answers 0 1; exit 1; }

PASS=0; FAIL=0
# check <name> <jq filter> <expected> <vroom args...>
check() {
  local name="$1" filter="$2" want="$3"; shift 3
  local out got
  out="$("$VROOM" "$@" 2>/dev/null)"
  got="$(printf '%s' "$out" | jq -c "$filter" 2>/dev/null)"
  if [ "$got" = "$want" ]; then PASS=$((PASS+1)); echo "PASS $name";
  else FAIL=$((FAIL+1)); echo "FAIL $name: want $want got '${got}' (output: ${out:0:300})"; fi
}

M='"matrices":{"car":{"durations":[[0,2104,197,1299],[2103,0,2255,3152],[197,2256,0,1102],[1299,3153,1102,0]]}}'
TMP="$(mktemp -d)"; trap 'rm -rf "$TMP"' EXIT

# 1. Upstream's documented example (docs/example_2_sol.json): TSP with a custom matrix.
want_ex2="$(jq -c '[.code,.summary.cost,.summary.unassigned,[.routes[0].steps[]|.location_index]]' "$SRC/docs/example_2_sol.json")"
check example_2 '[.code,.summary.cost,.summary.unassigned,[.routes[0].steps[]|.location_index]]' "$want_ex2" -i "$SRC/docs/example_2.json"
check example_2_arrivals '[.routes[0].steps[]|.arrival]' '[0,2104,4359,5461]' -i "$SRC/docs/example_2.json"

# 2. Capacity: one slot, two deliveries -> exactly one job unassigned.
echo '{"vehicles":[{"id":0,"start_index":0,"end_index":3,"capacity":[1]}],"jobs":[{"id":1,"location_index":1,"delivery":[1]},{"id":2,"location_index":2,"delivery":[1]}],'"$M"'}' > "$TMP/cvrp.json"
check cvrp_unassigned '[.code,.summary.unassigned,.summary.routes,(.routes[0].steps|length)]' '[0,1,1,3]' -i "$TMP/cvrp.json"

# 3. A time window forces the costlier order: job 2 must start before t=1000, so 0-2-1-3 (5605)
#    beats the unconstrained optimum 0-1-2-3 (5461), which would reach job 2 at t=4359.
echo '{"vehicles":[{"id":0,"start_index":0,"end_index":3}],"jobs":[{"id":1,"location_index":1},{"id":2,"location_index":2,"time_windows":[[0,1000]]}],'"$M"'}' > "$TMP/tw.json"
check vrptw_order '[.code,[.routes[0].steps[]|.location_index],[.routes[0].steps[]|.arrival],.summary.cost]' '[0,[0,2,1,3],[0,197,2453,5605],5605]' -i "$TMP/tw.json"

# 4. Check mode (GLPK): user-fixed steps in the non-optimal order, ETA computed from the matrix.
echo '{"vehicles":[{"id":0,"start_index":0,"end_index":3,"steps":[{"type":"start"},{"type":"job","id":2},{"type":"job","id":1},{"type":"end"}]}],"jobs":[{"id":1,"location_index":1},{"id":2,"location_index":2}],'"$M"'}' > "$TMP/plan.json"
check plan_eta '[.code,[.routes[0].steps[]|.arrival],.summary.cost,.summary.violations]' '[0,[0,197,2453,5605],5605,[]]' -c -i "$TMP/plan.json"

# 5. Invalid input: location_index outside the matrix is rejected with the input error code 2.
echo '{"vehicles":[{"id":0,"start_index":0}],"jobs":[{"id":1,"location_index":7}],'"$M"'}' > "$TMP/bad_index.json"
check bad_location_index '.code' '2' -i "$TMP/bad_index.json"
check malformed_json '.code' '2' -i "$SRC/README.md"

emit_ctrf vroom-known-answers "$PASS" "$FAIL"
