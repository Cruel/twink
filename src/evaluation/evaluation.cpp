// Copyright (c) 2026 Thomas Edvalson
// SPDX-License-Identifier: MIT

#include <twink/evaluation.hpp>

#include <algorithm>
#include <atomic>
#include <limits>
#include <new>

namespace twink {

namespace detail {

struct OutputLayoutData {
    LayoutId id{};
    std::vector<ChannelSlotInfo> slots{};
    std::size_t buffer_size = 0;
    std::size_t buffer_alignment = alignof(std::max_align_t);
};

} // namespace detail

namespace {

std::atomic<std::uint64_t> g_next_layout_id{1};

bool is_power_of_two(std::size_t value) noexcept {
    return value != 0 && (value & (value - 1)) == 0;
}

Result<std::size_t> align_up(std::size_t offset, std::size_t alignment) noexcept {
    if (!is_power_of_two(alignment)) {
        return Result<std::size_t>::err(ErrorCode::InvalidDefinition, "Slot alignment must be a power of two.");
    }
    const std::size_t mask = alignment - 1;
    if (offset > std::numeric_limits<std::size_t>::max() - mask) {
        return Result<std::size_t>::err(ErrorCode::InvalidDefinition, "Output layout size overflow.");
    }
    return Result<std::size_t>::ok((offset + mask) & ~mask);
}

} // namespace

ComponentBuildInfo evaluation_build_info() noexcept {
    return ComponentBuildInfo{
        BuildConfig::cxx_standard,
        BuildConfig::strict_enforced,
        BuildConfig::rtti_enabled,
        BuildConfig::exceptions_enabled,
    };
}

LayoutId LayoutId::next() noexcept {
    return LayoutId(g_next_layout_id.fetch_add(1, std::memory_order_relaxed));
}

Result<OutputLayout> OutputLayout::build(LayoutId id,
                                         const std::vector<const TypeOps*>& channel_ops) {
    if (!id.valid()) {
        return Result<OutputLayout>::err(ErrorCode::InvalidDefinition, "OutputLayout requires a valid LayoutId.");
    }

    auto* raw = new (std::nothrow) detail::OutputLayoutData();
    if (raw == nullptr) {
        return Result<OutputLayout>::err(ErrorCode::AllocationFailed, "Failed to allocate OutputLayout.");
    }
    std::shared_ptr<detail::OutputLayoutData> data(raw);
    data->id = id;
    data->slots.reserve(channel_ops.size());

    std::size_t offset = 0;
    std::size_t max_align = 1;
    for (std::size_t i = 0; i < channel_ops.size(); ++i) {
        const TypeOps* ops = channel_ops[i];
        if (ops == nullptr || !ops->type_id.valid() || ops->destroy == nullptr ||
            !is_power_of_two(ops->alignment)) {
            return Result<OutputLayout>::err(ErrorCode::InvalidDefinition, "Invalid channel TypeOps in OutputLayout.");
        }
        const auto aligned = align_up(offset, ops->alignment);
        if (!aligned) {
            return Result<OutputLayout>::err(aligned.error());
        }
        if (aligned.value() > std::numeric_limits<std::size_t>::max() - ops->size) {
            return Result<OutputLayout>::err(ErrorCode::InvalidDefinition, "OutputLayout buffer size overflow.");
        }
        data->slots.push_back(ChannelSlotInfo{i, ops, aligned.value()});
        offset = aligned.value() + ops->size;
        max_align = std::max(max_align, ops->alignment);
    }

    if (offset > 0) {
        const auto total = align_up(offset, max_align);
        if (!total) {
            return Result<OutputLayout>::err(total.error());
        }
        data->buffer_size = total.value();
    } else {
        data->buffer_size = 0;
    }
    data->buffer_alignment = max_align;

    return Result<OutputLayout>::ok(OutputLayout(std::move(data)));
}

bool OutputLayout::valid() const noexcept {
    return data_ != nullptr && data_->id.valid();
}

LayoutId OutputLayout::id() const noexcept {
    return data_ ? data_->id : LayoutId{};
}

std::size_t OutputLayout::channel_count() const noexcept {
    return data_ ? data_->slots.size() : 0;
}

std::size_t OutputLayout::buffer_size() const noexcept {
    return data_ ? data_->buffer_size : 0;
}

std::size_t OutputLayout::buffer_alignment() const noexcept {
    return data_ ? data_->buffer_alignment : 0;
}

bool OutputLayout::compatible_with(const OutputLayout& other) const noexcept {
    return valid() && other.valid() && data_ == other.data_;
}

const ChannelSlotInfo* OutputLayout::slot_info(std::size_t index) const noexcept {
    if (!data_ || index >= data_->slots.size()) {
        return nullptr;
    }
    return &data_->slots[index];
}

EvaluationBuffer::EvaluationBuffer(EvaluationBuffer&& other) noexcept
    : layout_(std::move(other.layout_)),
      storage_(other.storage_),
      storage_alignment_(other.storage_alignment_),
      present_(std::move(other.present_)),
      valid_sample_(other.valid_sample_),
      last_error_(other.last_error_) {
    other.storage_ = nullptr;
    other.storage_alignment_ = 0;
    other.valid_sample_ = false;
    other.last_error_ = Error{};
}

EvaluationBuffer& EvaluationBuffer::operator=(EvaluationBuffer&& other) noexcept {
    if (this == &other) {
        return *this;
    }
    release_storage();
    layout_ = std::move(other.layout_);
    storage_ = other.storage_;
    storage_alignment_ = other.storage_alignment_;
    present_ = std::move(other.present_);
    valid_sample_ = other.valid_sample_;
    last_error_ = other.last_error_;

    other.storage_ = nullptr;
    other.storage_alignment_ = 0;
    other.valid_sample_ = false;
    other.last_error_ = Error{};
    return *this;
}

EvaluationBuffer::~EvaluationBuffer() noexcept {
    release_storage();
}

Result<EvaluationBuffer> EvaluationBuffer::create(OutputLayout layout) {
    if (!layout.valid()) {
        return Result<EvaluationBuffer>::err(ErrorCode::InvalidDefinition,
                                             "Cannot create EvaluationBuffer from invalid OutputLayout.");
    }

    EvaluationBuffer buffer;
    buffer.layout_ = std::move(layout);
    buffer.present_.assign(buffer.layout_.channel_count(), 0);

    const std::size_t size = buffer.layout_.buffer_size();
    const std::size_t alignment = buffer.layout_.buffer_alignment();
    if (size > 0) {
        void* mem = ::operator new(size, std::align_val_t{alignment}, std::nothrow);
        if (mem == nullptr) {
            return Result<EvaluationBuffer>::err(ErrorCode::AllocationFailed,
                                                 "Failed to allocate aligned EvaluationBuffer storage.");
        }
        buffer.storage_ = mem;
        buffer.storage_alignment_ = alignment;
    }

    return Result<EvaluationBuffer>::ok(std::move(buffer));
}

void EvaluationBuffer::clear() noexcept {
    if (storage_ != nullptr && layout_.valid()) {
        const std::size_t count = present_.size();
        for (std::size_t i = 0; i < count; ++i) {
            if (present_[i] != 0) {
                const ChannelSlotInfo* slot = layout_.slot_info(i);
                if (slot != nullptr && slot->ops != nullptr && slot->ops->destroy != nullptr) {
                    auto* ptr = static_cast<unsigned char*>(storage_) + slot->offset;
                    slot->ops->destroy(ptr);
                }
                present_[i] = 0;
            }
        }
    } else {
        std::fill(present_.begin(), present_.end(), static_cast<std::uint8_t>(0));
    }
    valid_sample_ = false;
    last_error_ = Error{};
}

Result<void> EvaluationBuffer::begin_evaluation(const OutputLayout& expected_layout) noexcept {
    clear();
    if (!layout_.compatible_with(expected_layout) ||
        present_.size() != expected_layout.channel_count() ||
        (expected_layout.buffer_size() > 0 && storage_ == nullptr)) {
        last_error_ = Error{ErrorCode::IncompatibleLayout,
                            "EvaluationBuffer layout is incompatible with definition."};
        return Result<void>::err(last_error_);
    }
    return Result<void>::ok();
}

void* EvaluationBuffer::raw_slot(std::size_t index) noexcept {
    const ChannelSlotInfo* slot = layout_.slot_info(index);
    if (slot == nullptr || storage_ == nullptr) {
        return nullptr;
    }
    return static_cast<unsigned char*>(storage_) + slot->offset;
}

void EvaluationBuffer::mark_present(std::size_t index) noexcept {
    if (index < present_.size()) {
        present_[index] = 1;
    }
}

void EvaluationBuffer::commit_evaluation() noexcept {
    last_error_ = Error{};
    valid_sample_ = true;
}

void EvaluationBuffer::abort_evaluation(Error error) noexcept {
    clear();
    last_error_ = error;
}

void EvaluationBuffer::release_storage() noexcept {
    clear();
    if (storage_ != nullptr) {
        ::operator delete(storage_, std::align_val_t{storage_alignment_});
        storage_ = nullptr;
        storage_alignment_ = 0;
    }
}

Duration HeterogeneousDefinition::duration() const noexcept {
    return data_ ? data_->duration : Duration::zero();
}

const OutputLayout& HeterogeneousDefinition::output_layout() const noexcept {
    static const OutputLayout kEmptyLayout{};
    return data_ ? data_->layout : kEmptyLayout;
}

Result<void> HeterogeneousDefinition::evaluate(Time local_time, EvaluationBuffer& buffer) const noexcept {
    if (!valid()) {
        buffer.clear();
        return Result<void>::err(ErrorCode::InvalidDefinition, "HeterogeneousDefinition is empty.");
    }

    const auto begin = buffer.begin_evaluation(data_->layout);
    if (!begin) {
        return begin;
    }

    const std::size_t count = data_->channels.size();
    if (count != data_->layout.channel_count()) {
        const Error err{ErrorCode::InvalidDefinition, "HeterogeneousDefinition channel/layout mismatch."};
        buffer.abort_evaluation(err);
        return Result<void>::err(err);
    }
    for (std::size_t i = 0; i < count; ++i) {
        void* slot = buffer.raw_slot(i);
        if (slot == nullptr && data_->channels[i]->type_ops().size > 0) {
            const Error err{ErrorCode::IncompatibleLayout, "EvaluationBuffer slot storage unavailable."};
            buffer.abort_evaluation(err);
            return Result<void>::err(err);
        }
        const auto status = data_->channels[i]->sample_into(local_time, slot);
        if (!status) {
            buffer.abort_evaluation(status.error());
            return Result<void>::err(status.error());
        }
        if (status.value()) {
            buffer.mark_present(i);
        }
    }

    buffer.commit_evaluation();
    return Result<void>::ok();
}

Result<bool> HeterogeneousDefinition::sample_channel_erased(std::size_t index,
                                                            Time local_time,
                                                            void* uninitialized_slot) const noexcept {
    if (!valid() || index >= data_->channels.size()) {
        return Result<bool>::err(ErrorCode::InvalidHandle, "Channel index out of range.");
    }
    return data_->channels[index]->sample_into(local_time, uninitialized_slot);
}

Result<HeterogeneousDefinition> ContractDefinitionBuilder::build() {
    Duration natural_duration = Duration::zero();
    std::vector<const TypeOps*> ops;
    ops.reserve(channels_.size());

    for (const auto& channel : channels_) {
        if (!channel) {
            return Result<HeterogeneousDefinition>::err(ErrorCode::InvalidDefinition,
                                                        "Null channel in ContractDefinitionBuilder.");
        }
        if (channel->duration() > natural_duration) {
            natural_duration = channel->duration();
        }
        ops.push_back(&channel->type_ops());
    }

    Duration final_duration = natural_duration;
    if (has_explicit_duration_) {
        if (explicit_duration_ < natural_duration) {
            return Result<HeterogeneousDefinition>::err(
                ErrorCode::InvalidDefinition,
                "Explicit authored duration cannot be shorter than channel duration.");
        }
        final_duration = explicit_duration_;
    }

    const auto layout_res = OutputLayout::build(layout_id_, ops);
    if (!layout_res) {
        return Result<HeterogeneousDefinition>::err(layout_res.error());
    }

    auto* raw_data = new (std::nothrow) HeterogeneousDefinition::Data();
    if (raw_data == nullptr) {
        return Result<HeterogeneousDefinition>::err(ErrorCode::AllocationFailed,
                                                    "Failed to allocate HeterogeneousDefinition.");
    }
    std::shared_ptr<HeterogeneousDefinition::Data> data(raw_data);
    data->duration = final_duration;
    data->layout = layout_res.value();
    data->channels = std::move(channels_);

    // Reset builder with a fresh LayoutId so subsequent builds cannot alias this layout.
    layout_id_ = LayoutId::next();
    has_explicit_duration_ = false;
    explicit_duration_ = Duration::zero();
    channels_.clear();

    return Result<HeterogeneousDefinition>::ok(HeterogeneousDefinition(std::move(data)));
}

} // namespace twink
