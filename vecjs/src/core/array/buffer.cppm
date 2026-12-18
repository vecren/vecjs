module;
#include <rstd/macro.hpp>

export module vecjs:core.array.buffer;
import rstd;
using namespace rstd::prelude;

export namespace vecjs {
enum class AtomicOperation { Load, Store, Exchange, CompareExchange, Add, Subtract, And, Or, Xor };

class ArrayBufferData {
    Vec<u8> bytes_;
    Option<usize> max_byte_length_;
    bool detached_{};
    bool immutable_{};

  public:
    explicit ArrayBufferData(Vec<u8> bytes) : bytes_(rstd::move(bytes)) {}
    ArrayBufferData(usize length, Option<usize> maximum) : max_byte_length_(maximum) {
        rstd_assert(maximum.is_none() || length <= *maximum);
        bytes_.resize(length, u8(0));
    }
    auto byte_length() const -> usize { return bytes_.len(); }
    auto max_byte_length() const -> usize {
        return detached_ ? usize() : max_byte_length_.is_some() ? *max_byte_length_ : bytes_.len();
    }
    auto resizable() const -> bool { return max_byte_length_.is_some(); }
    auto immutable() const -> bool { return immutable_; }
    void make_immutable() {
        rstd_assert(!detached_ && !resizable());
        immutable_ = true;
    }
    auto detached() const -> bool { return detached_; }
    auto resize(usize length) -> bool {
        if (immutable_ || detached_ || max_byte_length_.is_none() || length > *max_byte_length_)
            return false;
        bytes_.resize(length, u8(0));
        return true;
    }
    void detach() {
        rstd_assert(!immutable_);
        bytes_ = {};
        detached_ = true;
    }
    auto read(usize index) const -> Option<u8> {
        if (detached_ || index >= bytes_.len())
            return None<u8>();
        return Some(bytes_[index]);
    }
    auto write(usize index, u8 value) -> bool {
        if (immutable_ || detached_ || index >= bytes_.len())
            return false;
        bytes_[index] = value;
        return true;
    }
    auto read_bits(usize offset, unsigned width, bool little_endian) const
        -> Option<rstd::uint64_t> {
        if (detached_ || width == 0 || width > 8 || offset > bytes_.len() ||
            usize(width) > bytes_.len() - offset)
            return None<rstd::uint64_t>();
        rstd::uint64_t result = 0;
        for (unsigned i = 0; i < width; ++i) {
            auto source = little_endian ? offset + usize(width - i - 1) : offset + usize(i);
            result = (result << 8) | bytes_[source].to_primitive();
        }
        return Some(result);
    }
    auto write_bits(usize offset, unsigned width, bool little_endian, rstd::uint64_t bits) -> bool {
        if (immutable_ || detached_ || width == 0 || width > 8 || offset > bytes_.len() ||
            usize(width) > bytes_.len() - offset)
            return false;
        for (unsigned i = 0; i < width; ++i) {
            auto target = little_endian ? offset + usize(i) : offset + usize(width - i - 1);
            bytes_[target] = u8(bits >> (i * 8));
        }
        return true;
    }
    auto atomic_access(usize offset, unsigned width, bool little_endian, AtomicOperation operation,
                       rstd::uint64_t operand = 0, rstd::uint64_t expected = 0)
        -> Option<rstd::uint64_t> {
        if (width != 1 && width != 2 && width != 4 && width != 8)
            return None<rstd::uint64_t>();
        auto old = read_bits(offset, width, little_endian);
        if (old.is_none() || operation == AtomicOperation::Load)
            return old;
        if (immutable_)
            return None<rstd::uint64_t>();
        auto mask = width == 8 ? ~rstd::uint64_t(0) : (rstd::uint64_t(1) << (width * 8)) - 1;
        rstd::uint64_t result = operand;
        switch (operation) {
        case AtomicOperation::Load:
            rstd::unreachable();
        case AtomicOperation::CompareExchange:
            if (*old != (expected & mask))
                return old;
            break;
        case AtomicOperation::Store:
        case AtomicOperation::Exchange:
            break;
        case AtomicOperation::Add:
            result = *old + operand;
            break;
        case AtomicOperation::Subtract:
            result = *old - operand;
            break;
        case AtomicOperation::And:
            result = *old & operand;
            break;
        case AtomicOperation::Or:
            result = *old | operand;
            break;
        case AtomicOperation::Xor:
            result = *old ^ operand;
            break;
        }
        (void)write_bits(offset, width, little_endian, result & mask);
        return old;
    }
    auto copy_to(ArrayBufferData &target, usize source_offset, usize target_offset,
                 usize length) const -> bool {
        if (target.immutable_ || detached_ || target.detached_ || source_offset > bytes_.len() ||
            length > bytes_.len() - source_offset || target_offset > target.bytes_.len() ||
            length > target.bytes_.len() - target_offset)
            return false;
        if (this == &target && target_offset > source_offset &&
            target_offset - source_offset < length) {
            for (usize i = length; i > usize(); --i)
                target.bytes_[target_offset + i - usize(1)] = bytes_[source_offset + i - usize(1)];
        } else {
            for (usize i{}; i < length; ++i)
                target.bytes_[target_offset + i] = bytes_[source_offset + i];
        }
        return true;
    }
};
} // namespace vecjs
