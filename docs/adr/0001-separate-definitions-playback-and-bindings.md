# Separate seekable animation definitions, playback and bindings

Twink is a general-purpose animation library rather than an object-property tween engine. Immutable, reusable Animation Definitions provide pure absolute-time evaluation; independent Players own clocks, loop policies and playback state, and Bindings apply values to application objects. Incremental playback uses the same evaluator and pure playback-policy mapping as direct sampling, avoiding a separate implementation whose output could diverge during scrubbing, replay or offline rendering. A common typed definition contract and non-RTTI erasure seam support keyframe, procedural and heterogeneous compositions without managed playback linkage.

Mutable builders prepare validated definitions with inspectable authored data and precomputed evaluation schedules. Simple Value Tweens do not require a builder, manager, target object or allocation. They belong to twink::evaluation as lightweight local-state controllers over the shared pure evaluator; they do not make the definition or pure query contracts stateful. Reactive Animations (damping and springs) are separately modeled as history-dependent state, not falsely advertised as seekable.

## Consequences

- Sampling never reads/writes a Binding, dispatches a Callback or implicitly reads a clock.
- Definitions can be shared by many Players at different timestamps and sampled concurrently when caller policies are thread-safe.
- Applications own serialization, editing operations, object identities, domain value types and consequences of playback.
- Existing Twink 0.1 APIs and ABI are not compatibility constraints; retain capabilities and useful implementation code rather than the inherited raw-reference/accessor architecture.

The shared definition contract distinguishes a present typed value, successful absence and error. A heterogeneous definition has a typed output layout rather than a mandatory scalar return type; transport is independent of shape. Immutable definitions own authored data and callable state (or explicitly document borrowing). No fixed global value variant is necessary. Deterministic sampling requires deterministic caller policies.

Detectably null function pointers and empty standard function wrappers are rejected with InvalidArgument before wrapping or type erasure, including builder forwarding. Factory validation does not invoke a sampler or assume custom callable truthiness. Borrowed state must remain valid for all uses.
