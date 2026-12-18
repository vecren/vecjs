module;
#include <rstd/macro.hpp>

export module vecjs:core.value.bigint;
import :core.value.string;
import :parse.source;
import rstd;

using rstd::ascii::digit_value;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
class JsBigInt {
    Rc<Vec<rstd::uint32_t>> limbs_;
    bool negative_{};

    struct MagnitudeDivision {
        Vec<rstd::uint32_t> quotient;
        Vec<rstd::uint32_t> remainder;
    };

    explicit JsBigInt(Vec<rstd::uint32_t> limbs, bool negative) {
        while (limbs.len() > usize() && limbs[limbs.len() - usize(1)] == 0)
            limbs.pop_back();
        negative_ = negative && limbs.len() > usize();
        if (limbs.len() > usize())
            limbs_ = make_rc<Vec<rstd::uint32_t>>(rstd::move(limbs));
    }

    auto limbs() const -> slice<rstd::uint32_t> {
        return limbs_ ? limbs_->as_slice() : slice<rstd::uint32_t>{};
    }
    static auto compare_magnitude(slice<rstd::uint32_t> a, slice<rstd::uint32_t> b) -> int {
        if (a.len() != b.len())
            return a.len() < b.len() ? -1 : 1;
        for (auto index = a.len(); index > usize();) {
            --index;
            if (a[index] != b[index])
                return a[index] < b[index] ? -1 : 1;
        }
        return 0;
    }
    static auto add_magnitude(slice<rstd::uint32_t> a, slice<rstd::uint32_t> b)
        -> Vec<rstd::uint32_t> {
        Vec<rstd::uint32_t> result;
        auto length = a.len() > b.len() ? a.len() : b.len();
        rstd::uint64_t carry = 0;
        for (usize index{}; index < length; ++index) {
            auto sum = carry + (index < a.len() ? a[index] : 0) + (index < b.len() ? b[index] : 0);
            result.push(rstd::uint32_t(sum));
            carry = sum >> 32;
        }
        if (carry)
            result.push(rstd::uint32_t(carry));
        return result;
    }
    static auto subtract_magnitude(slice<rstd::uint32_t> a, slice<rstd::uint32_t> b)
        -> Vec<rstd::uint32_t> {
        Vec<rstd::uint32_t> result;
        rstd::uint64_t borrow = 0;
        for (usize index{}; index < a.len(); ++index) {
            auto subtrahend = (index < b.len() ? rstd::uint64_t(b[index]) : 0) + borrow;
            auto minuend = rstd::uint64_t(a[index]);
            result.push(rstd::uint32_t(minuend - subtrahend));
            borrow = minuend < subtrahend;
        }
        return result;
    }
    static auto divide_magnitude(slice<rstd::uint32_t> dividend, slice<rstd::uint32_t> divisor)
        -> MagnitudeDivision {
        MagnitudeDivision result;
        for (usize index{}; index < dividend.len(); ++index)
            result.quotient.push(rstd::uint32_t(0));
        if (dividend.len() == usize())
            return result;
        auto leading = dividend[dividend.len() - usize(1)];
        auto bits = dividend.len() * usize(32) - usize(u32(leading).leading_zeros().to_primitive());
        for (auto bit = bits; bit > usize();) {
            --bit;
            rstd::uint64_t carry = (dividend[bit / usize(32)] >> (bit.to_primitive() % 32)) & 1u;
            for (usize index{}; index < result.remainder.len(); ++index) {
                auto part = (rstd::uint64_t(result.remainder[index]) << 1) | carry;
                result.remainder[index] = rstd::uint32_t(part);
                carry = part >> 32;
            }
            if (carry)
                result.remainder.push(rstd::uint32_t(carry));
            if (compare_magnitude(result.remainder.as_slice(), divisor) >= 0) {
                result.remainder = subtract_magnitude(result.remainder.as_slice(), divisor);
                while (result.remainder.len() > usize() &&
                       result.remainder[result.remainder.len() - usize(1)] == 0)
                    result.remainder.pop_back();
                result.quotient[bit / usize(32)] |= rstd::uint32_t(1u << (bit.to_primitive() % 32));
            }
        }
        return result;
    }
    enum class BitOp { And, Or, Xor };
    auto bit_length() const -> usize {
        if (is_zero())
            return usize();
        return (limbs().len() - usize(1)) * usize(32) +
               usize(32 - u32(limbs()[limbs().len() - usize(1)]).leading_zeros().to_primitive());
    }
    auto bit_at(usize index) const -> bool {
        auto word = index / usize(32);
        return word < limbs().len() && ((limbs()[word] >> (index.to_primitive() % 32)) & 1) != 0;
    }
    auto twos_complement(usize width) const -> Vec<rstd::uint32_t> {
        Vec<rstd::uint32_t> result;
        rstd::uint64_t carry = negative_ ? 1 : 0;
        for (usize index{}; index < width; ++index) {
            auto word = index < limbs().len() ? limbs()[index] : rstd::uint32_t(0);
            auto part = negative_ ? rstd::uint64_t(~word) + carry : word;
            result.push(rstd::uint32_t(part));
            if (negative_)
                carry = part >> 32;
        }
        return result;
    }
    auto bitwise(const JsBigInt &other, BitOp op) const -> JsBigInt {
        auto width =
            (limbs().len() > other.limbs().len() ? limbs().len() : other.limbs().len()) + usize(1);
        auto left = twos_complement(width);
        auto right = other.twos_complement(width);
        Vec<rstd::uint32_t> result;
        for (usize index{}; index < width; ++index)
            result.push(op == BitOp::And  ? left[index] & right[index]
                        : op == BitOp::Or ? left[index] | right[index]
                                          : left[index] ^ right[index]);
        bool negative = (result[width - usize(1)] & 0x80000000u) != 0;
        if (negative) {
            rstd::uint64_t carry = 1;
            for (usize index{}; index < width; ++index) {
                auto part = rstd::uint64_t(~result[index]) + carry;
                result[index] = rstd::uint32_t(part);
                carry = part >> 32;
            }
        }
        return JsBigInt(rstd::move(result), negative);
    }
    auto shift_right_magnitude(const JsBigInt &count) const -> JsBigInt {
        if (count.limbs().len() > usize(1) ||
            (count.limbs().len() == usize(1) && usize(count.limbs()[usize()]) >= bit_length()))
            return negative_ ? from_i64(-1) : JsBigInt{};
        if (count.is_zero() || is_zero())
            return *this;
        auto amount = usize(count.limbs()[usize()]);
        auto words = amount / usize(32);
        auto bits = unsigned(amount.to_primitive() % 32);
        Vec<rstd::uint32_t> result;
        for (auto index = words; index < limbs().len(); ++index) {
            auto part = limbs()[index] >> bits;
            if (bits && index + usize(1) < limbs().len())
                part |= limbs()[index + usize(1)] << (32 - bits);
            result.push(rstd::uint32_t(part));
        }
        bool discarded = false;
        for (usize index{}; index < words; ++index)
            discarded |= limbs()[index] != 0;
        if (bits)
            discarded |= (limbs()[words] & ((rstd::uint32_t(1) << bits) - 1)) != 0;
        auto shifted = JsBigInt(rstd::move(result), negative_);
        return negative_ && discarded ? shifted.subtract(from_u64(1)) : shifted;
    }

  public:
    struct Transfer {
        Vec<rstd::uint32_t> magnitude;
        bool negative{};
    };
    auto transfer() const -> Transfer {
        Vec<rstd::uint32_t> magnitude;
        for (auto limb : limbs())
            magnitude.push(rstd::move(limb));
        return {rstd::move(magnitude), negative_};
    }
    static auto from_transfer(Transfer data) -> JsBigInt {
        return JsBigInt(rstd::move(data.magnitude), data.negative);
    }
    JsBigInt() = default;
    auto is_zero() const -> bool { return !limbs_; }
    auto negative() const -> bool { return negative_; }
    auto identity_hash() const -> rstd::uint64_t {
        rstd::uint64_t hash = negative_ ? 0xcbf29ce484222325ull : 0x84222325cbf29ce4ull;
        for (auto limb : limbs()) {
            hash ^= limb;
            hash *= 0x100000001b3ull;
        }
        return hash;
    }
    static auto from_u64(rstd::uint64_t value) -> JsBigInt {
        Vec<rstd::uint32_t> limbs;
        if (value)
            limbs.push(rstd::uint32_t(value));
        if (value >> 32)
            limbs.push(rstd::uint32_t(value >> 32));
        return JsBigInt(rstd::move(limbs), false);
    }
    static auto from_i64(rstd::int64_t value) -> JsBigInt {
        if (value >= 0)
            return from_u64(rstd::uint64_t(value));
        auto magnitude = rstd::uint64_t(-(value + 1)) + 1;
        auto result = from_u64(magnitude);
        result.negative_ = true;
        return result;
    }
    auto to_uint64_bits() const -> rstd::uint64_t {
        auto words = twos_complement(usize(2));
        return rstd::uint64_t(words[usize()]) | (rstd::uint64_t(words[usize(1)]) << 32);
    }
    static auto from_integral_double(double value) -> Option<JsBigInt> {
        auto number = f64(value);
        if (!number.is_finite() || number.trunc() != number)
            return None<JsBigInt>();
        if (value == 0)
            return Some(JsBigInt{});
        auto bits = number.to_bits().to_primitive();
        bool negative = number.is_sign_negative();
        auto exponent = unsigned((bits >> 52) & 0x7ff) - 1023;
        auto mantissa = (bits & 0xfffffffffffffull) | 0x10000000000000ull;
        if (exponent < 52)
            mantissa >>= 52 - exponent;
        auto result = from_u64(mantissa);
        if (exponent > 52) {
            auto shift = exponent - 52;
            Vec<rstd::uint32_t> expanded;
            for (unsigned index = 0; index < shift / 32; ++index)
                expanded.push(rstd::uint32_t(0));
            rstd::uint64_t carry = 0;
            for (auto limb : result.limbs()) {
                auto part = (rstd::uint64_t(limb) << (shift % 32)) | carry;
                expanded.push(rstd::uint32_t(part));
                carry = part >> 32;
            }
            if (carry)
                expanded.push(rstd::uint32_t(carry));
            result = JsBigInt(rstd::move(expanded), false);
        }
        result.negative_ = negative;
        return Some(rstd::move(result));
    }
    static auto parse_digits(const JsString &digits, unsigned radix, bool negative = false)
        -> Option<JsBigInt> {
        if (radix < 2 || radix > 36 || digits.empty())
            return None<JsBigInt>();
        Vec<rstd::uint32_t> limbs;
        for (auto unit : digits.units()) {
            auto digit = rstd::try_from<u8>(unit).ok().and_then(
                [radix](u8 byte) { return digit_value(byte, u8(radix)); });
            if (digit.is_none())
                return None<JsBigInt>();
            rstd::uint64_t carry = digit->to_primitive();
            for (usize index{}; index < limbs.len(); ++index) {
                auto part = rstd::uint64_t(limbs[index]) * radix + carry;
                limbs[index] = rstd::uint32_t(part);
                carry = part >> 32;
            }
            if (carry)
                limbs.push(rstd::uint32_t(carry));
        }
        return Some(JsBigInt(rstd::move(limbs), negative));
    }
    static auto parse_string(const JsString &input) -> Option<JsBigInt> {
        usize first;
        auto last = input.length();
        auto space = [](unsigned cp) { return whitespace(cp) || line_terminator(cp); };
        while (first < last && space(input.at(first).to_primitive()))
            ++first;
        while (last > first && space(input.at(last - usize(1)).to_primitive()))
            --last;
        if (first == last)
            return Some(JsBigInt{});
        bool negative = false;
        bool signed_input = false;
        if (input.at(first).to_primitive() == '+' || input.at(first).to_primitive() == '-') {
            signed_input = true;
            negative = input.at(first).to_primitive() == '-';
            ++first;
        }
        if (first == last)
            return None<JsBigInt>();
        unsigned radix = 10;
        if (!signed_input && last - first >= usize(2) && input.at(first).to_primitive() == '0') {
            auto marker = input.at(first + usize(1)).to_primitive();
            if (marker == 'x' || marker == 'X')
                radix = 16;
            else if (marker == 'o' || marker == 'O')
                radix = 8;
            else if (marker == 'b' || marker == 'B')
                radix = 2;
            if (radix != 10)
                first += usize(2);
        }
        return parse_digits(input.substring(first, last), radix, negative);
    }
    auto compare(const JsBigInt &other) const -> int {
        if (negative_ != other.negative_)
            return negative_ ? -1 : 1;
        auto result = compare_magnitude(limbs(), other.limbs());
        return negative_ ? -result : result;
    }
    auto negate() const -> JsBigInt {
        auto result = *this;
        if (!result.is_zero())
            result.negative_ = !negative_;
        return result;
    }
    auto add(const JsBigInt &other) const -> JsBigInt {
        if (negative_ == other.negative_)
            return JsBigInt(add_magnitude(limbs(), other.limbs()), negative_);
        auto order = compare_magnitude(limbs(), other.limbs());
        if (!order)
            return JsBigInt{};
        return order > 0 ? JsBigInt(subtract_magnitude(limbs(), other.limbs()), negative_)
                         : JsBigInt(subtract_magnitude(other.limbs(), limbs()), other.negative_);
    }
    auto subtract(const JsBigInt &other) const -> JsBigInt { return add(other.negate()); }
    auto bit_not() const -> JsBigInt { return negate().subtract(from_u64(1)); }
    auto bit_and(const JsBigInt &other) const -> JsBigInt { return bitwise(other, BitOp::And); }
    auto bit_or(const JsBigInt &other) const -> JsBigInt { return bitwise(other, BitOp::Or); }
    auto bit_xor(const JsBigInt &other) const -> JsBigInt { return bitwise(other, BitOp::Xor); }
    auto as_uint_n(usize bits) const -> Option<JsBigInt> {
        if (bits == usize())
            return Some(JsBigInt{});
        if (!negative_ && bit_length() <= bits)
            return Some(JsBigInt(*this));
        constexpr auto max_bits = usize(1 << 20);
        if (bits > max_bits)
            return None<JsBigInt>();
        auto width = (bits + usize(31)) / usize(32);
        auto result = twos_complement(width);
        auto remainder = unsigned(bits.to_primitive() % 32);
        if (remainder)
            result[width - usize(1)] &= (rstd::uint32_t(1) << remainder) - 1;
        return Some(JsBigInt(rstd::move(result), false));
    }
    auto as_int_n(usize bits) const -> Option<JsBigInt> {
        if (bits == usize())
            return Some(JsBigInt{});
        auto length = bit_length();
        if (length < bits)
            return Some(JsBigInt(*this));
        if (negative_ && length == bits) {
            bool power_of_two = true;
            for (usize index{}; index < length - usize(1); ++index)
                power_of_two &= !bit_at(index);
            if (power_of_two)
                return Some(JsBigInt(*this));
        }
        auto truncated = as_uint_n(bits);
        if (truncated.is_none())
            return None<JsBigInt>();
        if (!truncated->bit_at(bits - usize(1)))
            return truncated;
        Vec<rstd::uint32_t> modulus;
        for (usize index{}; index <= bits / usize(32); ++index)
            modulus.push(rstd::uint32_t(0));
        modulus[bits / usize(32)] = rstd::uint32_t(1) << (bits.to_primitive() % 32);
        return Some(truncated->subtract(JsBigInt(rstd::move(modulus), false)));
    }
    auto to_double() const -> double { return to_double_scaled(0); }
    auto to_double_scaled(unsigned fractional_bits) const -> double {
        // The least significant bit must be representable as a binary64 subnormal.
        rstd_assert(fractional_bits <= 1074);
        if (is_zero())
            return 0;
        auto length = bit_length();
        if (length > usize(1024 + fractional_bits))
            return (negative_ ? f64::NEG_INFINITY : f64::INFINITY_).to_primitive();
        rstd::uint64_t significand = 0;
        auto retained = length < usize(53) ? length : usize(53);
        for (auto index = length; index > length - retained;) {
            --index;
            significand = (significand << 1) | bit_at(index);
        }
        auto sign = rstd::uint64_t(negative_) << 63;
        auto exponent = int(length.to_primitive()) - 1 - int(fractional_bits);
        if (exponent < -1022)
            return f64::from_bits(u64(sign | (significand << (1074 - fractional_bits))))
                .to_primitive();
        if (length <= usize(53)) {
            significand <<= 53 - length.to_primitive();
        } else {
            auto discarded = length - usize(53);
            bool sticky = false;
            for (usize index{}; index < discarded - usize(1); ++index)
                sticky |= bit_at(index);
            if (bit_at(discarded - usize(1)) && (sticky || (significand & 1)))
                ++significand;
            if (significand == (rstd::uint64_t(1) << 53)) {
                significand >>= 1;
                ++exponent;
            }
        }
        if (exponent >= 1024)
            return (negative_ ? f64::NEG_INFINITY : f64::INFINITY_).to_primitive();
        auto bits = sign | (rstd::uint64_t(exponent + 1023) << 52) |
                    (significand & 0xfffffffffffffull);
        return f64::from_bits(u64(bits)).to_primitive();
    }
    auto shift_left(const JsBigInt &count) const -> Option<JsBigInt> {
        if (count.negative())
            return Some(shift_right_magnitude(count));
        if (count.is_zero())
            return Some(JsBigInt(*this));
        if (is_zero())
            return Some(JsBigInt{});
        constexpr auto max_bits = usize(1 << 20);
        if (bit_length() > max_bits || count.limbs().len() > usize(1) ||
            (count.limbs().len() == usize(1) &&
             usize(count.limbs()[usize()]) > max_bits - bit_length()))
            return None<JsBigInt>();
        auto amount = usize(count.limbs()[usize()]);
        auto words = amount / usize(32);
        auto bits = unsigned(amount.to_primitive() % 32);
        Vec<rstd::uint32_t> result;
        for (usize index{}; index < words; ++index)
            result.push(rstd::uint32_t(0));
        rstd::uint64_t carry = 0;
        for (auto limb : limbs()) {
            auto part = (rstd::uint64_t(limb) << bits) | carry;
            result.push(rstd::uint32_t(part));
            carry = part >> 32;
        }
        if (carry)
            result.push(rstd::uint32_t(carry));
        return Some(JsBigInt(rstd::move(result), negative_));
    }
    auto shift_right(const JsBigInt &count) const -> Option<JsBigInt> {
        if (count.negative())
            return shift_left(count.negate());
        return Some(shift_right_magnitude(count));
    }
    auto power(const JsBigInt &exponent) const -> Option<JsBigInt> {
        if (exponent.negative())
            return None<JsBigInt>();
        if (exponent.is_zero())
            return Some(from_u64(1));
        if (is_zero())
            return Some(JsBigInt{});
        if (bit_length() == usize(1))
            return Some(negative_ && (exponent.limbs()[usize()] & 1) ? from_i64(-1) : from_u64(1));
        constexpr auto max_bits = usize(1 << 20);
        if (exponent.limbs().len() > usize(1) ||
            usize(exponent.limbs()[usize()]) > max_bits / bit_length())
            return None<JsBigInt>();
        auto count = exponent.limbs()[usize()];
        auto base = *this;
        auto result = from_u64(1);
        while (count) {
            if (count & 1)
                result = result.multiply(base);
            count >>= 1;
            if (count)
                base = base.multiply(base);
        }
        return Some(rstd::move(result));
    }
    auto multiply(const JsBigInt &other) const -> JsBigInt {
        if (is_zero() || other.is_zero())
            return JsBigInt{};
        Vec<rstd::uint32_t> result;
        for (usize index{}; index < limbs().len() + other.limbs().len(); ++index)
            result.push(rstd::uint32_t(0));
        for (usize i{}; i < limbs().len(); ++i) {
            rstd::uint64_t carry = 0;
            for (usize j{}; j < other.limbs().len(); ++j) {
                auto index = i + j;
                auto part = rstd::uint64_t(limbs()[i]) * other.limbs()[j] + result[index] + carry;
                result[index] = rstd::uint32_t(part);
                carry = part >> 32;
            }
            result[i + other.limbs().len()] = rstd::uint32_t(carry);
        }
        return JsBigInt(rstd::move(result), negative_ != other.negative_);
    }
    auto divide(const JsBigInt &other) const -> Option<JsBigInt> {
        if (other.is_zero())
            return None<JsBigInt>();
        auto result = divide_magnitude(limbs(), other.limbs());
        return Some(JsBigInt(rstd::move(result.quotient), negative_ != other.negative_));
    }
    auto remainder(const JsBigInt &other) const -> Option<JsBigInt> {
        if (other.is_zero())
            return None<JsBigInt>();
        auto result = divide_magnitude(limbs(), other.limbs());
        return Some(JsBigInt(rstd::move(result.remainder), negative_));
    }
    auto to_string(unsigned radix = 10) const -> JsString {
        rstd_assert(radix >= 2 && radix <= 36);
        if (is_zero())
            return JsString::from_utf8("0"_str);
        Vec<rstd::uint32_t> quotient;
        for (auto limb : limbs())
            quotient.push(rstd::uint32_t(limb));
        Vec<u16> reversed;
        while (quotient.len() > usize()) {
            rstd::uint64_t remainder = 0;
            for (auto index = quotient.len(); index > usize();) {
                --index;
                auto dividend = (remainder << 32) | quotient[index];
                quotient[index] = rstd::uint32_t(dividend / radix);
                remainder = dividend % radix;
            }
            reversed.push(u16(remainder < 10 ? '0' + remainder : 'a' + remainder - 10));
            while (quotient.len() > usize() && quotient[quotient.len() - usize(1)] == 0)
                quotient.pop_back();
        }
        if (negative_)
            reversed.push(u16('-'));
        Vec<u16> output;
        for (auto index = reversed.len(); index > usize();) {
            --index;
            output.push(u16(reversed[index]));
        }
        return JsString::from_units(rstd::move(output));
    }
    friend auto operator==(const JsBigInt &a, const JsBigInt &b) -> bool {
        return a.compare(b) == 0;
    }
};
} // namespace vecjs
