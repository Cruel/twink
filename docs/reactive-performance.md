# Reactive projection performance (#16)

Baseline: certified v0.2.0, `5b2c7bfc3a001bf791d4c1fba559dd8f1a0595ee` (#14/#15). See [NovelTea #704](https://github.com/Cruel/nt/issues/704) for the downstream workload, which also includes the adapter and is not a pure Twink timing.

## Design and numerical qualification

The existing wide analytic coefficients, split decay, range checks and validation remain the reference. Only the final component projection of an uncapped, unsettled update can use a cheaper multiply/add. The same blend and velocity/position equations run with either the trial or the original wide FMA policy. No per-instance state, cache, heap storage, solver duplicate, fast-math or public API change.

A trial needs at least eight extra significand bits over the stored scalar. It is enabled only where long double has more precision than double; equal-precision platforms retain the original FMA. Float trials use double, double trials use long double. Every nonzero trial FMA operand must be between 2^-64 and 2^64 in magnitude. This bounds intermediate products away from working underflow and overflow; cancellation can still be arbitrarily important for the stored result. The absolute error allowance is 16 working epsilons times the sum of absolute product and addend, with accumulation for nested FMA (the prior result is used only as an addend). The final interval uses twice the accumulated allowance to cover bound and endpoint rounding. Both endpoints must be in the destination's finite range, strictly on the same side of zero, and round to the same stored value. Otherwise recompute with the reference FMA. Thus cancellation, rounding boundaries and exceptional range are not accepted merely because the approximate answer is finite. Signed zero uses the reference; the original split-decay and cap/settling paths do not use the trial. Floating-point exception flags are not part of Twink's public contract.

Independent tests scale matrix-exponential references across both operand boundaries, check scalar/array parity and partition tolerance, cancellation residuals, subnormal preservation and storage rounding on either side of a midpoint. Existing #6/#14/#15 tests remain unchanged. The comparison witness additionally exercises every reactive primitive, near-critical and strongly overdamped ratios, negative/zero/tiny deltas, scaled states, caps/settling and supported rounding modes against the exact certified source and hashes public stored bits and error codes.

## Reproduction

```sh
python scripts/benchmark_reactive.py --compiler g++ --out /tmp/twink-reactive --profile
```

Use a fresh output directory, with the baseline commit present in Git. Also supports `clang++`, `msvc` (developer command environment) and `emscripten` (activated SDK and Node). Both builds use the same benchmark and parity sources, strict C++17, disabled exceptions/RTTI, and -O2/-DNDEBUG (MSVC /O2 /DNDEBUG). The script verifies actual compile commands and exact public-state digests before measuring three alternating trials of 20,000 operations per row. Construction and replacement are separate non-inlined operations; updates follow a deterministic moving target. Each row reports ns per operation, a normalized checksum and C++ allocation count. Extreme workloads scale the input values by 1e30 (float) and 1e250 (double); extreme-parameter/underflow witnesses are covered by the correctness suite. The harness requires zero allocations and matching checksums/digests, but records timing rather than imposing noisy CI wall-clock thresholds. Profiles isolate first-order and critical three-component float workloads: Callgrind instructions on Linux, named Node CPU samples on Wasm, and WPR/ETW on Windows if the runner exposes the CPU recorder.

## Local Linux x86-64 evidence

Intel Core Ultra 7 265K, GCC 13.3.0, strict C++17 -O2, 20,000 operations per row, median of three alternating trials. All 120 workload/operation rows in both builds recorded zero C++ allocations and identical normalized checksums. The differential digest matched across all four supported rounding modes.

| State | Response | v0.2.0 (ns/update) | Candidate (ns/update) | Speedup |
| --- | --- | ---: | ---: | ---: |
| float | damping | 373.9 | 159.2 | 2.35x |
| float | smooth | 881.1 | 225.5 | 3.91x |
| float | under | 961.2 | 302.3 | 3.18x |
| float | critical | 889.7 | 227.6 | 3.91x |
| float | over | 1055.4 | 388.7 | 2.71x |
| float3 | damping | 862.1 | 204.1 | 4.22x |
| float3 | smooth | 2343.8 | 369.6 | 6.34x |
| float3 | under | 2453.4 | 440.8 | 5.57x |
| float3 | critical | 2349.4 | 366.8 | 6.41x |
| float3 | over | 2555.7 | 514.1 | 4.97x |
| double | damping | 373.2 | 164.0 | 2.28x |
| double | smooth | 890.5 | 290.0 | 3.07x |
| double | under | 954.2 | 358.1 | 2.67x |
| double | critical | 875.9 | 301.1 | 2.91x |
| double | over | 1059.5 | 474.5 | 2.23x |
| double3 | damping | 898.8 | 220.0 | 4.08x |
| double3 | smooth | 2369.8 | 563.4 | 4.21x |
| double3 | under | 2415.7 | 585.5 | 4.13x |
| double3 | critical | 2354.0 | 570.5 | 4.13x |
| double3 | over | 2502.3 | 791.4 | 3.16x |

Extreme-state update latency increases modestly because of rejected trials (roughly 2–7% in this run); construction and replacement remain unchanged in implementation. Capped/settled paths are intentionally not optimized. Coefficient evaluation and the rounding-certificate projection itself remain costs, and these library-level numbers are not a claim that NovelTea's adapter now matches its legacy timings.

## Certification

Candidate certification and platform performance measurements are tracked in the #16 implementation and certification ledger. The v0.2.0 certification is not evidence for the new candidate.
