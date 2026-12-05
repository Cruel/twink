# twink

`twink` is a dependency-free C++17 value animation library designed to work without RTTI or C++ exceptions. It separates immutable, seekable **Animation Definitions** from playback, property bindings, and reactive motion, with independently consumable CMake components.

See [CONTEXT.md](CONTEXT.md) for domain terminology and [docs/adr/](docs/adr/) for architecture decision records.

## Modular Components

Dependencies flow strictly downward: `twink::twink` → `twink::evaluation` → `twink::math` (never the reverse).

- **`twink::math`** (`<twink/math.hpp>`):
  - Canonical signed 64-bit nanosecond `Time` and nonnegative `Duration` with checked `std::chrono` conversion (rounded toward zero; rejects non-finite, negative durations/deltas, and overflow without UB).
  - Structured, exception-free `ErrorCode`, `Error`, and `Result<T>`.
  - Checked signed 64-bit Q31.32 fixed-point `FixedRate` (32 fractional bits; zero allowed, nonzero quantized-to-zero rejected) and atomic `ScaledCoordinate` advancement using Euclidean fractional carry (floor whole nanoseconds, nonnegative remainder) with portable 128-bit overflow checks and no commit on failure.
  - All 31 built-in `EasingPreset` equations evaluated in double precision (with float convenience overloads, exact endpoints, and preserved intentional overshoot), validated `CubicBezierEasing` (double-precision inversion, `x1`/`x2` in `[0, 1]`, unrestricted `y1`/`y2`), and `Easing` value wrapper.
  - `LinearInterpolation` (`float`, `double`, fixed-size `std::array<float/double, N>`), `DiscreteInterpolation` (`RightContinuous` default, `LeftContinuous` optional), custom interpolation policies receiving unclamped eased progress, `lerp`, and eased range `remap`.
  - Allocation-free reactive motion with exponential `DampedValue`, velocity-aware `SmoothDamp`, and configurable `Spring` for `float`, `double` and fixed-size `std::array` of either type.
  - *(A future slice adds curves/paths in #4.)*
- **`twink::evaluation`** (`<twink/evaluation.hpp>`):
  - Pure, allocation-free two-endpoint `Tween<T, Policy>` (arbitrary-time sampling; nonzero duration holds endpoints outside `[0, duration]`; zero duration returns source before `0` and destination at/after `0`; no clock, callbacks, manager, or target writes).
  - Self-contained `ValueTween<T, Policy>` for interruptible, explicit-delta transitions with allocation-free scalar operations.
  - Shared Animation Definition contract and non-RTTI type-erasure seam: `TypeId` (exact within a single linked-program boundary; cross-module shared visibility is required for independently loaded dynamic modules), `TypeOps`, `Sample<T>` / `SampleRef<T>` (distinct present value vs. successful absence vs. structured error), `TypedDefinition<T>`, `OutputLayout` / `LayoutId` / `ChannelHandle<T>`, reusable aligned `EvaluationBuffer` (nontrivial over-aligned custom types, stale-presence clearing, all-or-nothing error invalidation), `HeterogeneousDefinition`, and the minimal `ContractDefinitionBuilder` fixture.
  - Procedural Animation Definitions from analytical sine oscillation (`make_sine`) or custom time samplers (`make_procedural<T>`), both returning the shared `TypedDefinition`.
  - Typed, inspectable Keyframe Tracks with linear, step and cubic Hermite segments, arbitrary-time sampling and independent pre/post extrapolation. See [the keyframe scrubbing example](examples/keyframe_scrubbing.cpp).
  - Pure `twink::evaluation::map_once` maps a scaled transport coordinate and explicit directions to local time, playback phase, and raw progress.
  - Immutable heterogeneous Timelines with typed Channel identities, explicit Scheduled Segments, independently sampled Channels and reusable Evaluation Buffers. See [the Timeline scrubbing example](examples/timeline_scrubbing.cpp).
  - *(Future slices add nested composition, Blend Policies & Markers in #9 and extended traversal policies and crossing queries in #11.)*
- **`twink::twink`** (`<twink/twink.hpp>`):
  - Standalone `Player<TypedDefinition<T>>` and `Player<HeterogeneousDefinition>` instances share immutable definitions and own their playheads and signed rates. Lifecycle operations collect Events in caller-provided storage. Capacity failures report the required count and preserve the current state and sample.
  - *(Future slices add Bindings, Managers, and Callbacks in #12–#13.)*

## Example

```cpp
#include <array>
#include <chrono>
#include <twink/evaluation.hpp>

int main() {
    auto dur = twink::Duration::from_chrono(std::chrono::milliseconds(500)).value();
    auto curve = twink::CubicBezierEasing::create(0.25, 0.1, 0.25, 1.0).value();

    auto pos = twink::Tween<std::array<double, 2>>::create(
        {0.0, 0.0}, {100.0, 200.0}, dur, twink::Easing(curve)).value();

    auto mid = pos.sample(twink::Time::from_chrono(std::chrono::milliseconds(250)).value());
    if (mid.is_present()) {
        // mid.value()[0], mid.value()[1]
    }
}
```

See [examples/pure_evaluation.cpp](examples/pure_evaluation.cpp) for a complete runnable example using `ContractDefinitionBuilder` and reusable `EvaluationBuffer`.

### Timeline authoring and scrubbing

`TimelineBuilder::add(id, offset, definition, post)` places any typed Animation Definition (including a Tween, Keyframe Track or procedural definition) at a nonnegative canonical `Time` offset. The builder owns its definitions, and each `build()` prepares an immutable snapshot with a fresh output layout. Use `ChannelId::named(std::string)` or `ChannelId::compact(uint64_t)` for caller-defined identities; these namespaces are distinct. The first definition or `declare_channel<T>(id)` establishes a Channel's type; subsequent placements must match. A declared Channel without children always contributes nothing.

- Inspect `channels()`, `children()` (direct Scheduled Segments in authored order), `child_definition<T>(index)`, `duration()` and `authored_duration()`. `authored()` exposes the immutable authored draft, including nested `groups()`, `entries()` (interleaved segment/group/Marker order), group kinds, offsets, policies, and local Markers. An explicit duration can extend but not truncate the latest child end or Marker.
- Use `TimelineBuilder::sequence({a,b})`, `parallel({a,b})` or `stagger(spacing,{a,b})` to compose drafts. Sequence advances by each child's resolved duration, parallel starts all children at zero, and stagger spaces their starts (not their ends). Place a resulting group at an explicit offset with `add_group(offset, group)`. Preparation resolves checked offsets, freezes the hierarchy and compiles per-Channel schedules; it does not invoke samplers.
- Potential active overlaps are rejected unless the Channel has an explicit Blend Policy. Nonzero segments can touch; at a shared activation/ending timestamp the later segment wins over the ending segment. Same-time instantaneous assignments in an explicit sequence are ordered; unordered simultaneous writers need an explicit blend. Before the first leaf activation a transparent Channel is absent. In a gap only the most recently activated cohort may contribute; a later activation supersedes earlier holds even if its sample is absent. An absent terminal sample creates no hold. During active overlap, only the active writers participate, and absent samples do not participate in reduction.
- Segments default to `Hold` after their inclusive end; `NoContribution` makes them absent after it, and `Definition` delegates extrapolation to the typed Animation Definition (e.g. keyframe repeat). Groups default to `GroupDefault`: transparent groups preserve leaf policies and do not introduce new holds; a group with a scoped blend holds its reduced terminal sample. Explicit group `Hold` freezes its terminal Contributions, `NoContribution` gates them after the group end, and `Definition` delegates to the children. Outer gates apply before inner gates. Holds do not become active overlap intervals.
- `set_blend(id, BlendPolicy<T>::priority())` selects the highest priority present Contribution, with later authored order breaking ties. `weighted()` combines finite float/double or fixed-size numeric arrays in stable authored order by normalized nonnegative finite weights; zero-weight writers are not sampled and zero total is absent. `additive()` sums supported numeric values in authored order; weights are not used by additive or priority policies. Pass `ContributionOptions{priority, weight}` to `add`. Custom `weighted(operation)` receives the running and next value and normalized share of the next value; custom `additive(operation, optional_identity_factory)` folds from the first real value or the provided identity. Operations return `Result<T>`, are owned, pure and nonthrowing; no implicit default-constructed identity is used. No present contributors means absence even with an identity. Errors from evaluated contributors or policies propagate and invalidate bulk results.
- Scheduling groups are transparent by default: three equally weighted leaves 0, 10 and 20 yield 10 even if the first two are grouped. Setting a scoped weighted policy on their subgroup yields 5 as one Contribution, then averaging with 20 yields 12.5. Group contribution options apply to explicitly reduced Channels (nondefault options require every group Channel to have a scoped blend).
- Resolve a typed handle once with `timeline.channel<T>(id)`; `sample_channel(handle, time)` evaluates only that Channel. For all Channels, prepare `EvaluationBuffer::create(timeline.output_layout())` once and pass it to `timeline.evaluate(time, buffer)`. Inspect `buffer.read(handle)` for present, absent or error. A sample reference is valid only until the next bulk evaluation attempt, clear, move or destruction of the buffer. Every rejected evaluation invalidates the entire buffer, including partially evaluated slots. Copies of a Timeline share compatible handles; independently prepared Timelines do not.
- Sampling performs no library heap allocation for ordinary values and policies, and no per-sample sorting or schedule validation. Const sampling is concurrent with independent buffers and thread-safe, deterministic, nonthrowing caller values/policies. Preparation may allocate; allocations performed by user-defined values or samplers remain the caller's responsibility. Borrowed data must outlive every retained definition.
- `timeline.definition()` exposes the shared heterogeneous evaluator for existing `Player<HeterogeneousDefinition>` consumers. Timeline authoring and evaluation itself require only `twink::evaluation`.

### Markers and pure local crossing queries

Use `add_marker(Marker(time, MarkerId::compact(id)))` or `Marker::with_payload(time, id, value)`. Marker identities may be named or compact; immutable typed payloads are owned by the definition and accessible through `payload<T>()` (null for the wrong type). Nested Marker offsets participate in resolved durations and are checked; equal-time Markers preserve depth-first authored order, including interleaved root Markers and groups. `timeline.marker_track()` and `timeline.definition().marker_track()` expose the same immutable, sorted data.

Prepare `MarkerCrossings result(capacity)` once; `track.crossings(from, to, result)` returns forward (from,to] or reverse [to,from) traversal, with equal endpoints producing no crossings. Reverse visits timestamps in decreasing order but preserves authored order within equal timestamps. `track.at(time,result)` explicitly includes Markers at activation or the arriving start of a wrap; a ping-pong turn includes the endpoint only via the arriving traversal and delay holds do not recross it. These are local, callback-free queries; playback iterations are separate. On insufficient capacity the query returns `EventCapacityExceeded`, invalidates the result, exposes the exact `required_capacity()`, and publishes no partial result. A successful result retains payload ownership until reused or destroyed. Both query directions are indexed and allocation-free after buffer preparation.

See [examples/timeline_scrubbing.cpp](examples/timeline_scrubbing.cpp) for nested procedural/keyframed composition, a weighted blend, and Marker collection without playback linkage.

### Procedural sampling

`make_sine(baseline, amplitude, period, phase_offset, duration)` takes a positive `Duration` for the period and a signed canonical `Time` for the phase offset. A positive offset advances the sine's phase. The evaluator wraps phase in integer nanoseconds before converting to radians, so timestamps a whole number of periods apart within the domain produce identical samples. The explicit duration sets the domain and the span used for composition.

`make_procedural<T>(duration, sampler)` invokes a const-invocable callable with a `Time` in the inclusive domain `[0, duration]`. Return a value of type `T` or a `Sample<T>` to report value, absence, or error. Outside the domain the definition samples the nearest endpoint by default. Pass `ProceduralExtrapolation::Absent` to either factory for absence outside the domain. A zero-duration definition has a single in-domain time at zero.

The shared definition owns the callable by value. Lvalues are copied and rvalues can transfer move-only state. Keep any resources reached through borrowed references or pointers alive for all copies of the definition. Samplers must be deterministic, side-effect-free, and nonthrowing. Concurrent sampling requires a thread-safe callable and state.

See [examples/procedural.cpp](examples/procedural.cpp) for a runnable example linked only to `twink::evaluation`.

## Interruptible Value Tween

```cpp
#include <chrono>
#include <twink/evaluation.hpp>

int main() {
    using namespace std::chrono_literals;
    auto opacity = twink::ValueTween<double>::create(0.0).value();
    if (!opacity.retarget(1.0, 500ms, twink::EasingPreset::SineInOut) ||
        !opacity.update(250ms) ||
        !opacity.retarget(0.0, 150ms) ||
        !opacity.update(150ms)) {
        return 1;
    }
    return opacity.completed() && opacity.value() == 0.0 ? 0 : 1;
}
```

- `ValueTween<T, Policy>::create(initial, value_policy)` returns a checked result. The controller retains the optional policy argument for validating standalone values during `create` and `snap`. The supplied policy defaults to `Policy{}`. `start(definition)` starts a validated `Tween<T, Policy>` at its source. `retarget(to, duration, easing, policy)` starts from the current value with the supplied easing and transition policy, which default to linear easing and a default-constructed policy. Sample a specified transition at any signed local time with `definition.sample(time)`.
- `update(delta)` accepts a canonical `Duration`, a nonnegative `Time`, or a chrono duration. Chrono input rounds toward zero to signed 64-bit nanoseconds. Negative and nonfinite deltas, conversion or elapsed-time overflow, and sampling errors leave state unchanged. A representable update at or past the endpoint completes at the exact destination.
- A nonzero transition starts active at progress `0`. Progress reports the raw elapsed fraction in `[0, 1]` even when easing overshoots. A zero-duration transition immediately completes at the destination with progress `1`. `cancel()` holds the current value and progress with cancelled status. `restart()` reuses the retained definition, including after cancellation or completion. `snap(value)` returns `Result<void>`. On success it sets the exact value, clears the definition, and returns to idle with progress `1`. A failed Snap leaves the controller and its retained transition intact. Restart fails while idle.
- The controller owns its current value and retained definition by value. The definition stores the interpolation policy and easing by value. A custom easing is a nonthrowing function pointer. Consumer code keeps any referenced policy data and function code valid for the lifetime of the definitions that use them. Value and policy operations must be nonthrowing, and pure sampling requires deterministic policies.

### Cubic curves and waypoint paths

Use `KeyframeSegment::CubicHermite` on a key to select cubic interpolation to the next key. The key's `outgoing` tangent and the next key's `incoming` tangent are independently authored. For example:

```cpp
twink::KeyframeTrackBuilder<double> builder;
builder.keys() = {
    {twink::Time::zero(), 2.0, twink::KeyframeSegment::CubicHermite},
    {twink::Time::from_nanoseconds(2000000000), 10.0}
};
builder.keys()[0].outgoing = {twink::TangentMode::Explicit, 6.0};
builder.keys()[1].incoming = {twink::TangentMode::Explicit, -2.0};
auto curve = builder.build(); // check the Result before accessing value()
```

An explicit tangent is a derivative in **value units per second**, not per normalized segment. Preparation multiplies it by the segment duration in seconds; `HermiteSegment<T>::outgoing()` and `incoming()` expose the resulting normalized derivatives as arrays of double coordinates. `track.keys()` retains the original authored metadata, and `track.prepared_segment(left_key_index)` returns the immutable prepared Hermite segment (or null for noncubic or missing edges). Math-only users can construct a `HermiteSegment<T>` directly using normalized derivatives; `sample(u)` evaluates it without needing an Animation Definition.

| Tangent mode | Derivative |
| --- | --- |
| `Explicit` | Authored value-per-second derivative; requires a finite value |
| `Flat` | Zero |
| `Automatic` (default) | Centered secant across immediate previous and next authored keys, accounting for nonuniform timestamps; one-sided secant at an endpoint |
| `Monotonic` | Weighted harmonic mean of adjacent secants (PCHIP interior rule); zero at a plateau or direction reversal; one-sided secant at an endpoint |

Automatic and monotonic modes use neighboring key values even when neighboring outgoing segments are linear or step. Tangent metadata is retained on all keys but only used on the relevant cubic edge. Only explicit tangents carry a value. If either side requests monotonicity, the prepared segment constrains **both** sides: componentwise, both derivatives must be zero on a flat edge or agree with the edge's direction and be no greater than three times the edge secant in magnitude. Conflicting mixed modes are rejected rather than silently altering an explicitly authored derivative. The guarantee is for each component of the underlying value curve on normalized progress [0, 1].

Easing remaps raw segment progress before interpolation, without clamping the eased result. A monotonic cubic can therefore overshoot or reverse direction under overshooting or nonmonotonic easing. Exact authored key times return the authored value (subject to the existing Step continuity rule). Linear extrapolation still extends the first or last value pair with raw progress and the linear interpolation policy; it does not extend the Hermite polynomial. Prepared derivatives or samples that cannot be represented return a structured error.

Float, double and fixed-size arrays of supported coordinates work by default. Custom types explicitly specialize `CurveTraits<T>` with `supported`, `components`, `get(const T&, std::size_t)` returning a double coordinate and `set(T&, std::size_t, double)` returning whether the coordinate is representable. This opts into componentwise vector-space cubic operations, not arbitrary quaternion, angle or discrete semantics. A cubic sample copies the source value and writes every coordinate, so the coordinate representation must describe the complete interpolated value. Custom operations must be deterministic and nonthrowing. A custom linear policy or `LinearTraits` is a separate opt-in: the track's continuous Policy is used only on linear edges and linear extrapolation, while cubic edges use CurveTraits; the discrete policy cannot be combined with cubic edges.

`WaypointPath<T, Policy>::create(points, duration, mode, policy)` constructs a reusable, immutable typed Animation Definition. `WaypointInterpolation::Linear` (default) and `CatmullRom` distribute normalized time equally among adjacent points, **not** by distance or arc length. Catmull–Rom is uniform, duplicates the endpoint controls and shares the Hermite evaluator. Two points always use the linear policy; one point is constant (even with zero duration); empty paths and multi-point zero-duration paths are rejected. Sampling holds exact endpoints outside the interval and returns exact authored values at representable waypoint times. The duration need not be divisible by the number of segments. For explicitly nonuniform waypoint timing use a Keyframe Track instead. Paths expose `points()`, `mode()` and `prepared_segment(i)`.

Run `twink_curve_path_example` (see [examples/curve_path.cpp](examples/curve_path.cpp)) to compare arbitrary-time waypoint evaluation with an authored move-hold-move Keyframe Track, which replaces the former specialized PopOut path.

### Authored value validation

Built-in scalar and array values must be finite. A custom policy can supply `Result<void> validate(const T&) const noexcept` for per-value constraints. Keyframe builders call it for every authored key, including Step and single-key tracks. `Tween` creation applies it to both endpoints. Value Tween creation and Snap use it for their standalone values. A validation-only policy can omit `interpolate` for discrete tracks. Types without individual value constraints can omit the unary hook.

The optional `validate(const T& from, const T& to)` hook checks pairs presented to the interpolation policy. Existing pair hooks still run for those pairs. Policies with per-value constraints in a pair hook should put them in the unary hook so they also apply to isolated values. Pair hooks can express relationships between distinct endpoints.

## Player scrubbing

`seek(local_time)` silently samples the requested time and clears fractional carry. Playing and paused Players keep their lifecycle state. Seeking an idle, completed, or cancelled Player gives an idle preview at the selected time. Its mapped phase is `Active` even at an endpoint because Seek selects a sample within the playback interval. Resume, Advance, Cancel, and Finish leave an idle preview in place. Play or Restart starts a fresh traversal from the endpoint selected by the configured rate. Invalid times and sample errors preserve the prior playhead, lifecycle state, and sample.

## Reactive motion

Feed each update an explicit target and canonical `Duration` or signed `Time` delta. Valid zero deltas preserve the entire state, including when settling is enabled. Negative deltas and nonfinite targets return an error and preserve state. All initial values and supplied state components must be finite. Updates that cannot produce a finite state representable by the chosen type fail without committing a partial state.

| Primitive | Positive finite parameters | State |
| --- | --- | --- |
| `DampedValue<T>` | Half-life in seconds, or a time constant in seconds | Value |
| `SmoothDamp<T>` | Critical response time constant in seconds, with an optional maximum speed in value units per second | Value and velocity |
| `Spring<T>` | Natural angular frequency in radians per second, or stiffness for unit mass (frequency squared), plus a dimensionless damping ratio | Value and velocity |

Damped Value halves the distance in one half-life. Its time constant is the time to retain `1/e` of the distance. SmoothDamp uses the critical second-order response with natural angular frequency `1 / time_constant`. Spring uses the damped oscillator response, with ratios below, equal to, and above one giving underdamped, critical, and overdamped motion. Supplied velocity can carry even critical or overdamped motion across the target.

Read state with `value()`, `velocity()` or `state()` where applicable. Use validated `replace_value()` for Damped Value and `replace_state({value, velocity})` for SmoothDamp and Spring. `snap(value)` assigns the value immediately and clears any velocity. Settling is disabled by default or when explicitly set to `std::nullopt`. Providing a finite, nonnegative position tolerance and, for velocity-aware motion, a finite, nonnegative velocity tolerance enables an exact target Snap once both applicable tolerances pass. Position is in value units and velocity is in value units per second. Tolerances use absolute magnitude for scalars and Euclidean norm for arrays.

With a SmoothDamp speed limit, each positive update solves the uncapped motion, caps the magnitude of the proposed displacement to `max_speed * delta_seconds`, and caps the stored velocity magnitude to `max_speed`. The limit acts on the whole array's Euclidean norm. A settling Snap must fit the same displacement budget from the start of the step. Explicit state replacement can supply any finite velocity. The cap takes effect on the next positive update.

Uncapped updates with settling disabled use analytic constant-target evolution. For example, the double-precision tests compare a half-second step against 50 ten-millisecond steps with an absolute tolerance of `2e-13` in value units and value units per second for their test states. Rounding varies with state magnitude, step count, and representation. Discrete speed caps, settling, and different target histories can yield different states across partitions.

Build the examples with `TWINK_BUILD_EXAMPLES=ON` and run `twink_target_tracking_example` to see all three responses follow a changing target. See [examples/target_tracking.cpp](examples/target_tracking.cpp).

## Building and Strict Mode (`TWINK_STRICT=ON`)

Every slice is verified with strict C++17 (required, no compiler extensions), disabled RTTI, and disabled exceptions:

```bash
cmake -S . -B build -DTWINK_STRICT=ON -DTWINK_BUILD_TESTS=ON -DTWINK_BUILD_EXAMPLES=ON -DCMAKE_BUILD_TYPE=Debug
cmake --build build --config Debug
ctest --test-dir build -C Debug --output-on-failure
```

When `TWINK_STRICT=ON`:

- Supported toolchains enforce `CXX_STANDARD 17`, `CXX_STANDARD_REQUIRED ON`, `CXX_EXTENSIONS OFF`, plus compiler-appropriate flags (`-fno-rtti -fno-exceptions` for GCC/Clang/AppleClang/Emscripten; `/permissive- /GR- /EHs-c- /Zc:__cplusplus -D_HAS_EXCEPTIONS=0` for MSVC/clang-cl) across every Twink target, test, example, and in-tree consumer.
- Unsupported toolchains fail CMake configuration with a diagnostic rather than silently ignoring `TWINK_STRICT=ON`.
- Resolved per-target flags are generated per configuration to `<build>/twink_strict_flags_<Config>.txt` (compatible with both single-config and multi-config generators such as Ninja Multi-Config and Visual Studio; actual invocations can also be verified via `-DCMAKE_EXPORT_COMPILE_COMMANDS=ON`), while compile-time/runtime witnesses (`twink::BuildConfig`, `twink::math_build_info()`, `twink::evaluation_build_info()`, `twink::twink_build_info()`) verify that the compiler actually disabled RTTI and exceptions under exact C++17.
- Independently configured consumers linking an installed Twink package must enforce and verify strict flags in their own CMake build (see [tests/standalone_consumer/CMakeLists.txt](tests/standalone_consumer/CMakeLists.txt)); linking an exported target alone does not enforce consumer compiler flags.

For the Keyframe lookup regression witness on Linux, CMake automatically registers `twink_keyframe_lookup_witness` with CTest when `TWINK_BUILD_TESTS=ON` and Valgrind with `<valgrind/callgrind.h>` is installed; you can also run `bash tests/keyframe_lookup_witness.sh /path/to/build` against a static strict build. The witness counts instructions and verifies zero heap allocations across 2,048 nonsequential interior samples at 1,024 and 131,072 keys, measuring only prepared sampling and checking relative instruction growth.

## CMake Consumption

Using `FetchContent`, `add_subdirectory`, or an installed package (`find_package(twink CONFIG REQUIRED)`), link only the component you need:

```cmake
# Math-only consumer (no evaluation or playback linkage)
target_link_libraries(my_math_app PRIVATE twink::math)

# Evaluation-only consumer (depends on twink::math; no playback linkage)
target_link_libraries(my_eval_app PRIVATE twink::evaluation)

# Full library consumer
target_link_libraries(my_app PRIVATE twink::twink)
```

Options:

- `TWINK_STRICT` (default `OFF`): enforce strict C++17 (no extensions), no-RTTI, and no-exceptions settings.
- `TWINK_BUILD_TESTS` (default `OFF`): build unit tests and independent component consumer tests.
- `TWINK_BUILD_EXAMPLES` (default `OFF`): build runnable examples.
- `TWINK_INSTALL` (default `ON`): install library targets, headers, and CMake config files.

## Cutover Status & Former Playback Test Coverage

Issue #2 performs a green cutover from the legacy 0.1 property-tween API to the modular C++17 math and evaluation foundation without keeping legacy compatibility shims. Behavioral coverage from the former `tests/twink_tests.cpp` is tracked across slices as follows:

| Former 0.1 test coverage | Tracking slice |
| --- | --- |
| Easing equations vs. independent mathematical references | **#2 (delivered & expanded to all 31 presets + cubic Bézier)** |
| Scalar & multi-value (`float[2]`) interpolation | **#2 (pure `Tween<double>` / `Tween<std::array<float, N>>`)**; property binding in **#12** |
| Self-contained interruptible scalar value transition | **#5 (delivered as `ValueTween`)** |
| Standalone deterministic playback & exact completion | **#10** (`Player`) |
| Delays, repeats, and ping-pong / yoyo traversal | **#11** (playback traversal, looping, Markers) |
| Managed lifecycle, auto-removal, and property bindings | **#12** (Bindings & Manager) |
| Completion callbacks & safe chaining | **#13** (Callback delivery) |
