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
  - Cubic Hermite segments, automatic/monotonic/flat tangents and generic Catmull–Rom/linear waypoint paths through the shared evaluation layer.
- **`twink::evaluation`** (`<twink/evaluation.hpp>`):
  - Pure, allocation-free two-endpoint `Tween<T, Policy>` (arbitrary-time sampling; nonzero duration holds endpoints outside `[0, duration]`; zero duration returns source before `0` and destination at/after `0`; no clock, callbacks, manager, or target writes).
  - Self-contained `ValueTween<T, Policy>` for interruptible, explicit-delta transitions with allocation-free scalar operations.
  - Shared Animation Definition contract and non-RTTI type-erasure seam: `TypeId` (exact within a single linked-program boundary; cross-module shared visibility is required for independently loaded dynamic modules), `TypeOps`, `Sample<T>` / `SampleRef<T>` (distinct present value vs. successful absence vs. structured error), `TypedDefinition<T>`, `OutputLayout` / `LayoutId` / `ChannelHandle<T>`, reusable aligned `EvaluationBuffer` (nontrivial over-aligned custom types, stale-presence clearing, all-or-nothing error invalidation), `HeterogeneousDefinition`, and the minimal `ContractDefinitionBuilder` fixture.
  - Procedural Animation Definitions from analytical sine oscillation (`make_sine`) or custom time samplers (`make_procedural<T>`), both returning the shared `TypedDefinition`.
  - Typed, inspectable Keyframe Tracks with linear, step and cubic Hermite segments, arbitrary-time sampling and independent pre/post extrapolation. See [the keyframe scrubbing example](examples/keyframe_scrubbing.cpp).
  - Pure `twink::evaluation::map_playback` maps a scaled transport coordinate and explicit directions to local time, iteration, playback phase, and raw progress; `map_once` is a convenience for once playback.
  - Immutable heterogeneous Timelines with typed Channel identities, explicit Scheduled Segments, independently sampled Channels and reusable Evaluation Buffers. See [the Timeline scrubbing example](examples/timeline_scrubbing.cpp).
  - Nested composition, Blend Policies, immutable Markers, and pure local and repeated playback-policy crossing queries.
- **`twink::twink`** (`<twink/twink.hpp>`):
  - Standalone `Player<TypedDefinition<T>>` and `Player<HeterogeneousDefinition>` instances share immutable definitions and own their playheads and signed rates. Lifecycle operations collect Events in caller-provided storage. Capacity failures report the required count and preserve the current state and sample.
  - Typed `Binding<T>`, `TimelineBindings`, and an optional owning `Manager` with safe typed handles, transactional updates, fluent transitions, and explicit terminal retention.
  - Instance-owned lifecycle callbacks and RAII subscriptions, explicit bounded Event dispatch, and safe managed animation chaining.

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

Prepare `MarkerCrossings result(capacity)` once; `track.crossings(from, to, result)` returns forward (from,to] or reverse [to,from) traversal, with equal endpoints producing no crossings. Reverse visits timestamps in decreasing order but preserves authored order within equal timestamps. `track.at(time,result)` explicitly includes Markers at activation or the arriving start of a wrap; a ping-pong turn includes the endpoint only via the arriving traversal and delay holds do not recross it. These are local, callback-free queries; policy-aware traversal across iterations is available separately. On insufficient capacity the query returns `EventCapacityExceeded`, invalidates the result, exposes the exact `required_capacity()`, and publishes no partial result. A successful result retains payload ownership until reused or destroyed. Both query directions are indexed and allocation-free after buffer preparation.

See [examples/timeline_scrubbing.cpp](examples/timeline_scrubbing.cpp) for nested procedural/keyframed composition, a weighted blend, and Marker collection without playback linkage.

### Procedural sampling

`make_sine(baseline, amplitude, period, phase_offset, duration)` takes a positive `Duration` for the period and a signed canonical `Time` for the phase offset. A positive offset advances the sine's phase. The evaluator wraps phase in integer nanoseconds before converting to radians, so timestamps a whole number of periods apart within the domain produce identical samples. The explicit duration sets the domain and the span used for composition.

`make_procedural<T>(duration, sampler)` invokes a const-invocable callable with a `Time` in the inclusive domain `[0, duration]`. Return a value of type `T` or a `Sample<T>` to report value, absence, or error. Outside the domain the definition samples the nearest endpoint by default. Pass `ProceduralExtrapolation::Absent` to either factory for absence outside the domain. A zero-duration definition has a single in-domain time at zero. Null function pointers and empty standard function wrappers (including directly borrowed wrappers) return `InvalidArgument` before capture or erasure, through both `make_procedural` and `TypedDefinition::from_sampler` / `add_sampler_channel`. Construction never invokes a sampler and does not interpret arbitrary custom callable truthiness. Borrowed callable state must remain valid for subsequent samples.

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

## Playback policies, transport and Events

Select a `twink::evaluation::PlaybackPolicy{start, end, initial_delay, repeat_delay, iterations, loop}` with inclusive definition-local `Time` bounds, nonnegative `Duration` delays and a `LoopMode::Repeat` or `LoopMode::PingPong`. Iterations count the initial leg (one means once, zero means infinite). Both delays consume **scaled** transport time. The initial delay precedes the first leg; repeat delay occurs between legs and holds the preceding terminal sample. A finite schedule's span is initial delay + length + (iterations − 1) × (length + repeat delay). Validate the policy before use; an unrepresentable finite span, invalid range/mode, or zero-length infinite policy is rejected. Finite zero-length schedules are supported, including coincident iterations: all activations at the same tick are observed in order in a single bounded operation. With no initial delay they occur on Play/Restart, after Started; the first active Advance settles a terminal instant, even with zero delta/rate.

- The signed canonical `ScaledCoordinate` begins at zero, before any initial delay. Use `advance_coordinate` once with the signed fixed-point rate, then `map_playback(policy, coordinate, orientation, travel_direction)`. Negative initial orientation travels toward negative coordinates; a subsequent rate sign change retraces rather than restarting. The explicit travel direction is the physical sign of the last nonzero rate, not the reflected local direction. Play/Restart fixes initial orientation from the configured rate (zero defaults forward). Zero retains remembered direction. The mapper returns the effective local direction, iteration, phase, local timestamp (Euclidean floor, including reverse fractional movement), and raw normalized local progress. Infinite schedules are bounded by canonical coordinate representability, not a natural final iteration. A retrace back to the origin can naturally settle even on an infinite schedule.
- A Player is created with either its full definition duration and optional initial delay, or an explicit validated policy within the definition duration. `coordinate()`, `orientation()` and `travel_direction()` expose the canonical inputs to the pure mapper. `set_rate` never changes the current sample or seeks; a physical sign reversal emits Reversed on an active/paused traversal (at a ping-pong turn, the next local direction need not flip). `set_policy` / `set_range` are allowed only when idle or terminal, and transactionally sample an idle preview clamped to the new range. Cancel or complete an active/paused traversal before changing its range/policy.

### Policy-aware Marker queries

`playback_crossings(track, policy, TraversalQuery{from, to, orientation}, {storage, capacity})` needs only `twink::evaluation`. Each `MarkerCrossing` exposes a borrowed immutable Marker pointer, its mapped position (local time, iteration, direction, progress) and signed transport timestamp. Retain the originating MarkerTrack or definition while using the pointers. Caller-owned storage is written only on success. If capacity is insufficient, `required_capacity()` is exact and `size()` is zero. Counts that cannot fit in `size_t` return `EventCountOverflow`. The query uses indexed Marker windows, arithmetic counting of full iterations and bounded emission of actual crossings; a huge empty query or capacity-rejected repeat does not walk the preceding iterations. No per-query library allocation is needed.

- Normal intervals exclude departure and include arrival in travel order, including fractional coordinates; equal timestamps retain authored order in either direction. Set `include_departure = true` for initial activation at an exact coordinate, including a stationary activation. Normal stationary queries are empty. Finite coordinates are clamped to the schedule and infinite coordinate overflow is rejected.
- A forward wrap observes the old terminal before the new start, even at the same tick; a backward wrap observes the departing later start, then the preceding terminal when entering its hold. During repeat delays, the held endpoint is not crossed again. A ping-pong turn emits its shared Marker group only once, on arrival, in either direction; there is no duplicate on departure after a delay. The canonical mapper selects the arriving leg at an exact wrap (the prior terminal hold when retracing); the finite final endpoint remains on the final leg.
- Player Play/Restart emits Started then initial Markers if activated (otherwise activation Markers are emitted when the delay elapses). Advance emits traversal in order: departing endpoint Markers, Repeated for the arriving leg (Reversed immediately afterward for ping-pong), arriving Markers, then exactly one Updated, and natural Completed if settled. Pause/resume/cancel retain their lifecycle meanings. Cancellation never traverses remaining Markers. Event coordinates are exact signed transport coordinates, including fractional carry for lifecycle observations; Marker Events retain their immutable Marker snapshot (including payload ownership); copies keep the pointer valid independently of the originating Player or definition.

### Seek and forced finish

`seek(local_time)` silently samples the requested time in the current iteration and clears fractional carry. `seek(local_time, iteration, mode, output)` explicitly selects a repeated leg and `seek_transport(signed_time, mode, output)` selects a canonical coordinate (including delays). `SeekMode::Traverse` opts into the same ordered crossing and repeat/turn observations, with no Updated or Completed; the default is silent. A local Seek to either side of a zero-delay Repeat wrap explicitly selects that sample/iteration, despite the shared coordinate. Traversal observes the logical interval: moving from the departing end to the arriving start (or retracing in reverse) emits Repeated then the arriving Marker group, even at the same coordinate, without re-emitting the departing Marker. Advance additionally emits Updated. Selecting the same logical side emits no traversal Events; a stationary Advance does not cross a wrap. Rate changes retain the selected sample/iteration, and subsequent nonzero movement crosses only the unvisited side. Ping-pong turns remain shared endpoints; exact-turn retracing does not repeat the departure observations. Coincident finite instantaneous Repeat activations are still bounded and ordered, and an explicit traversing Seek selects only the intervening iterations. The pure `playback_crossings` query remains coordinate-only (equal coordinates are empty unless departure is explicitly included); Players supply selected iterations to the same internal planner. Playing and paused Players keep their lifecycle state. Seeking an idle, completed, or cancelled Player gives an idle preview. Local Seek selects an Active sample even at endpoints. Resume, Advance, Cancel, and Finish leave an idle preview in place. Play or Restart starts fresh from the configured endpoint.

`finish(output, FinishMode::SkipMarkers)` (the default) skips traversal and emits only forced Completed. `FinishMode::TraverseMarkers` emits the remaining ordered traversal before forced Completed. The default finite target is the final scheduled endpoint in the current schedule direction (origin when retracing). Infinite playback requires an explicit terminal iteration via the optional third argument. That iteration selects its end when advancing or start when retracing; the selected terminal must be representable and not behind current travel, including a logically earlier side at the same transport coordinate. Explicit intermediate targets stop at the chosen side of the boundary rather than traversing the adjacent leg at the same tick.

Every lifecycle, Seek, Advance, and Finish validates/counts the complete batch before evaluating or committing state; capacity, count overflow, time overflow and evaluation failures publish no valid partial Events and retain transport, rate, carry, sample and lifecycle state. Retry with adequate caller-owned storage or a smaller advance. There is no pending continuation. See the public evaluation-only and full-library traversal tests for shared mapping fixtures and ordered crossing examples.

## Property Bindings and managed Players

`Binding<T>` owns a setter descriptor; it never participates in definition sampling. Construct one with `Binding<T>::reference(value)`, `member(object, &Object::field)`, `setter(callable)` (invoked with `const T&`), or `accessor(object, callable)` (returns an assignable lvalue, e.g. a nested property). A Binding applies a present `Sample<T>` or `SampleRef<T>`, skips successful absence, and rejects an error or invalid descriptor without writing. Callables can own move-only state. Borrowed targets, referenced callable state, and any accessor result must be valid through every use. For a longer-lived descriptor, capture shared ownership deliberately or capture a weak pointer and conditionally apply only while the target exists. Setters and accessors must be nonthrowing, nonfailing effects.

For mixed outputs, prepare a `TimelineBindings` set with `add(channel_handle, Binding<T>)`. `apply(buffer)` validates every handle against the compatible output layout and requires a fully successful bulk sample before running any setters. Absent channels never apply old values. Multiple destinations may bind the same channel; writes follow binding registration order. Pure sampling remains independent of the bindings.

```cpp
#include <twink/twink.hpp>
#include <chrono>

using namespace twink;
using namespace std::chrono_literals;

double opacity = 0.0;
Manager manager;
ManagedEvent events[8]{};
ManagedEventBuffer output{events, 8};
auto duration = Duration::from_chrono(500ms).value();
auto handle = animate(opacity).to(1.0).over(duration)
    .ease(Easing(EasingPreset::QuadOut)).add(manager).value();
auto started = manager.play(handle, output);
auto advanced = manager.update(Time::from_chrono(250ms).value(), output);
// Retarget starts from the committed sample, never from a getter.
auto redirected = manager.retarget(handle, 0.0, duration, output);
auto finished = manager.finish(handle, output);
auto status = manager.status(handle); // Completed
auto final_sample = manager.sample(handle); // present 0.0
auto released = manager.release(handle);
```

The value-owned fluent builder captures the direct property's initial value at construction. For setter-only or member/accessor bindings use `animate(binding, explicit_source)`. The builder has no registration or playback side effects until `add(manager)`; a failed or abandoned builder releases its owned callable state. The builder and Manager use the same pure Tween evaluator as Value Tween and Player; they do not implement another interpolation path. See [examples/managed_properties.cpp](examples/managed_properties.cpp).

- `Manager::add(std::move(player), binding)` transfers a standalone Player (typed or heterogeneous) and optional Binding descriptor(s). Alternatively add a shared typed/heterogeneous definition directly, or use `add_transition(tween, binding)`. Admission checks the definition and compatible layouts; it does not write targets. An already sampled Player transfers its sample/status; the next sampling operation applies present values. Start an idle Player explicitly with `play`. All transport commands follow the standalone Player's policy, including pause/resume, signed rate, policy changes, seek/restart, cancellation and forced finish.
- `ManagedHandle<Definition>` identifies a registration, not a target or a borrowed Player pointer. `status`, `position`, `sample`, and `definition` query the owned Player; invalid, stale or foreign handles return `InvalidHandle`. Sample pointers/references are borrowed until the next sampling/replacement operation on that Player, release, clear or destruction. `definition` returns shared immutable ownership. Collected Marker Events retain their own immutable Marker snapshot even after releasing the registration. `ManagedEvent::player` can be compared with `handle.id()` and does not keep the registration or targets alive.
- `update(delta, output)` counts all affected Players' Events before sampling; if capacity is insufficient it returns the exact aggregate required capacity (or count overflow). It stages samples using reusable storage, commits **all** affected Player state before any Binding write, applies present values in stable registration order, then publishes the ordered Events. A capacity, time or sample error publishes no new Events, writes no targets, and leaves every affected Player unchanged. Prepared updates do not allocate library storage; user-defined values/policies/setters may allocate. Event storage is caller-owned; retry with more capacity or smaller steps. Setters may query committed state but all Manager mutation (including recursive update, registration, release and clear) from evaluators or setters is rejected. The default collection-only mode invokes no callbacks; explicit dispatch modes are described below.
- `cancel(handle, output)` holds the committed sample without traversing remaining Markers or applying a terminal value. `finish(handle, output, mode, optional_terminal_iteration)` forwards the standalone explicit Marker skip/traverse and infinite-playback terminal selection contracts; present terminal values are applied before forced Completed is published. Natural completion is distinct from forced completion and cancellation. Idle or terminal no-op operations do not write targets; explicit Seek/Restart may intentionally replace a retained terminal sample.
- `retarget(handle, destination, duration, output, easing, policy)` requires a present committed sample and an explicit typed Tween definition (including one retained through `TypedDefinition::from`). It begins a fresh forward once traversal with no delay and the new duration/easing/interpolation policy, even if the old traversal was reversed, paused, repeated or terminal. It emits Started for the new traversal, not cancellation/completion for the replaced one. A zero-duration Retarget applies the destination immediately; the first active update settles it as in standalone Player. Arbitrary procedural/heterogeneous definitions, missing source samples and incompatible destination types fail without mutation. Restart is distinct; to replace arbitrary definitions release/add a new registration.
- Completed and cancelled registrations remain queryable until explicit `release`, `clear`, or Manager destruction. There is no implicit auto-cleanup. Release works for unfinished registrations too; clear/destruction dispose of owned Players/Binding descriptors promptly without traversal, Events or target writes. Manager moves transfer identity and live handles; the moved-from Manager rejects old handles and can be reused with a new identity. Move assignment invalidates the destination's previous handles. During an active operation or dispatch, attempted move construction leaves the new Manager empty and move assignment leaves both unchanged. Do not destroy a Manager from one of its own callbacks, setters or accessors. Manager and Binding application are not thread-safe.

## Callback delivery and safe chaining

Callbacks belong to individual Players, never to reusable definitions. A standalone Player and a managed Player expose the same listener contract: `subscribe(fn)` observes every Event; `subscribe(kind, fn)` filters by EventKind; `on_update(fn)` is a persistent Updated subscription. These return a move-only RAII `Subscription` in a Result. Keep the token to remain subscribed; destroying it or calling `disconnect()` immediately suppresses future invocations. `once(kind, fn)` and `on_complete(fn)` register owned one-off callbacks with no token to retain. They are consumed on invocation (including forced completion), not on mere collection, and are not restored by Restart. Functions may accept `const Event&` or no arguments, may own move-only captures, and must not throw. A Manager accepts the same operations with a Managed Handle as the first argument.

Choose delivery explicitly for each playback operation:

- `EventBuffer{events, capacity}` or `ManagedEventBuffer{events, capacity}` (default `CollectOnly`): collect the committed Events without invoking any listener.
- Pass `EventDelivery::Dispatch` as the third field to collect and deliver the same committed Events. The returned batch count describes only the operation's own Events, not Events from subsequent callback commands.
- `EventBuffer::dispatch_only()` or `ManagedEventBuffer::dispatch_only()` delivers without caller-owned collection storage. The returned count is still the committed Event count. These are useful for chained commands inside a callback.

Before enabling delivery, call `reserve_dispatch(capacity)` on the standalone Player or Manager. This reserves a reusable, explicitly bounded FIFO. The capacity is a total Event budget for one entire dispatch cascade, including already delivered Events and Events generated by callback commands. Both collection capacity (if used) and dispatch capacity are checked before committing that operation. A failure returns `EventCapacityExceeded` with the required collection size or total dispatch budget, identified by the error message, and changes no state, outputs or callbacks for that operation. Overflow returns `EventCountOverflow`. After the outer dispatch returns, the queue is empty and the capacity is reusable. Ordinary delivery uses no queue allocation after reservation; explicit listener/Player registration may allocate as usual. Resize dispatch storage only outside an operation.

```cpp
double opacity = 0.;
Manager manager;
auto duration = Duration::from_chrono(std::chrono::milliseconds(500)).value();
auto fade = animate(opacity).to(1.).over(duration).add(manager).value();
auto delivery = ManagedEventBuffer::dispatch_only();
auto reserved = manager.reserve_dispatch(16);
auto chained = manager.on_complete(fade, [&] {
    // The final sample and property are already committed.
    // Check each result: the cascade may be out of Event capacity.
    auto reverse = manager.retarget(fade, 0., duration, delivery);
    // A new traversal first advances during the next update.
});
auto started = manager.play(fade, delivery);
auto first = manager.update(duration.as_time(), delivery);
auto second = manager.update(duration.as_time(), delivery);
```

Delivery is synchronous, after successful sampling, all bound writes, and Event collection. The FIFO copies Events, retaining immutable Marker snapshots, so callback-driven release, clear or Retarget cannot invalidate pending Event data. The reference passed to a callback is valid for that invocation; copy the Event to retain it. Caller-owned collection buffers can be reused on subsequent operations; inside callbacks use dispatch-only commands or separate collection storage. The library rejects nested operations whose collection storage overlaps the active outer batch. Do not destroy or move a standalone Player during one of its operations or callbacks. Players are move-only; inactive moves transfer registrations, as does transfer into a Manager. Manager moves and Retarget preserve live registrations. Tokens do not keep publishers alive and are safe to disconnect after destruction.

Events are delivered in traversal order, across managed Players in stable registration order, and across listeners in registration order. New listeners join the next committed dispatch batch, not Events already queued. A listener disconnected before its turn is skipped, including within the current Event. The callable currently executing remains alive until it returns. Removing/clearing a managed registration invalidates its handles and suppresses all undelivered notifications, even other listeners for the current Event; the previously collected data and committed writes remain unchanged.

During delivery, commands other than recursive Advance/Update are safe: for example cancel, finish, restart, Retarget, release, clear or register/start another Player. These apply synchronously once validated, at a safe callback boundary after traversal has ended. The next listener may observe the updated state. New committed Events are appended behind every previously queued Event and are not delivered recursively. A nested command that fails capacity or validation does not undo the outer batch; its Result reports that failure to the callback. An accepted Cancel/Finish does not retroactively suppress Events from prior committed operations for a still-live registration. New Players first advance in the next Manager update. Pure sampling never delivers callbacks, and setter/evaluator mutation remains rejected. Callback and value destructors must not reenter a mutating operation while their owning library storage is being destroyed. All playback and delivery are single-threaded unless the caller provides synchronization.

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

Uncapped reactive updates (including settling-enabled updates, since settling inspects the narrowed stored values) can avoid software wide fused multiply-add on platforms with wide intermediate precision and exponent headroom. Step coefficients are qualified once per step and reused across consecutive updates with identical canonical `delta` and floating-point rounding mode; a conservative error interval (or exact zero-operand fast path) must certify the stored scalar before accepting a projection, with a cold exact Dekker-Veltkamp `long double` FMA path in round-to-nearest mode and full `std::fma` fallback otherwise. Split decay, speed caps, extreme coefficients and ambiguous rounding boundaries retain exact wide fused behavior. The analytic step coefficients and public state/validation contracts are shared, not separate solvers.

When an application changes the active floating-point rounding mode, it must compile code that observes that environment with the toolchain's rounding-aware floating-point model (for example `-frounding-math` on GCC/Clang or `/fp:strict` on MSVC). Otherwise the compiler may assume round-to-nearest when folding expressions or moving arithmetic across rounding-mode changes. The reactive differential witness and unit tests use these settings on native toolchains; ordinary timing workloads retain the normal optimization flags.

Run `python scripts/benchmark_reactive.py --compiler g++ --out /path/to/fresh-directory --profile` to compare a candidate with the pinned certified v0.2.0 source using the same strict C++17 flags and workloads. The harness reports median per-operation latency for construction, replacement and moving-target updates across float/double scalar and three-component states, ordinary and extreme magnitudes, all reactive regimes, allocation counts, and differential state/error digests (including supported rounding modes). See [reactive performance evidence](docs/reactive-performance.md) for the qualification, results and platform limitations.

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
- `TWINK_CALLGRIND_WITNESS` (default `ON`): enable the optional native Callgrind test when its prerequisites are present.
- `TWINK_INSTALL` (default `ON`): install library targets, headers, and CMake config files.

## Certification

See [docs/certification.md](docs/certification.md) for the contract and gate audit. The CI matrix exercises strict Debug/Release GCC, Clang, MSVC and Emscripten builds, runs all available tests and examples, and configures nine independent consumer builds per gate (each component in each of the installed, add_subdirectory and FetchContent modes).

Run a gate locally with Python 3, CMake, Ninja and the selected compiler. Linux native gates require Valgrind and its Callgrind headers for the instruction-count witness.

```bash
python3 scripts/certify.py --compiler g++ --config Debug --out /tmp/twink-gcc-debug
python3 scripts/certify.py --compiler clang++ --config Debug --sanitize --out /tmp/twink-sanitized
```

For MSVC, run the same script with `--compiler msvc` in a Visual Studio developer command prompt. For WebAssembly, activate the Emscripten SDK (CI uses 4.0.10), ensure Node and Ninja are on PATH, and use `--compiler emscripten`; `emcmake cmake` configures the toolchain and CTest uses its Node emulator for tests/examples and consumers. The cross-compiling gate is single-threaded; native concurrency tests and Callgrind are not supported in that runner. ASan/UBSan/leak checks run on native Linux; the sanitizer build intentionally omits the incompatible Callgrind witness, which is exercised in the regular Linux gates.

The script prints actual compiler flag verification, link dependency evidence, test output (including allocation counts and lookup instruction scaling), and independent consumer results. A missing or failing required compiler/configuration gate is not a certification pass.
