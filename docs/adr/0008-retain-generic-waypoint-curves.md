# Retain generic waypoint curves rather than specialized path presets

Keep linear and uniform Catmull–Rom waypoint interpolation with equal time per segment, exact endpoints, linear fallback for two points and constant single-point paths. Nonuniform authored timing belongs to Keyframe Tracks. Retire the specialized PopOut path: ordinary keyframes or timeline composition express its move-hold-move behavior without a separate discontinuity-prone preset.

Monotonic tangent guarantees apply to the underlying value curve, not to a composition with intentionally nonmonotonic or overshooting Easing.
