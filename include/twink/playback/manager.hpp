// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <algorithm>
#include <limits>
#include <memory>
#include <optional>
#include <type_traits>
#include <utility>
#include <vector>

#include <twink/playback/binding.hpp>
#include <twink/playback/player.hpp>

namespace twink {

namespace detail {
struct ManagerIdentity {};
template <typename Definition> struct ManagedBindings;
template <typename T> struct ManagedBindings<TypedDefinition<T>> {
    using type = std::optional<Binding<T>>;
};
template <> struct ManagedBindings<HeterogeneousDefinition> {
    using type = TimelineBindings;
};
} // namespace detail

// An identity token contains no Player or Manager pointer. Keeping a token
// alive does not keep the Manager or its targets alive.
class ManagedId {
public:
    ManagedId() = default;
    bool operator==(const ManagedId& other) const noexcept {
        return identity_ == other.identity_ && serial_ == other.serial_;
    }
    bool operator!=(const ManagedId& other) const noexcept { return !(*this == other); }

private:
    friend class Manager;
    ManagedId(std::shared_ptr<const detail::ManagerIdentity> identity, std::uint64_t serial)
        : identity_(std::move(identity)), serial_(serial) {}
    std::shared_ptr<const detail::ManagerIdentity> identity_;
    std::uint64_t serial_ = 0;
};

template <typename Definition>
class ManagedHandle {
public:
    ManagedHandle() = default;
    const ManagedId& id() const noexcept { return id_; }
    bool operator==(const ManagedHandle& other) const noexcept { return id_ == other.id_; }
    bool operator!=(const ManagedHandle& other) const noexcept { return !(*this == other); }

private:
    friend class Manager;
    explicit ManagedHandle(ManagedId id) noexcept : id_(std::move(id)) {}
    ManagedId id_;
};

struct ManagedEvent {
    ManagedId player;
    Event event;
};

struct ManagedEventBuffer {
    ManagedEvent* data = nullptr;
    std::size_t capacity = 0;
    EventDelivery delivery = EventDelivery::CollectOnly;
    static ManagedEventBuffer dispatch_only() noexcept { return {nullptr, 0, EventDelivery::DispatchOnly}; }
};

// Owns independent Players and their Binding descriptors. Mutations are rejected
// during evaluation and setter execution; safe callback commands can run after
// the committed batch is collected. Read-only queries remain available.
// No thread safety is implied.
class Manager {
    struct Entry {
        explicit Entry(ManagedId id) : id(std::move(id)) {}
        virtual ~Entry() = default;
        virtual TypeId type() const noexcept = 0;
        virtual EventBatch prepare_advance(Time delta) noexcept = 0;
        virtual Result<void> stage() noexcept = 0;
        virtual void discard() noexcept = 0;
        virtual void commit() noexcept = 0;
        virtual void write() noexcept = 0;
        virtual void emit(ManagedEvent*& destination, detail::DispatchQueue* dispatch) noexcept = 0;
        ManagedId id;
    };

    template <typename Definition>
    struct Model final : Entry {
        using Bindings = typename detail::ManagedBindings<Definition>::type;
        Model(ManagedId id, Player<Definition> player, Bindings bindings)
            : Entry(std::move(id)), player(std::make_unique<Player<Definition>>(std::move(player))), bindings(std::move(bindings)) {}
        TypeId type() const noexcept override { return TypeId::of<Definition>(); }
        EventBatch prepare_advance(Time delta) noexcept override {
            return player->prepare([delta](auto& next) { return next.advance(delta); }, max_count);
        }
        Result<void> stage() noexcept override { return player->stage_prepared(); }
        void discard() noexcept override { player->discard_prepared(); }
        void commit() noexcept override { player->commit_prepared(); }
        void write() noexcept override {
            if (!player->prepared_evaluates()) return;
            if constexpr (std::is_same_v<Definition, HeterogeneousDefinition>) {
                bindings.apply_validated(player->current_sample());
            } else if (bindings) {
                (void)bindings->apply(player->current_sample());
            }
        }
        void emit(ManagedEvent*& destination, detail::DispatchQueue* dispatch) noexcept override {
            player->emit_prepared([&](Event event) noexcept {
                if (destination) *destination++ = {this->id, event};
                if (dispatch) dispatch->append(event, player->callbacks_);
            });
        }
        std::unique_ptr<Player<Definition>> player;
        Bindings bindings;
    };


public:
    Manager() = default;
    ~Manager() { busy_ = true; auto removed = std::move(entries_); }
    Manager(const Manager&) = delete;
    Manager& operator=(const Manager&) = delete;

    // Move transfers identity. A move attempted from inside a callback/setter/evaluator
    // cannot transfer an active Manager: construction leaves the new Manager
    // empty and assignment leaves both unchanged.
    Manager(Manager&& other) noexcept {
        if (!other.busy_ && !other.dispatch_.active()) transfer(other);
    }
    Manager& operator=(Manager&& other) noexcept {
        if (this != &other && !busy_ && !other.busy_ && !dispatch_.active() && !other.dispatch_.active()) {
            detail::PlaybackMutationGuard guard(busy_);
            detail::PlaybackMutationGuard source(other.busy_);
            auto removed = std::move(entries_);
            transfer(other);
        }
        return *this;
    }

    std::size_t size() const noexcept { return entries_.size(); }

    Result<void> reserve_dispatch(std::size_t capacity) {
        if (busy_) return Result<void>::err(busy_error());
        return dispatch_.reserve(capacity);
    }

    template <typename D, typename Fn>
    Result<Subscription> subscribe(ManagedHandle<D> handle, Fn fn) {
        return subscribe(handle, std::nullopt, std::move(fn));
    }
    template <typename D, typename Fn>
    Result<Subscription> subscribe(ManagedHandle<D> handle, std::optional<EventKind> kind, Fn fn) {
        if (busy_) return Result<Subscription>::err(busy_error());
        auto* entry = find(handle);
        if (!entry) return Result<Subscription>::err(handle_error());
        detail::PlaybackMutationGuard guard(busy_);
        return entry->player->callbacks_.subscribe(kind, std::move(fn));
    }
    template <typename D, typename Fn>
    Result<Subscription> on_update(ManagedHandle<D> handle, Fn fn) {
        return subscribe(handle, EventKind::Updated, std::move(fn));
    }
    template <typename D, typename Fn>
    Result<void> once(ManagedHandle<D> handle, EventKind kind, Fn fn) {
        if (busy_) return Result<void>::err(busy_error());
        auto* entry = find(handle);
        if (!entry) return Result<void>::err(handle_error());
        detail::PlaybackMutationGuard guard(busy_);
        return entry->player->callbacks_.once(kind, std::move(fn));
    }
    template <typename D, typename Fn>
    Result<void> on_complete(ManagedHandle<D> handle, Fn fn) {
        return once(handle, EventKind::Completed, std::move(fn));
    }

    // Register owned idle Players or transfer an existing Player. Registration
    // does not apply a sample; the next sampling operation does.
    template <typename T>
    Result<ManagedHandle<TypedDefinition<T>>> add(Player<TypedDefinition<T>>&& player,
                                                 std::optional<Binding<T>> binding = std::nullopt) {
        return insert(std::move(player), std::move(binding));
    }
    template <typename T>
    Result<ManagedHandle<TypedDefinition<T>>> add(Player<TypedDefinition<T>>&& player, Binding<T> binding) {
        return add(std::move(player), std::optional<Binding<T>>(std::move(binding)));
    }
    Result<ManagedHandle<HeterogeneousDefinition>> add(Player<HeterogeneousDefinition>&& player,
                                                       TimelineBindings bindings = {}) {
        return insert(std::move(player), std::move(bindings));
    }

    template <typename T>
    Result<ManagedHandle<TypedDefinition<T>>> add(TypedDefinition<T> definition, Binding<T> binding) {
        if (busy_) return Result<ManagedHandle<TypedDefinition<T>>>::err(busy_error());
        auto player = Player<TypedDefinition<T>>::create(std::move(definition));
        if (!player) return Result<ManagedHandle<TypedDefinition<T>>>::err(player.error());
        return add(std::move(player).value(), std::move(binding));
    }
    Result<ManagedHandle<HeterogeneousDefinition>> add(HeterogeneousDefinition definition,
                                                       TimelineBindings bindings = {}) {
        if (busy_) return Result<ManagedHandle<HeterogeneousDefinition>>::err(busy_error());
        auto player = Player<HeterogeneousDefinition>::create(std::move(definition));
        if (!player) return Result<ManagedHandle<HeterogeneousDefinition>>::err(player.error());
        return add(std::move(player).value(), std::move(bindings));
    }

    // An explicitly typed destination transition is eligible for Retarget.
    // The shared typed definition retains explicit Tween provenance through erasure.
    template <typename T, typename Policy>
    Result<ManagedHandle<TypedDefinition<T>>> add_transition(Tween<T, Policy> tween, Binding<T> binding) {
        using D = TypedDefinition<T>;
        if (busy_) return Result<ManagedHandle<D>>::err(busy_error());
        auto definition = D::from(std::move(tween));
        if (!definition) return Result<ManagedHandle<D>>::err(definition.error());
        return add(std::move(definition).value(), std::move(binding));
    }

    template <typename D>
    Result<PlayerState> status(ManagedHandle<D> handle) const noexcept {
        const auto* entry = find(handle);
        if (!entry) return Result<PlayerState>::err(handle_error());
        return Result<PlayerState>::ok(entry->player->state());
    }

    template <typename D>
    using SampleType = std::remove_reference_t<decltype(std::declval<const Player<D>&>().current_sample())>;

    // Borrowed sample pointer; invalidated by the next sampling operation on
    // that Player, release, clear or destruction. No target reads.
    template <typename D>
    Result<const SampleType<D>*> sample(ManagedHandle<D> handle) const noexcept {
        const auto* entry = find(handle);
        if (!entry) return Result<const SampleType<D>*>::err(handle_error());
        return Result<const SampleType<D>*>::ok(&entry->player->current_sample());
    }

    template <typename D>
    Result<evaluation::MappedTime> position(ManagedHandle<D> handle) const noexcept {
        const auto* entry = find(handle);
        if (!entry) return Result<evaluation::MappedTime>::err(handle_error());
        return Result<evaluation::MappedTime>::ok(entry->player->position());
    }

    template <typename D>
    Result<D> definition(ManagedHandle<D> handle) const noexcept {
        const auto* entry = find(handle);
        if (!entry) return Result<D>::err(handle_error());
        return Result<D>::ok(entry->player->definition());
    }

    template <typename D>
    EventBatch play(ManagedHandle<D> handle, ManagedEventBuffer output) noexcept {
        return operate(handle, output, [](auto& next) { return next.play(); });
    }
    template <typename D>
    EventBatch restart(ManagedHandle<D> handle, ManagedEventBuffer output) noexcept {
        return operate(handle, output, [](auto& next) { return next.restart(); });
    }
    template <typename D>
    EventBatch cancel(ManagedHandle<D> handle, ManagedEventBuffer output) noexcept {
        return operate(handle, output, [](auto& next) { return next.cancel(); });
    }
    template <typename D>
    EventBatch finish(ManagedHandle<D> handle, ManagedEventBuffer output,
                      FinishMode mode = FinishMode::SkipMarkers,
                      std::optional<std::uint64_t> terminal = std::nullopt) noexcept {
        return operate(handle, output, [=](auto& next) { return next.finish(mode, terminal); });
    }
    template <typename D>
    EventBatch pause(ManagedHandle<D> handle, ManagedEventBuffer output) noexcept {
        return operate(handle, output, [](auto& next) { return next.pause(); });
    }
    template <typename D>
    EventBatch resume(ManagedHandle<D> handle, ManagedEventBuffer output) noexcept {
        return operate(handle, output, [](auto& next) { return next.resume(); });
    }
    template <typename D>
    EventBatch set_rate(ManagedHandle<D> handle, double rate, ManagedEventBuffer output = {}) noexcept {
        return operate(handle, output, [=](auto& next) { return next.set_rate(rate); });
    }
    template <typename D>
    EventBatch set_policy(ManagedHandle<D> handle, evaluation::PlaybackPolicy policy) noexcept {
        if (busy_) return EventBatch(0, busy_error());
        const auto* entry = find(handle);
        if (!entry) return EventBatch(0, handle_error());
        if (policy.end > entry->player->definition().duration().as_time())
            return EventBatch(0, {ErrorCode::InvalidArgument, "Playback range exceeds the definition."});
        return operate(handle, {}, [=](auto& next) { return next.set_policy(policy); });
    }
    template <typename D>
    EventBatch seek(ManagedHandle<D> handle, Time local, std::uint64_t iteration,
                    SeekMode mode = SeekMode::Silent, ManagedEventBuffer output = {}) noexcept {
        return operate(handle, output, [=](auto& next) { return next.seek(local, iteration, mode); });
    }
    template <typename D>
    EventBatch seek(ManagedHandle<D> handle, Time local) noexcept {
        return operate(handle, {}, [=](auto& next) {
            return next.seek(local, next.position().iteration, SeekMode::Silent);
        });
    }

    template <typename D>
    EventBatch seek_transport(ManagedHandle<D> handle, Time coordinate, SeekMode mode = SeekMode::Silent,
                              ManagedEventBuffer output = {}) noexcept {
        return operate(handle, output, [=](auto& next) { return next.seek_transport({coordinate, 0}, mode); });
    }

    // Count all Events first; stage all samples, commit them, apply all present
    // bound values, then collect Events in stable registration order.
    // No per-update library allocation or partial output on failure.
    EventBatch update(Time delta, ManagedEventBuffer output) noexcept {
        if (busy_ || dispatch_.active()) return EventBatch(0, busy_error());
        if (delta < Time::zero()) return EventBatch(0, {ErrorCode::NegativeDelta, "Advance delta must be nonnegative."});
        if (const auto error = detail::validate_event_output(output); !error.ok()) return EventBatch(0, error);
        if (const auto error = dispatch_.validate_collection(output); !error.ok()) return EventBatch(0, error);
        detail::PlaybackMutationGuard guard(busy_);
        std::size_t total = 0;
        for (auto& entry : entries_) {
            const auto batch = entry->prepare_advance(delta);
            if (!batch) {
                discard_all();
                return batch;
            }
            if (batch.size() > max_count - total) {
                discard_all();
                return EventBatch(0, {ErrorCode::EventCountOverflow, "Manager Event count overflow."});
            }
            total += batch.size();
        }
        if (total > detail::collection_capacity(output)) {
            discard_all();
            return capacity_error(total);
        }
        if (detail::dispatches_events(output.delivery)) {
            const auto capacity = dispatch_.check(total);
            if (!capacity) {
                discard_all();
                return capacity;
            }
        }
        for (auto& entry : entries_) {
            const auto staged = entry->stage();
            if (!staged) {
                discard_all();
                return EventBatch(0, staged.error());
            }
        }
        for (auto& entry : entries_) entry->commit();
        for (auto& entry : entries_) entry->write();
        auto* destination = output.data;
        for (auto& entry : entries_) entry->emit(destination, dispatch_for(output));
        guard.release();
        dispatch_.drain(output, total);
        return EventBatch(total);
    }

    // Retarget starts a fresh forward, once, no-delay transition at the
    // committed sample (not at the target property). Emits Started for the
    // replacement traversal, not Cancelled/Completed for the old traversal.
    template <typename T, typename DurationInput, typename Policy = LinearInterpolation>
    EventBatch retarget(ManagedHandle<TypedDefinition<T>> handle, T destination, DurationInput duration,
                        ManagedEventBuffer output, Easing easing = {}, Policy policy = {}) {
        if (busy_) return EventBatch(0, busy_error());
        if (const auto error = detail::validate_event_output(output); !error.ok()) return EventBatch(0, error);
        if (const auto error = dispatch_.validate_collection(output); !error.ok()) return EventBatch(0, error);
        auto* entry = find(handle);
        if (!entry) return EventBatch(0, handle_error());
        if (!entry->player->definition().has_explicit_destination())
            return EventBatch(0, {ErrorCode::UnsupportedPolicy, "Retarget requires an explicit destination transition."});
        const auto& source = entry->player->current_sample();
        if (!source.is_present())
            return EventBatch(0, {ErrorCode::NoValidSample, "Retarget requires a present committed sample."});
        detail::PlaybackMutationGuard guard(busy_);
        auto tween = Tween<T, Policy>::create(source.value(), std::move(destination), duration, easing, std::move(policy));
        if (!tween) return EventBatch(0, tween.error());
        auto definition = TypedDefinition<T>::from(std::move(tween).value());
        if (!definition) return EventBatch(0, definition.error());
        auto replacement = Player<TypedDefinition<T>>::create(std::move(definition).value());
        if (!replacement) return EventBatch(0, replacement.error());
        auto& player = replacement.value();
        const auto batch = player.prepare([](auto& next) { return next.play(); }, detail::collection_capacity(output));
        if (!batch) return batch;
        if (detail::dispatches_events(output.delivery)) {
            const auto capacity = dispatch_.check(batch.size());
            if (!capacity) return capacity;
        }
        const auto staged = player.stage_prepared();
        if (!staged) return EventBatch(0, staged.error());
        // Commit and emit on replacement: its traversal plan borrows its
        // immutable definition, which the moved Player retains.
        player.callbacks_ = std::move(entry->player->callbacks_);
        auto old = std::exchange(entry->player, std::make_unique<Player<TypedDefinition<T>>>(std::move(player)));
        entry->commit();
        entry->write();
        auto* out = output.data;
        entry->emit(out, dispatch_for(output));
        old.reset(); // dispose of replaced state before callback delivery
        guard.release();
        dispatch_.drain(output, batch.size());
        return batch;
    }

    template <typename T, typename U, typename DurationInput, typename Policy = LinearInterpolation,
              std::enable_if_t<!std::is_same_v<T, std::decay_t<U>>, int> = 0>
    EventBatch retarget(ManagedHandle<TypedDefinition<T>> handle, U&&, DurationInput,
                        ManagedEventBuffer, Easing = {}, Policy = {}) noexcept {
        if (busy_) return EventBatch(0, busy_error());
        if (!find(handle)) return EventBatch(0, handle_error());
        return EventBatch(0, {ErrorCode::TypeMismatch, "Retarget destination type does not match."});
    }
    template <typename T, typename DurationInput, typename Policy = LinearInterpolation>
    EventBatch retarget(ManagedHandle<HeterogeneousDefinition> handle, T&&, DurationInput,
                        ManagedEventBuffer, Easing = {}, Policy = {}) noexcept {
        if (busy_) return EventBatch(0, busy_error());
        if (!find(handle)) return EventBatch(0, handle_error());
        return EventBatch(0, {ErrorCode::UnsupportedPolicy, "Heterogeneous definitions cannot be retargeted."});
    }

    // Release any registration, even an unfinished one, without traversal,
    // bound writes or notifications. Other handles are unaffected.
    template <typename D>
    Result<void> release(ManagedHandle<D> handle) noexcept {
        if (busy_) return Result<void>::err(busy_error());
        auto* found = find(handle);
        if (!found) return Result<void>::err(handle_error());
        detail::PlaybackMutationGuard guard(busy_);
        const auto it = std::find_if(entries_.begin(), entries_.end(),
                                    [found](const auto& entry) { return entry.get() == found; });
        // Remove from the registry before destroying user-owned callable state.
        auto removed = std::move(*it);
        entries_.erase(it);
        return Result<void>::ok();
    }
    Result<void> clear() noexcept {
        if (busy_) return Result<void>::err(busy_error());
        detail::PlaybackMutationGuard guard(busy_);
        auto removed = std::move(entries_);
        entries_.clear();
        return Result<void>::ok();
    }

private:
    static constexpr auto max_count = std::numeric_limits<std::size_t>::max();
    static Error busy_error() noexcept { return detail::callback_busy_error(); }
    static Error handle_error() noexcept { return {ErrorCode::InvalidHandle, "Stale, foreign or invalid Managed Handle."}; }
    detail::DispatchQueue* dispatch_for(ManagedEventBuffer output) noexcept {
        return detail::dispatches_events(output.delivery) ? &dispatch_ : nullptr;
    }
    static EventBatch capacity_error(std::size_t count) noexcept {
        return EventBatch(count, {ErrorCode::EventCapacityExceeded, "Manager Event storage is too small."});
    }

    void transfer(Manager& other) noexcept {
        identity_ = std::move(other.identity_);
        next_serial_ = std::exchange(other.next_serial_, 1);
        entries_ = std::move(other.entries_);
        dispatch_ = std::move(other.dispatch_);
        other.entries_.clear();
    }

    template <typename D>
    const Model<D>* find(ManagedHandle<D> handle) const noexcept {
        if (!identity_ || handle.id_.identity_ != identity_) return nullptr;
        for (const auto& entry : entries_) {
            if (entry->id == handle.id_ && entry->type() == TypeId::of<D>())
                return static_cast<const Model<D>*>(entry.get());
        }
        return nullptr;
    }
    template <typename D>
    Model<D>* find(ManagedHandle<D> handle) noexcept {
        return const_cast<Model<D>*>(std::as_const(*this).find(handle));
    }

    template <typename D>
    Result<ManagedHandle<D>> insert(Player<D>&& player, typename Model<D>::Bindings bindings) {
        using R = Result<ManagedHandle<D>>;
        if (busy_) return R::err(busy_error());
        if (player.busy_ || player.dispatch_.active()) return R::err(busy_error());
        if (!player.definition().valid()) return R::err(ErrorCode::InvalidDefinition, "Invalid Player definition.");
        if constexpr (std::is_same_v<D, HeterogeneousDefinition>) {
            const auto valid = bindings.validate(player.definition().output_layout());
            if (!valid) return R::err(valid.error());
        } else if (bindings && !bindings->valid()) {
            return R::err(ErrorCode::InvalidArgument, "Invalid Binding.");
        }
        if (next_serial_ == 0) return R::err(ErrorCode::InvalidHandle, "Manager identity space exhausted.");
        detail::PlaybackMutationGuard guard(busy_);
        if (!identity_) identity_ = std::make_shared<detail::ManagerIdentity>();
        ManagedId id(identity_, next_serial_++);
        entries_.push_back(std::make_unique<Model<D>>(id, std::move(player), std::move(bindings)));
        return R::ok(ManagedHandle<D>(std::move(id)));
    }

    template <typename D, typename Operation>
    EventBatch operate(ManagedHandle<D> handle, ManagedEventBuffer output, Operation operation) noexcept {
        if (busy_) return EventBatch(0, busy_error());
        if (const auto error = detail::validate_event_output(output); !error.ok()) return EventBatch(0, error);
        if (const auto error = dispatch_.validate_collection(output); !error.ok()) return EventBatch(0, error);
        auto* entry = find(handle);
        if (!entry) return EventBatch(0, handle_error());
        detail::PlaybackMutationGuard guard(busy_);
        const auto batch = entry->player->prepare(operation, detail::collection_capacity(output));
        if (!batch) return batch;
        if (detail::dispatches_events(output.delivery)) {
            const auto capacity = dispatch_.check(batch.size());
            if (!capacity) {
                entry->discard();
                return capacity;
            }
        }
        const auto staged = entry->stage();
        if (!staged) {
            entry->discard();
            return EventBatch(0, staged.error());
        }
        entry->commit();
        entry->write();
        auto* destination = output.data;
        entry->emit(destination, dispatch_for(output));
        guard.release();
        dispatch_.drain(output, batch.size());
        return batch;
    }

    void discard_all() noexcept {
        for (auto& entry : entries_) entry->discard();
    }

    std::shared_ptr<const detail::ManagerIdentity> identity_;
    std::vector<std::unique_ptr<Entry>> entries_;
    std::uint64_t next_serial_ = 1;
    bool busy_ = false;
    detail::DispatchQueue dispatch_;
};

// Value-owned fluent builder. Abandoning it releases its callable state;
// no Manager registration exists until add(). Source is captured explicitly
// (direct-reference overload reads the property at builder construction).
template <typename T>
class TransitionBuilder {
public:
    TransitionBuilder(Binding<T> binding, T source)
        : binding_(std::move(binding)), source_(std::move(source)) {}
    TransitionBuilder& to(T destination) { destination_.emplace(std::move(destination)); return *this; }
    TransitionBuilder& over(Duration duration) noexcept { duration_ = duration; return *this; }
    TransitionBuilder& ease(Easing easing) noexcept { easing_ = easing; return *this; }

    template <typename Policy = LinearInterpolation>
    Result<ManagedHandle<TypedDefinition<T>>> add(Manager& manager, Policy policy = {}) const {
        if (!destination_ || !duration_)
            return Result<ManagedHandle<TypedDefinition<T>>>::err(ErrorCode::InvalidArgument, "Transition requires destination and duration.");
        auto tween = Tween<T, Policy>::create(source_, *destination_, *duration_, easing_, std::move(policy));
        if (!tween) return Result<ManagedHandle<TypedDefinition<T>>>::err(tween.error());
        return manager.add_transition(std::move(tween).value(), binding_);
    }

private:
    Binding<T> binding_;
    T source_;
    std::optional<T> destination_;
    std::optional<Duration> duration_;
    Easing easing_{};
};

template <typename T>
TransitionBuilder<T> animate(Binding<T> binding, T source) {
    return TransitionBuilder<T>(std::move(binding), std::move(source));
}
template <typename T>
TransitionBuilder<T> animate(T& target) {
    return animate(Binding<T>::reference(target), T(target));
}

} // namespace twink
