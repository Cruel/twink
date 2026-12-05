// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <new>
#include <type_traits>
#include <utility>
#include <vector>

#include <twink/evaluation/sample.hpp>
#include <twink/evaluation/marker.hpp>
#include <twink/evaluation/tween.hpp>
#include <twink/evaluation/type_id.hpp>
#include <twink/math/config.hpp>
#include <twink/math/error.hpp>
#include <twink/math/time.hpp>

namespace twink {

// Common shape-independent metadata shared across scalar, typed, and heterogeneous
// Animation Definitions so transport (Players) makes no scalar output assumption.
struct DefinitionMetadata {
    Duration duration = Duration::zero();
};

namespace detail {

// Inspect only callable forms with a defined empty state. Custom policies
// need not be bool-convertible and must never be invoked during validation.
template <typename> struct IsStandardFunction : std::false_type {};
template <typename R, typename... Args>
struct IsStandardFunction<std::function<R(Args...)>> : std::true_type {};
template <typename> struct IsReferenceWrapper : std::false_type {};
template <typename T>
struct IsReferenceWrapper<std::reference_wrapper<T>> : std::true_type {};

template <typename Fn>
bool sampler_present(const Fn& sampler) noexcept {
    using Type = std::remove_cv_t<Fn>;
    if constexpr (std::is_pointer_v<Type> || std::is_member_pointer_v<Type>) {
        return sampler != nullptr;
    } else if constexpr (IsStandardFunction<Type>::value) {
        return static_cast<bool>(sampler);
    } else if constexpr (IsReferenceWrapper<Type>::value) {
        return sampler_present(sampler.get());
    } else {
        return true;
    }
}

// Only explicit two-endpoint Tweens carry destination-transition provenance.
// Arbitrary callable/procedural definitions must not acquire Retarget semantics.
template <typename> struct HasExplicitDestination : std::false_type {};
template <typename T, typename Policy>
struct HasExplicitDestination<Tween<T, Policy>> : std::true_type {};

template <typename T>
class TypedDefinitionConcept {
public:
    virtual ~TypedDefinitionConcept() noexcept = default;
    virtual Duration duration() const noexcept = 0;
    virtual Sample<T> sample(Time local_time) const noexcept = 0;
};

template <typename T, typename ConcreteDef>
class TypedDefinitionModel final : public TypedDefinitionConcept<T> {
public:
    explicit TypedDefinitionModel(ConcreteDef def) noexcept(std::is_nothrow_move_constructible_v<ConcreteDef>)
        : def_(std::move(def)) {}

    Duration duration() const noexcept override { return def_.duration(); }
    Sample<T> sample(Time local_time) const noexcept override { return def_.sample(local_time); }

private:
    ConcreteDef def_;
};

template <typename T, typename Fn>
class CallableDefinitionModel final : public TypedDefinitionConcept<T> {
public:
    CallableDefinitionModel(Duration duration, Fn fn) noexcept(std::is_nothrow_move_constructible_v<Fn>)
        : duration_(duration), fn_(std::move(fn)) {}

    Duration duration() const noexcept override { return duration_; }
    Sample<T> sample(Time local_time) const noexcept override { return fn_(local_time); }

private:
    Duration duration_;
    Fn fn_;
};

// Non-RTTI type-erased channel evaluator seam. Writes a constructed T into
// uninitialized aligned slot storage on presence; leaves slot uninitialized on
// absence or error.
class ErasedChannelConcept {
public:
    virtual ~ErasedChannelConcept() noexcept = default;
    virtual Duration duration() const noexcept = 0;
    virtual const TypeOps& type_ops() const noexcept = 0;
    // Returns ok(true) if value was placement-constructed into `uninitialized_slot`,
    // ok(false) if sample is absent (slot left uninitialized), or err(...) on error.
    virtual Result<bool> sample_into(Time local_time, void* uninitialized_slot) const noexcept = 0;
};

struct OutputLayoutData;

} // namespace detail

// Immutable, shareable, non-RTTI type-erased single-output Animation Definition.
// Owns its underlying definition/callable state; copying shares immutable ownership
// so Players or Timelines keep definitions alive safely.
template <typename T>
class TypedDefinition {
public:
    using value_type = T;

    TypedDefinition() noexcept = default;

    template <typename ConcreteDef>
    static Result<TypedDefinition> from(ConcreteDef def) {
        auto* raw = new (std::nothrow) detail::TypedDefinitionModel<T, ConcreteDef>(std::move(def));
        if (raw == nullptr) {
            return Result<TypedDefinition>::err(ErrorCode::AllocationFailed,
                                                "Failed to allocate TypedDefinition.");
        }
        return Result<TypedDefinition>::ok(
            TypedDefinition(std::shared_ptr<const detail::TypedDefinitionConcept<T>>(raw),
                            detail::HasExplicitDestination<std::decay_t<ConcreteDef>>::value));
    }

    // Detect null pointers and empty standard function wrappers before erasure.
    // Caller policies must remain nonthrowing and deterministic; borrowed state
    // must remain valid for every subsequent sample.
    template <typename Fn>
    static Result<TypedDefinition> from_sampler(Duration duration, Fn&& sampler) {
        if (!detail::sampler_present(sampler)) {
            return Result<TypedDefinition>::err(ErrorCode::InvalidArgument, "Sampler is empty.");
        }
        using DecayedFn = std::decay_t<Fn>;
        auto* raw = new (std::nothrow)
            detail::CallableDefinitionModel<T, DecayedFn>(duration, std::forward<Fn>(sampler));
        if (raw == nullptr) {
            return Result<TypedDefinition>::err(ErrorCode::AllocationFailed,
                                                "Failed to allocate callable TypedDefinition.");
        }
        return Result<TypedDefinition>::ok(
            TypedDefinition(std::shared_ptr<const detail::TypedDefinitionConcept<T>>(raw)));
    }

    bool valid() const noexcept { return model_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    Duration duration() const noexcept {
        return model_ ? model_->duration() : Duration::zero();
    }

    DefinitionMetadata metadata() const noexcept { return DefinitionMetadata{duration()}; }

    TypeId value_type_id() const noexcept { return TypeId::of<T>(); }
    bool has_explicit_destination() const noexcept { return valid() && explicit_destination_; }

    Sample<T> sample(Time local_time) const noexcept {
        if (!model_) {
            return Sample<T>::failure(ErrorCode::InvalidDefinition, "TypedDefinition is empty.");
        }
        return model_->sample(local_time);
    }

private:
    explicit TypedDefinition(std::shared_ptr<const detail::TypedDefinitionConcept<T>> model,
                             bool explicit_destination = false) noexcept
        : model_(std::move(model)), explicit_destination_(explicit_destination) {}

    std::shared_ptr<const detail::TypedDefinitionConcept<T>> model_;
    bool explicit_destination_ = false;
};

namespace detail {

template <typename T>
class TypedChannelAdapter final : public ErasedChannelConcept {
    static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
public:
    explicit TypedChannelAdapter(TypedDefinition<T> def) noexcept : def_(std::move(def)) {}

    Duration duration() const noexcept override { return def_.duration(); }
    const TypeOps& type_ops() const noexcept override { return type_ops_of<T>(); }

    Result<bool> sample_into(Time local_time, void* uninitialized_slot) const noexcept override {
        auto sample = def_.sample(local_time);
        if (sample.is_error()) {
            return Result<bool>::err(sample.error());
        }
        if (sample.is_absent()) {
            return Result<bool>::ok(false);
        }
        ::new (uninitialized_slot) T(std::move(sample.value()));
        return Result<bool>::ok(true);
    }

    const TypedDefinition<T>& definition() const noexcept { return def_; }

private:
    TypedDefinition<T> def_;
};

} // namespace detail

// Opaque layout identity distinguishing independently prepared OutputLayouts.
// Copies of a prepared OutputLayout share the same LayoutId; independently
// prepared layouts always receive distinct LayoutIds.
class LayoutId {
public:
    constexpr LayoutId() noexcept = default;
    constexpr bool valid() const noexcept { return value_ != 0; }
    constexpr std::uint64_t raw() const noexcept { return value_; }

    constexpr bool operator==(LayoutId other) const noexcept { return value_ == other.value_; }
    constexpr bool operator!=(LayoutId other) const noexcept { return value_ != other.value_; }

private:
    friend class OutputLayout;
    friend class ContractDefinitionBuilder;
    friend class TimelineBuilder;

    static LayoutId next() noexcept;
    explicit constexpr LayoutId(std::uint64_t value) noexcept : value_(value) {}

    std::uint64_t value_ = 0;
};

struct ChannelSlotInfo {
    std::size_t index = 0;
    const TypeOps* ops = nullptr;
    std::size_t offset = 0;
};

// Typed identity of a Channel within a specific prepared OutputLayout.
template <typename T>
class ChannelHandle {
public:
    using value_type = T;

    constexpr ChannelHandle() noexcept = default;

    constexpr bool valid() const noexcept { return layout_id_.valid() && type_id_.valid(); }
    constexpr LayoutId layout_id() const noexcept { return layout_id_; }
    constexpr std::size_t index() const noexcept { return index_; }
    constexpr TypeId type_id() const noexcept { return type_id_; }

    constexpr bool operator==(const ChannelHandle& other) const noexcept {
        return layout_id_ == other.layout_id_ && index_ == other.index_ && type_id_ == other.type_id_;
    }
    constexpr bool operator!=(const ChannelHandle& other) const noexcept {
        return !(*this == other);
    }

private:
    friend class OutputLayout;
    friend class ContractDefinitionBuilder;

    ChannelHandle(LayoutId layout_id, std::size_t index) noexcept
        : layout_id_(layout_id), index_(index), type_id_(TypeId::of<T>()) {}

    LayoutId layout_id_{};
    std::size_t index_ = 0;
    TypeId type_id_{};
};

// Immutable, shareable description of the typed output slots of a heterogeneous
// Animation Definition. Handles alignment (including over-aligned types) and
// layout identity without RTTI or a universal value variant.
class OutputLayout {
public:
    OutputLayout() noexcept = default;

    bool valid() const noexcept;
    LayoutId id() const noexcept;
    std::size_t channel_count() const noexcept;
    std::size_t buffer_size() const noexcept;
    std::size_t buffer_alignment() const noexcept;

    bool compatible_with(const OutputLayout& other) const noexcept;
    const ChannelSlotInfo* slot_info(std::size_t index) const noexcept;

    template <typename T>
    Result<ChannelHandle<T>> handle(std::size_t index) const noexcept {
        static_assert(std::is_same_v<T, std::decay_t<T>>, "Channel types must be unqualified value types.");
        const auto* slot = slot_info(index);
        if (!slot) {
            return Result<ChannelHandle<T>>::err(ErrorCode::InvalidHandle, "Channel index out of range.");
        }
        if (slot->ops->type_id != TypeId::of<T>()) {
            return Result<ChannelHandle<T>>::err(ErrorCode::TypeMismatch, "Channel type does not match slot type.");
        }
        return Result<ChannelHandle<T>>::ok(ChannelHandle<T>(id(), index));
    }

    template <typename T>
    Result<void> validate_handle(ChannelHandle<T> handle) const noexcept {
        if (!valid() || !handle.valid()) {
            return Result<void>::err(ErrorCode::InvalidHandle, "Channel handle or layout is invalid.");
        }
        if (handle.layout_id() != id()) {
            return Result<void>::err(ErrorCode::IncompatibleLayout,
                                     "Channel handle belongs to a different OutputLayout.");
        }
        const ChannelSlotInfo* slot = slot_info(handle.index());
        if (slot == nullptr || slot->ops == nullptr) {
            return Result<void>::err(ErrorCode::InvalidHandle, "Channel handle index out of range.");
        }
        if (slot->ops->type_id != TypeId::of<T>()) {
            return Result<void>::err(ErrorCode::TypeMismatch, "Channel handle type does not match slot type.");
        }
        return Result<void>::ok();
    }

private:
    friend class ContractDefinitionBuilder;
    friend class TimelineBuilder;

    static Result<OutputLayout> build(LayoutId id, const std::vector<const TypeOps*>& channel_ops);

    explicit OutputLayout(std::shared_ptr<const detail::OutputLayoutData> data) noexcept
        : data_(std::move(data)) {}

    std::shared_ptr<const detail::OutputLayoutData> data_;
};

class HeterogeneousDefinition;

// Reusable caller-owned typed storage prepared once for a compatible OutputLayout.
// Manages alignment, construction, destruction, and nontrivial custom types without
// per-sample heap allocation.
//
// Invalidation contract:
// - Every bulk evaluation clears prior slot values before writing new results.
// - On evaluation error, all constructed slots are destroyed and no slot is readable
//   as a current sample.
// - A successful absent slot holds no stale value from earlier evaluations.
class EvaluationBuffer {
public:
    EvaluationBuffer() noexcept = default;
    EvaluationBuffer(const EvaluationBuffer&) = delete;
    EvaluationBuffer& operator=(const EvaluationBuffer&) = delete;
    EvaluationBuffer(EvaluationBuffer&& other) noexcept;
    EvaluationBuffer& operator=(EvaluationBuffer&& other) noexcept;
    ~EvaluationBuffer() noexcept;

    static Result<EvaluationBuffer> create(OutputLayout layout);

    const OutputLayout& layout() const noexcept { return layout_; }
    bool valid() const noexcept { return layout_.valid(); }
    bool has_valid_sample() const noexcept { return valid_sample_; }

    // Destroys all currently present slot values and invalidates the sample state.
    void clear() noexcept;

    // References remain valid only until the next evaluation attempt, clear,
    // move or destruction of this buffer. Never retain a reference across those operations.
    template <typename T>
    SampleRef<T> read(ChannelHandle<T> handle) const noexcept {
        const auto handle_ok = layout_.validate_handle(handle);
        if (!handle_ok) {
            return SampleRef<T>::failure(handle_ok.error());
        }
        if (!valid_sample_) {
            if (!last_error_.ok()) {
                return SampleRef<T>::failure(last_error_);
            }
            return SampleRef<T>::failure(ErrorCode::NoValidSample,
                                         "EvaluationBuffer does not hold a valid sample.");
        }
        const std::size_t idx = handle.index();
        if (present_[idx] == 0) {
            return SampleRef<T>::absent();
        }
        const ChannelSlotInfo* slot = layout_.slot_info(idx);
        const auto* byte_ptr = static_cast<const unsigned char*>(storage_) + slot->offset;
        return SampleRef<T>::present(*std::launder(reinterpret_cast<const T*>(byte_ptr)));
    }

private:
    friend class HeterogeneousDefinition;

    Result<void> begin_evaluation(const OutputLayout& expected_layout) noexcept;
    void* raw_slot(std::size_t index) noexcept;
    void mark_present(std::size_t index) noexcept;
    void commit_evaluation() noexcept;
    void abort_evaluation(Error error) noexcept;
    void release_storage() noexcept;

    OutputLayout layout_{};
    void* storage_ = nullptr;
    std::size_t storage_alignment_ = 0;
    std::vector<std::uint8_t> present_{};
    bool valid_sample_ = false;
    Error last_error_{};
};

// Immutable, shareable multi-channel Animation Definition.
// Evaluates heterogeneous typed channels without a universal value variant or RTTI.
class HeterogeneousDefinition {
public:
    HeterogeneousDefinition() noexcept = default;

    bool valid() const noexcept { return data_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    Duration duration() const noexcept;
    DefinitionMetadata metadata() const noexcept { return DefinitionMetadata{duration()}; }
    const OutputLayout& output_layout() const noexcept;

    const MarkerTrack& marker_track() const noexcept {
        static const MarkerTrack empty;
        return data_ ? data_->markers : empty;
    }

    // Evaluates all channels into a compatible reusable EvaluationBuffer with zero
    // library heap allocation. Invalidates previous sample state on every call; on
    // error destroys partial slots and leaves no slot readable as a current sample.
    Result<void> evaluate(Time local_time, EvaluationBuffer& buffer) const noexcept;

    // Evaluates only the requested typed channel without invoking unrelated samplers.
    template <typename T>
    Sample<T> sample_channel(ChannelHandle<T> handle, Time local_time) const noexcept {
        if (!valid()) {
            return Sample<T>::failure(ErrorCode::InvalidDefinition,
                                      "HeterogeneousDefinition is empty.");
        }
        const auto handle_ok = output_layout().validate_handle(handle);
        if (!handle_ok) {
            return Sample<T>::failure(handle_ok.error());
        }
        alignas(T) unsigned char raw_storage[sizeof(T)];
        const auto status = sample_channel_erased(handle.index(), local_time, raw_storage);
        if (!status) {
            return Sample<T>::failure(status.error());
        }
        if (!status.value()) {
            return Sample<T>::absent();
        }
        T* ptr = std::launder(reinterpret_cast<T*>(raw_storage));
        Sample<T> result = Sample<T>::present(std::move(*ptr));
        ptr->~T();
        return result;
    }

private:
    friend class ContractDefinitionBuilder;
    friend class TimelineBuilder;

    struct Data {
        Duration duration = Duration::zero();
        OutputLayout layout{};
        MarkerTrack markers;
        std::vector<std::shared_ptr<const detail::ErasedChannelConcept>> channels{};
    };

    explicit HeterogeneousDefinition(std::shared_ptr<const Data> data) noexcept
        : data_(std::move(data)) {}

    Result<bool> sample_channel_erased(std::size_t index,
                                       Time local_time,
                                       void* uninitialized_slot) const noexcept;

    std::shared_ptr<const Data> data_;
};

// Minimal public multi-channel contract fixture established in #2 to exercise
// the shared definition, output layout, non-RTTI type identity, aligned lifetime,
// and single-channel isolation contracts.
//
// NOTE: This is a contract fixture, not the production Timeline (#8/#9) or
// Binding (#12) implementation.
class ContractDefinitionBuilder {
public:
    ContractDefinitionBuilder() noexcept : layout_id_(LayoutId::next()) {}
    ContractDefinitionBuilder(const ContractDefinitionBuilder&) = delete;
    ContractDefinitionBuilder& operator=(const ContractDefinitionBuilder&) = delete;
    ContractDefinitionBuilder(ContractDefinitionBuilder&& other) noexcept
        : layout_id_(other.layout_id_),
          has_explicit_duration_(other.has_explicit_duration_),
          explicit_duration_(other.explicit_duration_),
          channels_(std::move(other.channels_)) {
        other.layout_id_ = LayoutId::next();
        other.has_explicit_duration_ = false;
        other.explicit_duration_ = Duration::zero();
        other.channels_.clear();
    }
    ContractDefinitionBuilder& operator=(ContractDefinitionBuilder&& other) noexcept {
        if (this != &other) {
            layout_id_ = other.layout_id_;
            has_explicit_duration_ = other.has_explicit_duration_;
            explicit_duration_ = other.explicit_duration_;
            channels_ = std::move(other.channels_);
            other.layout_id_ = LayoutId::next();
            other.has_explicit_duration_ = false;
            other.explicit_duration_ = Duration::zero();
            other.channels_.clear();
        }
        return *this;
    }
    ~ContractDefinitionBuilder() noexcept = default;

    template <typename T>
    Result<ChannelHandle<T>> add_channel(TypedDefinition<T> definition) {
        if (!definition.valid()) {
            return Result<ChannelHandle<T>>::err(ErrorCode::InvalidDefinition,
                                                 "Cannot add an empty TypedDefinition channel.");
        }
        auto* raw = new (std::nothrow) detail::TypedChannelAdapter<T>(std::move(definition));
        if (raw == nullptr) {
            return Result<ChannelHandle<T>>::err(ErrorCode::AllocationFailed,
                                                 "Failed to allocate erased channel adapter.");
        }
        const std::size_t index = channels_.size();
        channels_.emplace_back(raw);
        return Result<ChannelHandle<T>>::ok(ChannelHandle<T>(layout_id_, index));
    }

    template <typename T, typename Policy>
    Result<ChannelHandle<T>> add_channel(Tween<T, Policy> tween) {
        auto erased = TypedDefinition<T>::from(std::move(tween));
        if (!erased) {
            return Result<ChannelHandle<T>>::err(erased.error());
        }
        return add_channel(std::move(erased.value()));
    }

    template <typename T, typename Fn>
    Result<ChannelHandle<T>> add_sampler_channel(Duration channel_duration, Fn&& sampler) {
        auto erased = TypedDefinition<T>::from_sampler(channel_duration, std::forward<Fn>(sampler));
        if (!erased) {
            return Result<ChannelHandle<T>>::err(erased.error());
        }
        return add_channel(std::move(erased.value()));
    }

    void set_duration(Duration authored_duration) noexcept {
        has_explicit_duration_ = true;
        explicit_duration_ = authored_duration;
    }

    Result<HeterogeneousDefinition> build();

private:
    LayoutId layout_id_{};
    bool has_explicit_duration_ = false;
    Duration explicit_duration_ = Duration::zero();
    std::vector<std::shared_ptr<const detail::ErasedChannelConcept>> channels_{};
};

} // namespace twink
