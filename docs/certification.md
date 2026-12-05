# Twink 0.2 integrated certification

Scope: #14, against [parent #1](https://github.com/Cruel/twink/issues/1) and the eight ADRs. Issues #2–#13 and follow-up #15 own the implementation; this slice combines and certifies their public contracts. No source/ABI compatibility is claimed for the retired 0.1 API.

## Reproducible gates

Run `python scripts/certify.py --compiler <g++|clang++|msvc|emscripten> --config <Debug|Release> --out <fresh-directory>`. See the README for toolchain prerequisites. The script builds the full library, tests and examples using strict flags, executes CTest, installs, then configures **nine independent consumer projects** (math, evaluation and full in each installed, add_subdirectory and FetchContent mode). Each builds only its requested target and asserts its actual link command contains exactly the expected component libraries. Both package-name spellings are exercised on installed consumers. FetchContent uses the exact checkout under test. The actual compile commands and runtime archive/consumer witnesses enforce strict C++17, no RTTI and no exceptions. CI archives each gate's log.

Native Linux sanitizer gates use `--sanitize` (ASan, UBSan and leak detection); the Callgrind witness is separately exercised in regular Linux builds. Windows and Wasm do not run Callgrind; WebAssembly uses Node without pthreads, so native concurrency checks are unavailable there. These are optional platform-specific measurements, not waivers of the required build/test/consumer gates.

## Required gate ledger

A row is passed only after the full build, tests/examples, flags and all nine independent consumer gates succeed. The tested implementation commit is `5b2c7bfc3a001bf791d4c1fba559dd8f1a0595ee` (including #15). [CI run 47496636542](https://github.com/Cruel/twink/actions/runs/47496636542) completed successfully (10/10 jobs); the per-job logs and artifacts retain the actual flags, links, allocation windows and test results. A required failed or unavailable row blocks #14 and umbrella closure without explicit maintainer waiver.

| Toolchain | Debug | Release |
| --- | --- | --- |
| Linux GCC | Passed: 26/26 tests/examples, 9/9 consumers | Passed: 26/26 tests/examples, 9/9 consumers |
| Linux Clang | Passed: 26/26 tests/examples, 9/9 consumers | Passed: 26/26 tests/examples, 9/9 consumers |
| Windows MSVC | Passed: 25/25 tests/examples, 9/9 consumers | Passed: 25/25 tests/examples, 9/9 consumers |
| Emscripten 4.0.10 / Node | Passed: 25/25 tests/examples, 9/9 consumers | Passed: 25/25 tests/examples, 9/9 consumers |

Native GCC and Clang Debug ASan/UBSan/LSan: **passed** (25/25 tests/examples and 9/9 consumers each). All 72 required independent consumer gates, plus 18 sanitizer consumer gates, passed. The regular native Linux gates verified 37 root compile commands each; Windows, Wasm and sanitizer gates verified 36 each (no Callgrind target). All consumer compile/link checks passed. Fresh local GCC Debug/Release gates also passed (26/26 tests/examples and 9/9 independent consumers each). No platform waiver.

Earlier attempts are retained for traceability: [47494001930](https://github.com/Cruel/twink/actions/runs/47494001930) rejected the MSVC dash spelling of the standard switch in the certification verifier; [47494102873](https://github.com/Cruel/twink/actions/runs/47494102873) corrected the verifier but exposed the WebAssembly reactive regression. The underlying SmoothDamp projection used a mixed-type `std::fma` overload in libc++ that narrowed wide arithmetic to double. Commit `fcf8905` passes a wide origin operand explicitly, fixing capped vector direction and opposite finite endpoints without weakening the existing #6 regression assertions. The original successful [CI run 47494539236](https://github.com/Cruel/twink/actions/runs/47494539236) superseded both attempts. The later independent audit identified #15: null/empty sampler acceptance and lost logical Repeat wrap-side crossings. Commit `5b2c7bf` rejects detectably empty supported callables before wrapping/erasure and uses selected iterations in the shared traversal planner, preserving coordinate-only queries and shared ping-pong endpoints. Public regressions verify forward/reverse orientations, equal coordinates, fractional carry, capacity rollback, managed writes/dispatch and ordered coincident instants. An independent out-of-tree reference-model probe passed 9,360 Repeat Seek pairs with exact events and capacity rollback, including delays and equal-time Marker groups. The final CI run re-certifies the entire implementation including #15.

## Cross-cutting contract and user-story audit

The following groups cover all 63 user stories in #1. Evidence is by public seam, not by private layout or by implementation ticket closure alone.

| Contract | Parent stories | Owning slices / executable evidence |
| --- | --- | --- |
| A1. Shared definition, presence/error, typed storage and identity | 8, 14–16, 27–28, 32–34, 51–52, 61 | #2/#3/#8/#10/#12/#15; evaluation_tests, keyframe_tests, timeline_tests (over-aligned lifetime, incompatible layout, absent/error invalidation, concurrent sampling with independent buffers); manager_tests (mixed bindings), integrated_fixture |
| A2. Checked canonical time, rate, progress and partitioning | 17, 35–39, 41, 56–57, 63 | #2/#5/#7/#10/#11; math_tests, value_tween_tests, procedural_tests, playback_evaluation_tests, playback_player_tests; shared once_mapping_cases and playback_mapping_cases; pure vs Player parity |
| A3. Bounded transactional Events, arithmetic traversal and terminal semantics | 39–43, 56, 60 | #9–#13/#15; playback_evaluation_tests and playback_player_tests (trillion-iteration sparse/empty/count overflow, both directions, equal-time markers, delays, coincident boundaries); manager_tests and callback_tests (aggregate rollback, forced Finish skip/traverse, infinite end, cancellation, capacity and order) |
| A4. Writer precedence, explicit composition and blending | 25–34, 57, 62 | #8/#9; timeline_tests (adjacent/instant writers, transparent and scoped groups, hold/absence, potential writer validation, priority/weighted/additive identity, reusable layout); integrated_fixture (nested parallel/sequence, mixed procedural, waypoint, discrete output) |
| A5. Owned Player, borrowed target, Retarget, callback and handle lifecycle | 15, 20–21, 35, 44–51 | #5/#12/#13; value_tween_tests, manager_tests and callback_tests (reference/member/setter/accessor, current-sample Retarget, abandoned builder, Manager move/clear/release, stale handles, self-cancel/release/chaining, subscriptions, retained marker payloads, capacity rejection); managed_properties example |
| A6. Mathematical precision, curves and retained paths | 3–13, 18–19 | #2–#4/#7; math_tests (31 easings, double precision, Bézier, remap, unclamped custom interpolation); curve_tests and keyframe_tests (Hermite, explicit/auto/monotonic/flat tangent, discrete boundaries, Catmull–Rom, linear paths, extrapolation); procedural_tests (period wrap and custom samplers) |
| A7. Reactive controlled state and constrained motion | 22–24, 58–59 | #6; reactive_tests (analytic response/partitioning, under/critical/overdamped, velocity, speed cap, arrays, settling and state replacement, invalid/zero delta); target_tracking example |
| A8. Allocation, scheduling, efficient lookup and independent components | 1–3, 20, 33, 53–54 | #2/#3/#4/#5/#6/#8/#9/#14; measured allocation windows, Callgrind keyframe instruction ratio (128x keys, max 3x instructions), source inspection of prepared schedule binary search; independent component link evidence and compile-time/archive checks |
| A9. General-purpose documentation, examples and required gates | 1–2, 54–55 | #14; README, CONTEXT and ADRs, all seven runnable examples, integrated consumers, platform/configuration ledger and sanitizer logs |

All public sources are under math, evaluation and playback; no legacy API headers, renderer/format/application dependencies, mandatory global Manager or implicit clock remain. `ContractDefinitionBuilder` is a shared typed-storage contract fixture, not a legacy compatibility API. The existing pure time/crossing fixtures remain evaluation-only and full parity tests use the same reference inputs. The integrated fixture additionally checks literal samples of nested sine, Catmull–Rom, discrete and tail definitions at out-of-order times, two independent Players, explicit authored duration, pure policy mapping/crossings, typed bindings and terminal callback.

## Allocation and performance evidence

All allocation witnesses use a single replacement-new probe per executable (ordinary, arrays, aligned, nothrow and corresponding delete forms), measuring only public operation windows after preparation unless a scalar operation itself must be allocation-free. No production code calls malloc/calloc/realloc directly. The reactive witness measures snap + 100 updates for float/double and fixed-size arrays, all three Spring regimes, capped and uncapped SmoothDamp, and exponential damping. Value Tween windows cover start, update, interruption/Retarget, cancellation, snap and restart. Keyframe and path windows perform nonsequential samples; timeline windows cover prepared per-channel and bulk sampling, nested/scoped reduction and pure Marker crossings. The integrated 1,024-loop fixture runs 7,168 bulk samples and 1,024 crossing queries. The lookup witness uses 2,048 nonsequential interior samples of each size, 1,024 and 131,072 keys; measured Callgrind instruction growth must be at most 3x rather than a wall-clock limit. Prepared Timeline schedules use indexed windows and binary search; sorting is performed at preparation, not ordinary evaluation.

Measured hosted Callgrind results on the final commit (2,048 samples per track; 128x more keys):

| Toolchain/configuration | 1,024 keys | 131,072 keys | Instruction ratio |
| --- | ---: | ---: | ---: |
| GCC Debug | 5,721,126 | 7,084,158 | 1.24x |
| GCC Release | 501,639 | 652,304 | 1.30x |
| Clang Debug | 5,237,517 | 6,629,521 | 1.27x |
| Clang Release | 474,427 | 611,388 | 1.29x |

All ratios are below the 3x bound. Each final gate reported zero allocations in the 28 reactive snap/update windows, five scalar Value Tween windows, prepared scalar/array and curve/path queries, 4,096 typed and 4,096 bulk Timeline samples, and 7,168 integrated bulk samples plus 1,024 pure crossing queries. The preexisting nested blend and Marker query allocation assertions passed as well. A passing test does not imply cross-platform bit-identical floating-point results or allocation guarantees for caller policies/values.

## Remaining scope

All required gates passed on the implementation including #15. The sampler and selected Repeat wrap-side defects discovered after the original certification have been fixed and recertified without changing the required gates. No known unresolved required blocker remains in this audit. Optional unsupported checks are listed above; no waiver was used. Closure remains subject to maintainer acceptance.


## v0.2.1 reactive optimization recertification (#16)

The original ledger above certifies v0.2.0; [CI run 47510466513](https://github.com/Cruel/twink/actions/runs/47510466513) re-ran the full #14 matrix on v0.2.1 implementation commit `ede964ff3c47127c8c92ea1c131c4e4f43e1561e`, including the new reactive boundary/reference regression witnesses. All 13 jobs passed.

| Toolchain | Debug | Release |
| --- | --- | --- |
| Linux GCC | Passed: 26/26 tests/examples, 9/9 consumers | Passed: 26/26 tests/examples, 9/9 consumers |
| Linux Clang | Passed: 26/26 tests/examples, 9/9 consumers | Passed: 26/26 tests/examples, 9/9 consumers |
| Windows MSVC | Passed: 25/25 tests/examples, 9/9 consumers | Passed: 25/25 tests/examples, 9/9 consumers |
| Emscripten 4.0.10 / Node | Passed: 25/25 tests/examples, 9/9 consumers | Passed: 25/25 tests/examples, 9/9 consumers |

Both native GCC/Clang ASan/UBSan/LSan jobs passed (25/25 tests/examples and 9/9 independent consumers each). Fresh local GCC Debug/Release gates passed as well. All three hosted reactive comparison jobs (GCC, MSVC, Emscripten) verified the identical strict baseline/candidate build flags, zero allocations and exact differential public-state/error digests for the rounding modes exercised by each platform. All prior certification assertions remain intact. The detailed timing tables, profile findings, limitations and repro command are in [reactive performance](reactive-performance.md). No required gate was waived. The v0.2.1 tag is pinned to the implementation commit above, not this evidence-only ledger change.
