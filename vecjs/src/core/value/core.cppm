module;
#include <rstd/macro.hpp>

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
    // Object identity carries the immutable slot so ToBoolean needs no heap lookup.
    static constexpr rstd::uint64_t html_dda_flag = rstd::uint64_t(1) << 63;
    auto is_html_dda() const -> bool { return (generation & html_dda_flag) != 0; }
    auto operator==(const ObjectId &) const -> bool = default;
};

struct EnvironmentId {
    rstd::uint64_t heap;
    usize slot;
    rstd::uint64_t generation;
    auto operator==(const EnvironmentId &) const -> bool = default;
};

class Value {
  public:
    using Self = Value;
    static constexpr rstd::size_t rstd_enum_variant_count = 8;
    enum class Tag : rstd::uint8_t {
        Undefined,
        Null,
        Boolean,
        Number,
        BigInt,
        String,
        Symbol,
        Object
    };

    struct Boolean_payload {
        bool value;
    };
    struct Number_payload {
        double value;
    };
    struct BigInt_payload {
        JsBigInt value;
    };
    struct String_payload {
        JsString value;
    };
    struct Symbol_payload {
        JsSymbol value;
    };
    struct Object_payload {
        ObjectId id;
    };

  private:
    union Immediate {
        unsigned char empty{};
        Boolean_payload boolean;
        Number_payload number;
        Object_payload object;
    };

    union Payload {
        Immediate immediate{};
        BigInt_payload bigint;
        String_payload string;
        Symbol_payload symbol;

        constexpr ~Payload() {}
    };

    // The public tag and visitor index keep their original numbering.
    static constexpr rstd::uint8_t owned_bit = 0x80;
    static_assert(rstd_enum_variant_count <= owned_bit);

    static constexpr auto encode(Tag tag) noexcept -> rstd::uint8_t {
        const bool owned = tag == Tag::BigInt || tag == Tag::String || tag == Tag::Symbol;
        return static_cast<rstd::uint8_t>(tag) | (owned ? owned_bit : 0);
    }
    static constexpr auto owns_payload(rstd::uint8_t tag) noexcept -> bool {
        return (tag & owned_bit) != 0;
    }

    rstd::uint8_t tag_ = encode(Tag::Undefined);
    Payload payload_;

    [[gnu::noinline]] constexpr void destroy_owned_payload() noexcept {
        switch (tag()) {
        case Tag::BigInt:
            payload_.bigint.~BigInt_payload();
            break;
        case Tag::String:
            payload_.string.~String_payload();
            break;
        case Tag::Symbol:
            payload_.symbol.~Symbol_payload();
            break;
        default:
            break;
        }
    }

    template <class T> constexpr void replace_payload(T *target, Tag tag, T next) noexcept {
        release_owned_payload();
        rstd::construct_at(target, rstd::move(next));
        tag_ = encode(tag);
    }

    constexpr void assign_immediate(const Value &other) noexcept {
        payload_.immediate = other.payload_.immediate;
        tag_ = other.tag_;
    }

    template <class Other> [[gnu::noinline]] constexpr void assign_with_ownership(Other &&other) {
        if (this == &other)
            return;
        switch (other.tag()) {
        case Tag::BigInt:
            replace_payload(&payload_.bigint, Tag::BigInt,
                            rstd::forward<Other>(other).payload_.bigint);
            break;
        case Tag::String:
            replace_payload(&payload_.string, Tag::String,
                            rstd::forward<Other>(other).payload_.string);
            break;
        case Tag::Symbol:
            replace_payload(&payload_.symbol, Tag::Symbol,
                            rstd::forward<Other>(other).payload_.symbol);
            break;
        default:
            release_owned_payload();
            assign_immediate(other);
        }
    }

    template <class Other> constexpr void assign_payload(Other &&other) {
        if (owns_payload(tag_ | other.tag_))
            assign_with_ownership(rstd::forward<Other>(other));
        else
            assign_immediate(other);
    }

    // Use Choice to express the public visitor constraints.
    using ChoiceShape =
        rstd::Choice<rstd::choice_case<Tag::Undefined, void>, rstd::choice_case<Tag::Null, void>,
                     rstd::choice_case<Tag::Boolean, Boolean_payload>,
                     rstd::choice_case<Tag::Number, Number_payload>,
                     rstd::choice_case<Tag::BigInt, BigInt_payload>,
                     rstd::choice_case<Tag::String, String_payload>,
                     rstd::choice_case<Tag::Symbol, Symbol_payload>,
                     rstd::choice_case<Tag::Object, Object_payload>>;

    template <class Receiver, class Visitor>
    static constexpr decltype(auto) visit_payload(Receiver &&self, Visitor &&visitor) {
        switch (self.tag()) {
        case Tag::Undefined:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::Undefined>{});
        case Tag::Null:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::Null>{});
        case Tag::Boolean:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::Boolean>{},
                                                   rstd::forward<Receiver>(self).as_Boolean());
        case Tag::Number:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::Number>{},
                                                   rstd::forward<Receiver>(self).as_Number());
        case Tag::BigInt:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::BigInt>{},
                                                   rstd::forward<Receiver>(self).as_BigInt());
        case Tag::String:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::String>{},
                                                   rstd::forward<Receiver>(self).as_String());
        case Tag::Symbol:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::Symbol>{},
                                                   rstd::forward<Receiver>(self).as_Symbol());
        case Tag::Object:
            return rstd::forward<Visitor>(visitor)(rstd::choice_tag<Tag::Object>{},
                                                   rstd::forward<Receiver>(self).as_Object());
        }
        rstd::unreachable();
    }

  public:
    constexpr Value() noexcept = default;
    constexpr Value(const Value &other) { assign_payload(other); }
    constexpr Value(Value &&other) noexcept { assign_payload(rstd::move(other)); }

    constexpr ~Value() {
        if (owns_payload(tag_))
            destroy_owned_payload();
    }

    constexpr auto operator=(const Value &other) -> Value & {
        assign_payload(other);
        return *this;
    }

    constexpr auto operator=(Value &&other) noexcept -> Value & {
        assign_payload(rstd::move(other));
        return *this;
    }

    constexpr void release_owned_payload() noexcept {
        if (owns_payload(tag_)) {
            destroy_owned_payload();
            rstd::construct_at(&payload_.immediate);
            tag_ = encode(Tag::Undefined);
        }
    }

    [[nodiscard]] constexpr auto tag() const noexcept -> Tag {
        return static_cast<Tag>(tag_ & ~owned_bit);
    }
    [[nodiscard]] constexpr auto index() const noexcept -> rstd::size_t {
        return static_cast<rstd::size_t>(tag());
    }

#define VECJS_EMPTY_VALUE(Name)                                                                    \
    [[nodiscard]] static constexpr auto Name() noexcept -> Value {                                 \
        Value result;                                                                              \
        result.tag_ = encode(Tag::Name);                                                           \
        return result;                                                                             \
    }                                                                                              \
    constexpr void replace_##Name() noexcept {                                                     \
        release_owned_payload();                                                                   \
        tag_ = encode(Tag::Name);                                                                  \
    }                                                                                              \
    [[nodiscard]] constexpr auto is_##Name() const noexcept -> bool {                              \
        return tag_ == encode(Tag::Name);                                                          \
    }                                                                                              \
    struct Name##_variant {                                                                        \
        using payload_type = void;                                                                 \
        static constexpr char name[] = #Name;                                                      \
        static constexpr auto matches(const Value &value) noexcept -> bool {                       \
            return value.is_##Name();                                                              \
        }                                                                                          \
        static constexpr auto make() noexcept -> Value { return Value::Name(); }                   \
    };

#define VECJS_PAYLOAD_VALUE(Name, Member)                                                          \
    template <class... Args>                                                                       \
        requires rstd::mtp::init<Name##_payload, Args...>                                          \
    [[nodiscard]] static constexpr auto Name(Args &&...args) noexcept(                             \
        rstd::mtp::noex_init_v<Name##_payload, Args...>) -> Value {                                \
        Value result;                                                                              \
        rstd::construct_at(&result.payload_.Member, rstd::forward<Args>(args)...);                 \
        result.tag_ = encode(Tag::Name);                                                           \
        return result;                                                                             \
    }                                                                                              \
    template <class... Args>                                                                       \
        requires rstd::mtp::init<Name##_payload, Args...>                                          \
    constexpr void replace_##Name(Args &&...args) noexcept(                                        \
        rstd::mtp::noex_init_v<Name##_payload, Args...>) {                                         \
        replace_payload(&payload_.Member, Tag::Name,                                               \
                        Name##_payload(rstd::forward<Args>(args)...));                             \
    }                                                                                              \
    [[nodiscard]] constexpr auto is_##Name() const noexcept -> bool {                              \
        return tag_ == encode(Tag::Name);                                                          \
    }                                                                                              \
    [[nodiscard]] constexpr auto as_##Name() & noexcept -> Name##_payload & {                      \
        rstd_assert(is_##Name());                                                                  \
        return payload_.Member;                                                                    \
    }                                                                                              \
    [[nodiscard]] constexpr auto as_##Name() const & noexcept -> const Name##_payload & {          \
        rstd_assert(is_##Name());                                                                  \
        return payload_.Member;                                                                    \
    }                                                                                              \
    [[nodiscard]] constexpr auto as_##Name() && noexcept -> Name##_payload && {                    \
        return rstd::move(as_##Name());                                                            \
    }                                                                                              \
    [[nodiscard]] constexpr auto as_##Name() const && noexcept -> const Name##_payload && {        \
        return static_cast<const Name##_payload &&>(as_##Name());                                  \
    }                                                                                              \
    struct Name##_variant {                                                                        \
        using payload_type = Name##_payload;                                                       \
        static constexpr char name[] = #Name;                                                      \
        static constexpr auto matches(const Value &value) noexcept -> bool {                       \
            return value.is_##Name();                                                              \
        }                                                                                          \
        template <class... Args> static constexpr auto make(Args &&...args) -> Value {             \
            return Value::Name(rstd::forward<Args>(args)...);                                      \
        }                                                                                          \
        static constexpr auto get(const Value &value) -> const payload_type & {                    \
            return value.as_##Name();                                                              \
        }                                                                                          \
    };

    VECJS_EMPTY_VALUE(Undefined)
    VECJS_EMPTY_VALUE(Null)
    VECJS_PAYLOAD_VALUE(Boolean, immediate.boolean)
    VECJS_PAYLOAD_VALUE(Number, immediate.number)
    VECJS_PAYLOAD_VALUE(BigInt, bigint)
    VECJS_PAYLOAD_VALUE(String, string)
    VECJS_PAYLOAD_VALUE(Symbol, symbol)
    VECJS_PAYLOAD_VALUE(Object, immediate.object)

#undef VECJS_EMPTY_VALUE
#undef VECJS_PAYLOAD_VALUE

    using Variants =
        rstd::VariantList<Undefined_variant, Null_variant, Boolean_variant, Number_variant,
                          BigInt_variant, String_variant, Symbol_variant, Object_variant>;

#define VECJS_VALUE_VISIT(Method, Qualifier, Shape, Receiver)                                      \
    template <class Visitor>                                                                       \
        requires requires(Shape shape, Visitor &&visitor) {                                        \
            rstd::forward<Shape>(shape).Method(rstd::forward<Visitor>(visitor));                   \
        }                                                                                          \
    constexpr decltype(auto) Method(Visitor &&visitor) Qualifier noexcept(                         \
        noexcept(rstd::mtp::declval<Shape>().Method(rstd::forward<Visitor>(visitor)))) {           \
        return visit_payload(Receiver, rstd::forward<Visitor>(visitor));                           \
    }

    VECJS_VALUE_VISIT(visit, &, ChoiceShape &, *this)
    VECJS_VALUE_VISIT(visit, const &, const ChoiceShape &, *this)
    VECJS_VALUE_VISIT(visit, &&, ChoiceShape &&, rstd::move(*this))
    VECJS_VALUE_VISIT(visit, const &&, const ChoiceShape &&, static_cast<const Value &&>(*this))
    VECJS_VALUE_VISIT(visit_mut, &, ChoiceShape &, *this)
    VECJS_VALUE_VISIT(visit_mut, &&, ChoiceShape &&, rstd::move(*this))

#undef VECJS_VALUE_VISIT

    auto is_html_dda() const -> bool { return is_Object() && as_Object().id.is_html_dda(); }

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
            return true;
        case Tag::Object:
            return !as_Object().id.is_html_dda();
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
