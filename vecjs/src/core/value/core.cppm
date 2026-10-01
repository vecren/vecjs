module;
#include <rstd/enum.hpp>

export module vecjs:core.value.core;
export import :core.value.string;
export import :core.value.bigint;
export import :core.value.symbol;
import :core.value.number;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {

struct ObjectId {
    rstd::uint64_t heap;
    usize slot;
    rstd::uint64_t generation;
    auto operator==(const ObjectId &) const -> bool = default;
};

struct EnvironmentId {
    rstd::uint64_t heap;
    usize slot;
    rstd::uint64_t generation;
    auto operator==(const EnvironmentId &) const -> bool = default;
};

class Value {
    RSTD_ENUM_DEFAULT(Value, (Undefined), (Undefined), (Null), (Boolean, (bool value;)),
                      (Number, (double value;)), (BigInt, (JsBigInt value;)),
                      (String, (JsString value;)), (Symbol, (JsSymbol value;)),
                      (Object, (ObjectId id;)))

  public:
    auto to_boolean() const -> bool {
        switch (tag()) {
        case Tag::Undefined:
        case Tag::Null:
            return false;
        case Tag::Boolean:
            return as_Boolean().value;
        case Tag::Number: {
            auto value = f64(as_Number().value);
            return value != f64() && !value.is_nan();
        }
        case Tag::BigInt:
            return !as_BigInt().value.is_zero();
        case Tag::String:
            return !as_String().value.empty();
        case Tag::Symbol:
        case Tag::Object:
            return true;
        }
        rstd::unreachable();
    }
};

inline auto can_be_held_weakly(const Value &value) -> bool {
    return value.is_Object() || (value.is_Symbol() && value.as_Symbol().value.can_be_held_weakly());
}

auto strict_equal(const Value &a, const Value &b) -> bool {
    if (a.tag() != b.tag())
        return false;
    switch (a.tag()) {
    case Value::Tag::Undefined:
    case Value::Tag::Null:
        return true;
    case Value::Tag::Boolean:
        return a.as_Boolean().value == b.as_Boolean().value;
    case Value::Tag::Number:
        return a.as_Number().value == b.as_Number().value;
    case Value::Tag::BigInt:
        return a.as_BigInt().value == b.as_BigInt().value;
    case Value::Tag::String:
        return a.as_String().value == b.as_String().value;
    case Value::Tag::Symbol:
        return a.as_Symbol().value == b.as_Symbol().value;
    case Value::Tag::Object:
        return a.as_Object().id == b.as_Object().id;
    }
    rstd::unreachable();
}

auto same_value(const Value &a, const Value &b) -> bool {
    if (a.is_Number() && b.is_Number())
        return number::same_value(a.as_Number().value, b.as_Number().value);
    return strict_equal(a, b);
}

auto same_value_zero(const Value &a, const Value &b) -> bool {
    if (a.is_Number() && b.is_Number())
        return number::same_value_zero(a.as_Number().value, b.as_Number().value);
    return strict_equal(a, b);
}

} // namespace vecjs
