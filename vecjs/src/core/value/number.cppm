module;
#include <rstd/macro.hpp>

export module vecjs:core.value.number;
import rstd;
import :core.value.string;
import :core.value.bigint;

using rstd::num::FloatErrorKind;
using rstd::num::ParseFloatError;
using rstd::num::flt2dec::TieBreaking;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::number {
static auto decimal_integer(rstd::int64_t value) -> JsString {
    if (value >= 0 && value < 10)
        return JsString::from_code_unit(u16('0' + value));
    // A safe integer needs at most 16 digits and a sign.
    u16 digits[17];
    unsigned first = 17;
    auto magnitude = static_cast<rstd::uint64_t>(value < 0 ? -value : value);
    do {
        digits[--first] = u16('0' + magnitude % 10);
        magnitude /= 10;
    } while (magnitude);
    if (value < 0)
        digits[--first] = u16('-');
    auto text = slice<u16>::from_raw_parts(digits + first, usize(17 - first));
    return JsString::from_slice(text);
}

static auto scaled_binary64(double value, unsigned fractional_bits = 1075) -> JsBigInt {
    rstd_assert(fractional_bits >= 1074);
    auto bits = f64(value).to_bits().to_primitive();
    auto encoded_exponent = unsigned((bits >> 52) & 0x7ff);
    auto significand = bits & 0x000fffffffffffffull;
    int exponent = -1074;
    if (encoded_exponent) {
        significand |= 0x0010000000000000ull;
        exponent = int(encoded_exponent) - 1075;
    }
    return JsBigInt::from_u64(significand)
        .shift_left(JsBigInt::from_u64(unsigned(exponent + int(fractional_bits))))
        .unwrap();
}

static auto decimal_power(unsigned exponent) -> JsBigInt {
    return JsBigInt::from_u64(10).power(JsBigInt::from_u64(exponent)).unwrap();
}

static auto rounded_decimal(double value, int position) -> JsBigInt {
    auto exact = scaled_binary64(value);
    auto scale = JsBigInt::from_u64(1).shift_left(JsBigInt::from_u64(1075)).unwrap();
    auto factor = decimal_power(unsigned(position < 0 ? -position : position));
    auto numerator = position < 0 ? exact.multiply(factor) : exact;
    auto denominator = position >= 0 ? scale.multiply(factor) : scale;
    auto quotient = numerator.divide(denominator).unwrap();
    auto remainder = numerator.remainder(denominator).unwrap();
    if (remainder.multiply(JsBigInt::from_u64(2)).compare(denominator) >= 0)
        quotient = quotient.add(JsBigInt::from_u64(1));
    return quotient;
}

static auto decimal_exponent(double value) -> int {
    auto exact = scaled_binary64(value);
    auto scale = JsBigInt::from_u64(1).shift_left(JsBigInt::from_u64(1075)).unwrap();
    auto power_greater = [&](int exponent) {
        auto factor = decimal_power(unsigned(exponent < 0 ? -exponent : exponent));
        return exponent >= 0 ? factor.multiply(scale).compare(exact) > 0
                             : scale.compare(exact.multiply(factor)) > 0;
    };
    int exponent = int(f64(value).log10().floor().to_primitive());
    while (power_greater(exponent))
        --exponent;
    while (!power_greater(exponent + 1))
        ++exponent;
    return exponent;
}

static void append_digits(Vec<u16> &output, const JsString &digits) {
    for (auto digit : digits.units())
        output.push(u16(digit));
}

static auto fixed_text(bool negative, const JsString &digits, int point) -> JsString {
    Vec<u16> output;
    if (negative)
        output.push(u16('-'));
    if (point <= 0)
        output.push(u16('0'));
    for (int index = 0; index < point; ++index)
        output.push(index < int(digits.length().to_primitive()) ? digits.at(usize(index))
                                                                : u16('0'));
    if (point < int(digits.length().to_primitive())) {
        output.push(u16('.'));
        for (int index = 0; index < -point; ++index)
            output.push(u16('0'));
        for (int index = point > 0 ? point : 0; index < int(digits.length().to_primitive());
             ++index)
            output.push(digits.at(usize(index)));
    }
    return JsString::from_units(rstd::move(output));
}

static auto scientific_text(bool negative, const JsString &digits, int exponent) -> JsString {
    Vec<u16> output;
    if (negative)
        output.push(u16('-'));
    output.push(digits.at(usize()));
    if (digits.length() > usize(1)) {
        output.push(u16('.'));
        for (usize index(1); index < digits.length(); ++index)
            output.push(digits.at(index));
    }
    output.push(u16('e'));
    output.push(u16(exponent < 0 ? '-' : '+'));
    append_digits(output,
                  JsBigInt::from_u64(unsigned(exponent < 0 ? -exponent : exponent)).to_string());
    return JsString::from_units(rstd::move(output));
}

struct SignificantDigits {
    JsString digits;
    int exponent;
};

static auto significant_digits(double value, unsigned precision) -> SignificantDigits {
    int exponent = decimal_exponent(value);
    auto rounded = rounded_decimal(value, exponent - int(precision) + 1);
    auto digits = rounded.to_string();
    if (digits.length() > usize(precision)) {
        rounded = rounded.divide(JsBigInt::from_u64(10)).unwrap();
        digits = rounded.to_string();
        ++exponent;
    }
    return {rstd::move(digits), exponent};
}
} // namespace vecjs::number

export namespace vecjs::number {

constexpr auto nan() -> double { return f64::NAN_.to_primitive(); }
constexpr auto infinity() -> double { return f64::INFINITY_.to_primitive(); }

class PreciseSum {
    // Finite inputs are integers in units of 2^-1074. Round only after cancellation.
    static constexpr unsigned fractional_bits = 1074;
    JsBigInt sum_;
    bool negative_zero_ = true;
    bool positive_infinity_{};
    bool negative_infinity_{};
    bool nan_{};

  public:
    auto add(double value) -> void {
        const auto number = f64(value);
        if (number.is_nan()) {
            nan_ = true;
        } else if (number.is_infinite()) {
            negative_infinity_ |= number.is_sign_negative();
            positive_infinity_ |= !number.is_sign_negative();
        } else if (!nan_ && !positive_infinity_ && !negative_infinity_) {
            negative_zero_ &= value == 0 && number.is_sign_negative();
            if (value != 0) {
                auto magnitude = scaled_binary64(value, fractional_bits);
                sum_ = value < 0 ? sum_.subtract(magnitude) : sum_.add(magnitude);
            }
        }
    }
    auto result() const -> double {
        if (nan_ || (positive_infinity_ && negative_infinity_))
            return nan();
        if (positive_infinity_ || negative_infinity_)
            return negative_infinity_ ? -infinity() : infinity();
        return negative_zero_ ? -0.0 : sum_.to_double_scaled(fractional_bits);
    }
};

auto ldexp(f64 value, i32 exponent) -> f64 {
    return f64(__builtin_ldexp(value.to_primitive(), exponent.to_primitive()));
}

auto same_value(double a, double b) -> bool {
    auto x = f64(a), y = f64(b);
    if (x.is_nan())
        return y.is_nan();
    if (a != b)
        return false;
    return a != 0 || x.is_sign_negative() == y.is_sign_negative();
}

auto same_value_zero(double a, double b) -> bool {
    return a == b || (f64(a).is_nan() && f64(b).is_nan());
}

inline auto to_uint32(double value) -> rstd::uint32_t {
    auto bits = f64(value).to_bits().to_primitive();
    auto exponent = int((bits >> 52) & 0x7ff) - 1023;
    if (exponent < 63) [[likely]]
        return static_cast<rstd::uint32_t>(static_cast<rstd::int64_t>(value));
    // Only the low fraction bits contribute. At exponent 84 the spacing is already 2^32.
    if (exponent >= 84)
        return 0;
    auto low = static_cast<rstd::uint32_t>(bits) << (exponent - 52);
    return bits >> 63 ? 0u - low : low;
}

constexpr auto int32_from_bits(rstd::uint32_t integer) -> rstd::int32_t {
    if (integer < 0x80000000u)
        return static_cast<rstd::int32_t>(integer);
    return static_cast<rstd::int32_t>(static_cast<rstd::int64_t>(integer) - 4294967296LL);
}

auto to_int32(double value) -> rstd::int32_t { return int32_from_bits(to_uint32(value)); }

auto to_integer(double value) -> double {
    auto number = f64(value);
    if (number.is_nan() || (value > -1 && value < 1))
        return 0;
    return number.trunc().to_primitive();
}
auto to_length(double value) -> double {
    auto integer = to_integer(value);
    return integer < 0 ? 0 : integer > 9007199254740991.0 ? 9007199254740991.0 : integer;
}
auto round(double value) -> double {
    auto number = f64(value);
    if (!number.is_finite() || value == 0)
        return value;
    if (value >= -0.5 && value < 0)
        return -0.0;
    auto lower = number.floor().to_primitive();
    return value - lower < 0.5 ? lower : lower + 1;
}
auto round_binary(double value, unsigned precision, int minimum_exponent, int maximum_exponent)
    -> double {
    rstd_assert(precision > 1 && precision < 53 && minimum_exponent >= -1022 &&
                maximum_exponent <= 1023 && minimum_exponent <= maximum_exponent);
    auto number = f64(value);
    auto bits = number.to_bits().to_primitive();
    auto encoded_exponent = static_cast<unsigned>((bits >> 52) & 0x7ff);
    if (encoded_exponent == 0x7ff || value == 0)
        return value;
    auto significand = bits & 0x000fffffffffffffull;
    int exponent = -1022;
    if (encoded_exponent != 0) {
        significand |= 0x0010000000000000ull;
        exponent = static_cast<int>(encoded_exponent) - 1023;
    }
    if (exponent > maximum_exponent)
        return f64::INFINITY_.copysign(number).to_primitive();
    auto scale = (exponent < minimum_exponent ? minimum_exponent : exponent) -
                 static_cast<int>(precision - 1);
    auto shift = static_cast<unsigned>(scale - exponent + 52);
    rstd::uint64_t rounded = 0;
    if (shift < 64) {
        rounded = significand >> shift;
        auto rest = significand & ((rstd::uint64_t(1) << shift) - 1);
        auto half = rstd::uint64_t(1) << (shift - 1);
        if (rest > half || (rest == half && (rounded & 1)))
            ++rounded;
    }
    if (exponent == maximum_exponent && rounded == (rstd::uint64_t(1) << precision))
        return f64::INFINITY_.copysign(number).to_primitive();
    return ldexp(f64(static_cast<double>(rounded)), i32(scale)).copysign(number).to_primitive();
}
auto fround(double value) -> double { return round_binary(value, 24, -126, 127); }
auto f16round(double value) -> double { return round_binary(value, 11, -14, 15); }

auto remainder(double a, double b) -> double { return (f64(a) % f64(b)).to_primitive(); }

auto exponentiate(double base, double exponent) -> double {
    auto value = f64(base), power = f64(exponent);
    if (power.is_nan())
        return nan();
    if (exponent == 0)
        return 1;
    if (value.is_nan())
        return nan();
    if ((base == 1 || base == -1) && power.is_infinite())
        return nan();
    if (exponent == 1)
        return base;
    // A normal power of two with an integral exponent needs no significand rounding.
    const auto bits = value.to_bits().to_primitive();
    if ((bits & 0x800fffffffffffffull) == 0 && bits && bits < 0x7ff0000000000000ull &&
        exponent >= -1023 && exponent <= 1023) {
        const int n = static_cast<int>(exponent);
        const int encoded = (static_cast<int>(bits >> 52) - 1023) * n + 1023;
        if (n == exponent && encoded > 0 && encoded < 2047)
            return f64::from_bits(u64(rstd::uint64_t(encoded) << 52)).to_primitive();
    }
    return value.powf(power).to_primitive();
}

// The caller owns grammar validation; rstd owns correctly rounded decimal conversion.
auto decimal(ref<str> digits) -> Result<double, ParseFloatError> {
    auto result = rstd::from_str<f64>(digits);
    if (result.is_ok())
        return Ok(result.unwrap().to_primitive());
    auto error = result.unwrap_err();
    if (error.kind() == FloatErrorKind::PosOverflow)
        return Ok(infinity());
    if (error.kind() == FloatErrorKind::NegOverflow)
        return Ok(-infinity());
    return Err(error);
}

auto radix_integer(ref<str> digits, unsigned radix) -> double {
    rstd_assert(radix >= 2 && radix <= 36);
    rstd::array<rstd::uint32_t, 32> words{};
    unsigned used = 1;
    for (auto byte : digits.bytes()) {
        auto c = byte.to_primitive();
        unsigned digit = c <= '9' ? c - '0' : (c | 0x20) - 'a' + 10;
        rstd_assert(digit < radix);
        rstd::uint64_t carry = digit;
        for (unsigned i = 0; i < used; ++i) {
            auto value = static_cast<rstd::uint64_t>(words[usize(i)]) * radix + carry;
            words[usize(i)] = static_cast<rstd::uint32_t>(value);
            carry = value >> 32;
        }
        if (carry != 0) {
            if (used == 32)
                return infinity();
            words[usize(used++)] = static_cast<rstd::uint32_t>(carry);
        }
    }
    unsigned count = 0;
    rstd::uint64_t significand = 0;
    bool round_bit = false, sticky = false;
    for (unsigned word = used; word != 0; --word) {
        for (unsigned bit = 32; bit != 0; --bit) {
            bool set = (words[usize(word - 1)] & (rstd::uint32_t(1) << (bit - 1))) != 0;
            if (count == 0 && !set)
                continue;
            ++count;
            if (count <= 53)
                significand = (significand << 1) | set;
            else if (count == 54)
                round_bit = set;
            else
                sticky |= set;
        }
    }
    if (round_bit && (sticky || (significand & 1)))
        ++significand;
    auto scale = count > 53 ? static_cast<int>(count - 53) : 0;
    return ldexp(f64(static_cast<double>(significand)), i32(scale)).to_primitive();
}

auto to_string(double value) -> JsString {
    if (value >= -9007199254740991.0 && value <= 9007199254740991.0) {
        auto integer = static_cast<rstd::int64_t>(value);
        if (static_cast<double>(integer) == value)
            return decimal_integer(integer);
    }
    auto number = f64(value);
    if (number.is_nan())
        return JsString::from_utf8("NaN"_str);
    if (number.is_infinite())
        return JsString::from_utf8(value < 0 ? "-Infinity"_str : "Infinity"_str);
    auto decimal = rstd::num::flt2dec::shortest(f64(value), TieBreaking::ToEven);
    String output;
    if (decimal.negative)
        output.push_ascii('-');
    auto k = static_cast<int>(decimal.len);
    auto n = static_cast<int>(decimal.exponent);
    auto digit = [&](int index) {
        output.push_ascii(static_cast<char>(decimal.digits[usize(static_cast<unsigned>(index))]));
    };
    if (k <= n && n <= 21) {
        for (int i = 0; i < k; ++i)
            digit(i);
        for (int i = k; i < n; ++i)
            output.push_ascii('0');
    } else if (0 < n && n <= 21) {
        for (int i = 0; i < k; ++i) {
            if (i == n)
                output.push_ascii('.');
            digit(i);
        }
    } else if (-6 < n && n <= 0) {
        output.push_str("0."_str);
        for (int i = 0; i < -n; ++i)
            output.push_ascii('0');
        for (int i = 0; i < k; ++i)
            digit(i);
    } else {
        digit(0);
        if (k > 1)
            output.push_ascii('.');
        for (int i = 1; i < k; ++i)
            digit(i);
        output.push_ascii('e');
        if (n - 1 >= 0)
            output.push_ascii('+');
        output.push_str(rstd::format("{}", i32(n - 1)).as_str());
    }
    return JsString::from_utf8(output.as_str());
}

auto to_string(double value, unsigned radix) -> JsString {
    rstd_assert(radix >= 2 && radix <= 36);
    if (radix == 10 || !f64(value).is_finite() || value == 0)
        return to_string(value);
    bool negative = value < 0;
    if (negative)
        value = -value;
    auto number = f64(value);
    if (value <= 4503599627370496.0 && number.trunc() == number) {
        auto digits = JsBigInt::from_u64(static_cast<rstd::uint64_t>(value)).to_string(radix);
        if (!negative)
            return digits;
        Vec<u16> output;
        output.push(u16('-'));
        for (auto digit : digits.units())
            output.push(u16(digit));
        return JsString::from_units(rstd::move(output));
    }
    auto bits = number.to_bits().to_primitive();
    auto scale = JsBigInt::from_u64(1).shift_left(JsBigInt::from_u64(1075)).unwrap();
    auto twice_scale = scale.multiply(JsBigInt::from_u64(2));
    auto exact = scaled_binary64(value);
    auto previous = scaled_binary64(f64::from_bits(u64(bits - 1)).to_primitive());
    auto lower = previous.add(exact);
    auto upper = bits == 0x7fefffffffffffffull
                     ? exact.add(exact).add(exact.subtract(previous))
                     : exact.add(scaled_binary64(f64::from_bits(u64(bits + 1)).to_primitive()));
    bool even = (bits & 1) == 0;
    auto base = JsBigInt::from_u64(radix);
    auto two = JsBigInt::from_u64(2);
    int exponent = int(number.log(f64(double(radix))).floor().to_primitive()) + 1;
    auto power = [&](int position) {
        return base.power(JsBigInt::from_u64(unsigned(position < 0 ? -position : position)))
            .unwrap();
    };
    auto above = [&](int position) {
        auto factor = power(position);
        return position >= 0 ? factor.multiply(scale).compare(exact) > 0
                             : scale.compare(exact.multiply(factor)) > 0;
    };
    while (!above(exponent))
        ++exponent;
    while (above(exponent - 1))
        --exponent;
    auto factor = power(exponent);
    for (;;) {
        auto numerator = exponent < 0 ? exact.multiply(factor) : exact;
        auto denominator = exponent >= 0 ? scale.multiply(factor) : scale;
        auto digits = numerator.divide(denominator).unwrap();
        auto remainder = numerator.remainder(denominator).unwrap();
        auto comparison = remainder.multiply(two).compare(denominator);
        if (comparison > 0 || (comparison == 0 && !digits.remainder(two).unwrap().is_zero()))
            digits = digits.add(JsBigInt::from_u64(1));
        auto candidate = exponent >= 0 ? digits.multiply(factor) : digits;
        auto divisor = exponent >= 0 ? JsBigInt::from_u64(1) : factor;
        auto scaled_candidate = candidate.multiply(twice_scale);
        auto low_comparison = scaled_candidate.compare(lower.multiply(divisor));
        auto high_comparison = scaled_candidate.compare(upper.multiply(divisor));
        if ((low_comparison > 0 || (low_comparison == 0 && even)) &&
            (high_comparison < 0 || (high_comparison == 0 && even))) {
            auto text = digits.to_string(radix);
            auto position = int(text.length().to_primitive()) + exponent;
            Vec<u16> output;
            if (negative)
                output.push(u16('-'));
            if (position <= 0) {
                output.push(u16('0'));
                output.push(u16('.'));
                for (int index = 0; index < -position; ++index)
                    output.push(u16('0'));
            }
            for (usize index{}; index < text.length(); ++index) {
                if (position > 0 && int(index.to_primitive()) == position)
                    output.push(u16('.'));
                output.push(text.at(index));
            }
            for (int index = int(text.length().to_primitive()); index < position; ++index)
                output.push(u16('0'));
            return JsString::from_units(rstd::move(output));
        }
        if (exponent > 0)
            factor = factor.divide(base).unwrap();
        else
            factor = factor.multiply(base);
        --exponent;
    }
}

auto to_fixed(double value, unsigned fraction_digits) -> JsString {
    rstd_assert(fraction_digits <= 100);
    auto number = f64(value);
    if (!number.is_finite() || number.abs() >= f64(1e21))
        return to_string(value);
    bool negative = value < 0;
    auto digits = rounded_decimal(negative ? -value : value, -int(fraction_digits)).to_string();
    return fixed_text(negative, digits, int(digits.length().to_primitive()) - int(fraction_digits));
}

auto to_exponential(double value, Option<unsigned> fraction_digits) -> JsString {
    if (!f64(value).is_finite())
        return to_string(value);
    bool negative = value < 0;
    if (negative)
        value = -value;
    if (value == 0) {
        Vec<u16> digits;
        for (unsigned index = 0; index < (fraction_digits.is_some() ? *fraction_digits + 1 : 1);
             ++index)
            digits.push(u16('0'));
        return scientific_text(false, JsString::from_units(rstd::move(digits)), 0);
    }
    if (fraction_digits.is_some()) {
        auto result = significant_digits(value, *fraction_digits + 1);
        return scientific_text(negative, result.digits, result.exponent);
    }
    auto shortest = rstd::num::flt2dec::shortest(f64(value), TieBreaking::ToEven);
    Vec<u16> digits;
    for (unsigned index = 0; index < shortest.len; ++index)
        digits.push(u16(shortest.digits[usize(index)]));
    return scientific_text(negative, JsString::from_units(rstd::move(digits)),
                           int(shortest.exponent) - 1);
}

auto to_precision(double value, unsigned precision) -> JsString {
    rstd_assert(precision >= 1 && precision <= 100);
    if (!f64(value).is_finite())
        return to_string(value);
    bool negative = value < 0;
    if (negative)
        value = -value;
    SignificantDigits result;
    if (value == 0) {
        Vec<u16> digits;
        for (unsigned index = 0; index < precision; ++index)
            digits.push(u16('0'));
        result = {JsString::from_units(rstd::move(digits)), 0};
    } else {
        result = significant_digits(value, precision);
    }
    if (result.exponent < -6 || result.exponent >= int(precision))
        return scientific_text(negative, result.digits, result.exponent);
    return fixed_text(negative, result.digits, result.exponent + 1);
}

auto from_string(const JsString &input) -> double;
auto mathematical_value(const JsString &input) -> String;
auto parse_float(const JsString &input) -> double;
auto parse_integer(const JsString &input, rstd::int32_t radix) -> double;

auto canonical_numeric_index(const JsString &input) -> Option<double> {
    if (input == JsString::from_utf8("-0"_str))
        return Some(-0.0);
    double value = from_string(input);
    if (!(to_string(value) == input))
        return None();
    return Some(value);
}

} // namespace vecjs::number
