# Managed Players are owned; Retarget is a transition operation

Managers own their registered Players and Binding descriptors, not application targets. Independent Players can be advanced without borrowed registration. Handles follow manager identity across moves and invalidate on release, clear or destruction; terminal samples remain queryable until release by default. This avoids ambiguous ownership and dangling handles while leaving target and payload lifetime explicit.

Retarget is for a transition with an explicit typed destination and starts from the current sampled value, including for setter-only Bindings; it is not a generic operation on heterogeneous or procedural definitions. Those can be replaced or restarted instead. This preserves the distinction between a reusable Animation Definition and an interruptible transition.
