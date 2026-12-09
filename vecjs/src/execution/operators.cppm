module;
#include <rstd/macro.hpp>

export module vecjs:execution.operators;
export import :execution.coercion;
export import :parse.token;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::operators {
inline auto update_numeric(const Value &value, bool increment) -> Value {
    if (value.is_BigInt()) {
        const auto &integer = value.as_BigInt().value;
        auto one = JsBigInt::from_u64(1);
        return Value::BigInt(increment ? integer.add(one) : integer.subtract(one));
    }
    return Value::Number(value.as_Number().value + (increment ? 1 : -1));
}

inline auto compare_bigint_number(const JsBigInt &bigint, double number) -> Option<int> {
    auto value = rstd::f64(number);
    if (value.is_nan())
        return None<int>();
    if (value.is_infinite())
        return Some(value.is_sign_negative() ? 1 : -1);
    auto floor = value.floor().to_primitive();
    auto integer = JsBigInt::from_integral_double(floor).unwrap();
    auto order = bigint.compare(integer);
    return Some(order == 0 && number != floor ? -1 : order);
}
template <class Context>
auto equal(Context &context, Value left, Value right, Span span) -> Result<Completion, Diagnostic> {
    auto normal = [](bool value) { return Ok(Completion::normal(Value::Boolean(value))); };
    for (;;) {
        if (left.tag() == right.tag())
            return normal(strict_equal(left, right));
        bool left_null = left.is_Null() || left.is_Undefined();
        bool right_null = right.is_Null() || right.is_Undefined();
        if (left_null || right_null)
            return normal(left_null && right_null);
        if (left.is_Boolean()) {
            left = Value::Number(left.as_Boolean().value ? 1 : 0);
            continue;
        }
        if (right.is_Boolean()) {
            right = Value::Number(right.as_Boolean().value ? 1 : 0);
            continue;
        }
        if (left.is_Object() || right.is_Object()) {
            bool convert_left = left.is_Object();
            auto result = rstd_try(coercion::to_primitive(context, convert_left ? left : right,
                                                          coercion::Hint::Default, span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            (convert_left ? left : right) = *result.value();
            continue;
        }
        if (left.is_Symbol() || right.is_Symbol())
            return normal(false);
        if (left.is_BigInt() || right.is_BigInt()) {
            bool left_bigint = left.is_BigInt();
            auto bigint = left_bigint ? left.as_BigInt().value : right.as_BigInt().value;
            auto other = left_bigint ? right : left;
            if (other.is_String()) {
                auto parsed = JsBigInt::parse_string(other.as_String().value);
                return normal(parsed.is_some() && bigint == *parsed);
            }
            if (other.is_Number()) {
                auto integer = JsBigInt::from_integral_double(other.as_Number().value);
                return normal(integer.is_some() && bigint == *integer);
            }
            return normal(false);
        }
        return normal(coercion::primitive_number(left) == coercion::primitive_number(right));
    }
}
inline auto number_binary(Punctuator op, double a, double b) -> Value {
    switch (op) {
    case Punctuator::Plus:
        return Value::Number(a + b);
    case Punctuator::Minus:
        return Value::Number(a - b);
    case Punctuator::Star:
        return Value::Number(a * b);
    case Punctuator::Slash:
        return Value::Number(a / b);
    case Punctuator::Percent:
        return Value::Number(number::remainder(a, b));
    case Punctuator::Power:
        return Value::Number(number::exponentiate(a, b));
    case Punctuator::Less:
        return Value::Boolean(a < b);
    case Punctuator::Greater:
        return Value::Boolean(a > b);
    case Punctuator::LessEqual:
        return Value::Boolean(a <= b);
    case Punctuator::GreaterEqual:
        return Value::Boolean(a >= b);
    default:
        break;
    }
    auto x = number::to_uint32(a), y = number::to_uint32(b);
    auto shift = y & 31;
    rstd::uint32_t bits;
    switch (op) {
    case Punctuator::BitAnd:
        bits = x & y;
        break;
    case Punctuator::BitOr:
        bits = x | y;
        break;
    case Punctuator::BitXor:
        bits = x ^ y;
        break;
    case Punctuator::LeftShift:
        bits = x << shift;
        break;
    case Punctuator::RightShift:
        bits = x >> shift;
        if (shift != 0 && (x & 0x80000000u))
            bits |= ~rstd::uint32_t(0) << (32 - shift);
        break;
    case Punctuator::UnsignedRightShift:
        return Value::Number(x >> shift);
    default:
        rstd::panic("invalid binary expression");
    }
    return Value::Number(number::to_int32(static_cast<double>(bits)));
}

template <class Context>
auto binary(Context &context, Punctuator op, Value left, Value right, Span span)
    -> Result<Completion, Diagnostic> {
    auto normal = [](Value value) { return Ok(Completion::normal(rstd::move(value))); };
    if (op == Punctuator::StrictEqual || op == Punctuator::StrictNotEqual) {
        bool result = strict_equal(left, right);
        return normal(Value::Boolean(op == Punctuator::StrictEqual ? result : !result));
    }
    if (op == Punctuator::Equal || op == Punctuator::NotEqual) {
        auto result = rstd_try(equal(context, left, right, span));
        if (result.abrupt() || op == Punctuator::Equal)
            return Ok(rstd::move(result));
        return normal(Value::Boolean(!result.value()->as_Boolean().value));
    }
    if (left.is_Number() && right.is_Number())
        return normal(number_binary(op, left.as_Number().value, right.as_Number().value));
    bool relational = op == Punctuator::Less || op == Punctuator::Greater ||
                      op == Punctuator::LessEqual || op == Punctuator::GreaterEqual;
    {
        auto hint = op == Punctuator::Plus ? coercion::Hint::Default : coercion::Hint::Number;
        auto a = rstd_try(coercion::to_primitive(context, left, hint, span));
        if (a.abrupt())
            return Ok(rstd::move(a));
        auto b = rstd_try(coercion::to_primitive(context, right, hint, span));
        if (b.abrupt())
            return Ok(rstd::move(b));
        left = *a.value();
        right = *b.value();
        if (op == Punctuator::Plus && (left.is_String() || right.is_String())) {
            auto a = rstd_try(coercion::to_string(context, left, span));
            if (a.abrupt())
                return Ok(rstd::move(a));
            auto b = rstd_try(coercion::to_string(context, right, span));
            if (b.abrupt())
                return Ok(rstd::move(b));
            return normal(
                Value::String(a.value()->as_String().value.concat(b.value()->as_String().value)));
        }
        if (relational && left.is_String() && right.is_String()) {
            const auto &x = left.as_String().value, &y = right.as_String().value;
            bool result = op == Punctuator::Less        ? x < y
                          : op == Punctuator::Greater   ? y < x
                          : op == Punctuator::LessEqual ? !(y < x)
                                                        : !(x < y);
            return normal(Value::Boolean(result));
        }
    }
    if (left.is_BigInt() || right.is_BigInt()) {
        if (relational) {
            Option<int> order;
            if (left.is_BigInt() && right.is_BigInt()) {
                order = Some(left.as_BigInt().value.compare(right.as_BigInt().value));
            } else if (left.is_String() || right.is_String()) {
                bool left_bigint = left.is_BigInt();
                auto parsed = JsBigInt::parse_string(left_bigint ? right.as_String().value
                                                                 : left.as_String().value);
                if (parsed.is_some()) {
                    auto comparison =
                        (left_bigint ? left.as_BigInt().value : right.as_BigInt().value)
                            .compare(*parsed);
                    order = Some(left_bigint ? comparison : -comparison);
                }
            } else {
                bool left_bigint = left.is_BigInt();
                auto converted =
                    rstd_try(coercion::to_number(context, left_bigint ? right : left, span));
                if (converted.abrupt())
                    return Ok(rstd::move(converted));
                order = compare_bigint_number(left_bigint ? left.as_BigInt().value
                                                          : right.as_BigInt().value,
                                              converted.value()->as_Number().value);
                if (order.is_some() && !left_bigint)
                    order = Some(-*order);
            }
            bool result = order.is_some() && (op == Punctuator::Less        ? *order < 0
                                              : op == Punctuator::Greater   ? *order > 0
                                              : op == Punctuator::LessEqual ? *order <= 0
                                                                            : *order >= 0);
            return normal(Value::Boolean(result));
        }
        if (!left.is_BigInt() || !right.is_BigInt())
            return Ok(context.type_error("cannot mix BigInt and Number"_str));
        const auto &a = left.as_BigInt().value, &b = right.as_BigInt().value;
        switch (op) {
        case Punctuator::Plus:
            return normal(Value::BigInt(a.add(b)));
        case Punctuator::Minus:
            return normal(Value::BigInt(a.subtract(b)));
        case Punctuator::Star:
            return normal(Value::BigInt(a.multiply(b)));
        case Punctuator::Power: {
            if (b.negative())
                return Ok(context.range_error("negative BigInt exponent"_str));
            auto result = a.power(b);
            if (result.is_none())
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span,
                                      "BigInt exponent exceeds resource limit"_str});
            return normal(Value::BigInt(result.unwrap()));
        }
        case Punctuator::BitAnd:
            return normal(Value::BigInt(a.bit_and(b)));
        case Punctuator::BitOr:
            return normal(Value::BigInt(a.bit_or(b)));
        case Punctuator::BitXor:
            return normal(Value::BigInt(a.bit_xor(b)));
        case Punctuator::LeftShift:
        case Punctuator::RightShift: {
            auto result = op == Punctuator::LeftShift ? a.shift_left(b) : a.shift_right(b);
            if (result.is_none())
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span,
                                      "BigInt shift exceeds resource limit"_str});
            return normal(Value::BigInt(result.unwrap()));
        }
        case Punctuator::UnsignedRightShift:
            return Ok(context.type_error("BigInt unsigned right shift"_str));
        case Punctuator::Slash:
        case Punctuator::Percent: {
            auto result = op == Punctuator::Slash ? a.divide(b) : a.remainder(b);
            if (result.is_none())
                return Ok(context.range_error("BigInt division by zero"_str));
            return normal(Value::BigInt(result.unwrap()));
        }
        default:
            rstd::panic("invalid BigInt binary expression");
        }
    }
    auto first = rstd_try(coercion::to_number(context, left, span));
    if (first.abrupt())
        return Ok(rstd::move(first));
    auto second = rstd_try(coercion::to_number(context, right, span));
    if (second.abrupt())
        return Ok(rstd::move(second));
    return normal(
        number_binary(op, first.value()->as_Number().value, second.value()->as_Number().value));
}
} // namespace vecjs::operators
