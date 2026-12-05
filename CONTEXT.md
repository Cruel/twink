# Twink

Twink is a general-purpose C++ value animation library. It describes and evaluates values over time, manages playback, and supports reactive motion independently of the application that consumes the values.

## Language

### Definitions and evaluation

**Animation Definition**:
A reusable, seekable description of how a value or collection of values varies with time. It contains no playback state or bound application objects.
_Avoid_: Animation instance (when referring to the reusable definition)

**Tween**:
An Animation Definition that interpolates between two values over a specified duration.

**Keyframe**:
An authored value at a specific timestamp, with optional interpolation, easing and tangent information for adjacent segments.

**Keyframe Track**:
A time-ordered collection of Keyframes defining a single typed value over time.

**Easing**:
A function that remaps normalized progress before interpolation.

**Interpolation**:
The combination of values at a specified progress using an appropriate value-type policy.
_Avoid_: Easing (when referring to value combination)

**Procedural Animation**:
An Animation Definition whose value is computed directly from its time argument rather than authored Keyframes.

**Sample**:
The typed value or Channel Contributions of an Animation Definition at a specified timestamp, independent of playback history; a successful absence is distinct from an evaluation error.

**Authored Duration**:
The declared time span of an Animation Definition, which may extend beyond its final Keyframe or Scheduled Segment.

**Extrapolation**:
The behavior of a Keyframe Track outside its authored keyframe range.

### Composition

**Channel**:
A caller-identified, typed output of a Timeline, independent of any bound application property.

**Timeline**:
An Animation Definition that composes animations and Channels on a common time axis.

**Scheduled Segment**:
An animation placed within a Timeline at a specified offset, with a defined interval of active contribution.

**Evaluation Buffer**:
Reusable typed storage for the Contributions of a compatible Timeline at a sampled timestamp.

**Channel Handle**:
A typed identity of a Channel within a compatible prepared output layout.

**Contribution**:
A value supplied to a Channel at a timestamp; its absence is distinct from any actual value, including zero.

**Blend Policy**:
An explicit rule for combining concurrent Contributions to the same Channel.

**Marker**:
An authored timestamped identifier, optionally associated with caller-defined payload data, whose traversal may be observed during playback.

### Playback and application

**Playback Policy**:
The timing rules that map an explicit elapsed coordinate to an Animation Definition's local time, including rate, range, delays and repetition.

**Transport Coordinate**:
The accumulated scaled time along a playback schedule, relative to its initial traversal and orientation, before mapping to definition-local time.

**Normalized Progress**:
The raw fraction of the applicable local time interval from its start to the Playhead, independent of Easing or direction of travel.

**Player**:
An independent playback instance of an Animation Definition, with its own playhead, playback policy and event state.

**Playhead**:
The current time position of a Player within its Animation Definition.

**Seek**:
An explicit relocation of a Playhead; it does not dispatch traversal events by default.
_Avoid_: Advance (when relocating without traversal)

**Finish**:
An explicit settlement at a selected terminal playback position, optionally traversing remaining Markers.

**Cancellation**:
An interruption that stops playback without traversing remaining Markers or forcing a terminal value.
_Avoid_: Finish (when stopping at the current value)

**Advance**:
Movement of a Player through time according to its playback policy, including observable boundary and Marker crossings.

**Event**:
An ordered observation of a playback lifecycle change or a Marker crossing.

**Event Batch**:
The ordered Events committed by a successful playback operation; an operation rejected for insufficient capacity commits no partial batch.

**Callback**:
A callable registered with a playback instance to receive Events.

**Binding**:
An association between an animation output and a consumer's destination property or setter.

**Manager**:
An optional owner and coordinator of multiple Players and their Binding descriptors, not the application objects they animate.

**Managed Handle**:
A manager-scoped identity for safely referring to a managed playback instance.

**Value Tween**:
A self-contained, interruptible transition of a value toward a target, independent of a Binding or Manager.

### Reactive motion

**Reactive Animation**:
A history-dependent evolution of a value in response to changing external targets, distinct from a seekable Animation Definition.

**Damped Value**:
A first-order Reactive Animation that approaches a target through exponential damping, without independent velocity state. Also called exponential damping (ExponentialDamp).
_Avoid_: SmoothDamp (when referring to first-order damping)

**SmoothDamp**:
A second-order, velocity-aware Reactive Animation that smoothly approaches a changing target, optionally with a speed constraint.
_Avoid_: ExponentialDamp (when referring to velocity-aware smoothing)

**Spring**:
A Reactive Animation with displacement and velocity evolving under a damped spring response.

**Snap**:
An immediate assignment of a value, with the associated transition or reactive state reset.

**Retarget**:
A change of destination beginning from the current animated value rather than its original start.
