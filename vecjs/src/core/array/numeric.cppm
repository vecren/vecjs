export module vecjs:core.array.numeric;
import :core.value.core;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::binary_numeric {
enum class ElementType {
    Int8,
    Uint8,
    Uint8Clamped,
    Int16,
    Uint16,
    Int32,
    Uint32,
    Float16,
    Float32,
    Float64,
    BigInt64,
    BigUint64
};
inline auto name(ElementType type) -> ref<str> {
    switch (type) {
    case ElementType::Int8:
        return "Int8Array"_str;
    case ElementType::Uint8:
        return "Uint8Array"_str;
    case ElementType::Uint8Clamped:
        return "Uint8ClampedArray"_str;
    case ElementType::Int16:
        return "Int16Array"_str;
    case ElementType::Uint16:
        return "Uint16Array"_str;
    case ElementType::Int32:
        return "Int32Array"_str;
    case ElementType::Uint32:
        return "Uint32Array"_str;
    case ElementType::Float16:
        return "Float16Array"_str;
    case ElementType::Float32:
        return "Float32Array"_str;
    case ElementType::Float64:
        return "Float64Array"_str;
    case ElementType::BigInt64:
        return "BigInt64Array"_str;
    case ElementType::BigUint64:
        return "BigUint64Array"_str;
    }
    rstd::unreachable();
}
inline auto size(ElementType type) -> unsigned {
    switch (type) {
    case ElementType::Int8:
    case ElementType::Uint8:
    case ElementType::Uint8Clamped:
        return 1;
    case ElementType::Int16:
    case ElementType::Uint16:
    case ElementType::Float16:
        return 2;
    case ElementType::Int32:
    case ElementType::Uint32:
    case ElementType::Float32:
        return 4;
    case ElementType::Float64:
    case ElementType::BigInt64:
    case ElementType::BigUint64:
        return 8;
    }
    rstd::unreachable();
}
inline auto bigint(ElementType type) -> bool {
    return type == ElementType::BigInt64 || type == ElementType::BigUint64;
}
inline auto unclamped_integer(ElementType type) -> bool {
    return (type >= ElementType::Int8 && type <= ElementType::Uint32 &&
            type != ElementType::Uint8Clamped) ||
           bigint(type);
}
inline auto float16_bits(double value) -> rstd::uint16_t {
    auto rounded = f64(number::f16round(value));
    auto bits = rounded.to_bits().to_primitive();
    auto sign = rstd::uint16_t((bits >> 48) & 0x8000);
    if (rounded.is_nan())
        return sign | 0x7e00;
    if (rounded.is_infinite())
        return sign | 0x7c00;
    if (rounded == f64())
        return sign;
    auto exponent = int((bits >> 52) & 0x7ff) - 1023;
    if (exponent < -14)
        return sign | rstd::uint16_t((rounded.abs() * f64(16777216.0)).to_primitive());
    return sign | rstd::uint16_t((exponent + 15) << 10) | rstd::uint16_t((bits >> 42) & 0x3ff);
}
inline auto float16_number(rstd::uint16_t bits) -> double {
    auto sign = (bits & 0x8000) ? -1.0 : 1.0;
    auto exponent = unsigned((bits >> 10) & 31);
    auto fraction = unsigned(bits & 0x3ff);
    if (exponent == 31)
        return fraction ? f64::NAN_.to_primitive() : sign * f64::INFINITY_.to_primitive();
    if (exponent == 0)
        return sign * number::ldexp(f64(double(fraction)), i32(-24)).to_primitive();
    return sign *
           number::ldexp(f64(double(1024 + fraction)), i32(int(exponent) - 25)).to_primitive();
}
inline auto encode(ElementType type, const Value &value) -> rstd::uint64_t {
    if (bigint(type))
        return value.as_BigInt().value.to_uint64_bits();
    auto number = value.as_Number().value;
    switch (type) {
    case ElementType::Int8:
    case ElementType::Uint8:
        return number::to_uint32(number) & 0xff;
    case ElementType::Uint8Clamped: {
        if (f64(number).is_nan() || number <= 0)
            return 0;
        if (number >= 255)
            return 255;
        auto lower = rstd::uint64_t(number);
        auto fraction = number - double(lower);
        return lower + (fraction > 0.5 || (fraction == 0.5 && (lower & 1)));
    }
    case ElementType::Int16:
    case ElementType::Uint16:
        return number::to_uint32(number) & 0xffff;
    case ElementType::Int32:
    case ElementType::Uint32:
        return number::to_uint32(number);
    case ElementType::Float16:
        return float16_bits(number);
    case ElementType::Float32:
        return f32(static_cast<float>(number)).to_bits().to_primitive();
    case ElementType::Float64:
        return f64(number).to_bits().to_primitive();
    case ElementType::BigInt64:
    case ElementType::BigUint64:
        rstd::unreachable();
    }
    rstd::unreachable();
}
inline auto sort_key(ElementType type, rstd::uint64_t bits) -> rstd::uint64_t {
    const auto sign = rstd::uint64_t(1) << (size(type) * 8 - 1);
    switch (type) {
    case ElementType::Int8:
    case ElementType::Int16:
    case ElementType::Int32:
    case ElementType::BigInt64:
        return bits ^ sign;
    case ElementType::Float16:
    case ElementType::Float32:
    case ElementType::Float64: {
        // Collapse all NaN keys but keep their payloads and order in the source list.
        const auto infinity = type == ElementType::Float16   ? 0x7c00ull
                              : type == ElementType::Float32 ? 0x7f800000ull
                                                             : 0x7ff0000000000000ull;
        if ((bits & ~sign) > infinity)
            return ~rstd::uint64_t(0);
        return bits & sign ? ~bits : bits ^ sign;
    }
    default:
        return bits;
    }
}
inline auto decode(ElementType type, rstd::uint64_t bits) -> Value {
    switch (type) {
    case ElementType::Int8:
    case ElementType::Int16:
    case ElementType::Int32: {
        auto width = size(type) * 8;
        auto sign = rstd::uint64_t(1) << (width - 1);
        auto integer = (bits & sign) ? rstd::int64_t(bits) - rstd::int64_t(1ull << width)
                                     : rstd::int64_t(bits);
        return Value::Number(double(integer));
    }
    case ElementType::Uint8:
    case ElementType::Uint8Clamped:
    case ElementType::Uint16:
    case ElementType::Uint32:
        return Value::Number(double(bits));
    case ElementType::Float16:
        return Value::Number(float16_number(rstd::uint16_t(bits)));
    case ElementType::Float32:
        return Value::Number(
            double(f32::from_bits(u32(static_cast<rstd::uint32_t>(bits))).to_primitive()));
    case ElementType::Float64:
        return Value::Number(f64::from_bits(u64(bits)).to_primitive());
    case ElementType::BigInt64:
        return Value::BigInt(JsBigInt::from_i64(rstd::bit_cast<rstd::int64_t>(bits)));
    case ElementType::BigUint64:
        return Value::BigInt(JsBigInt::from_u64(bits));
    }
    rstd::unreachable();
}
} // namespace vecjs::binary_numeric
