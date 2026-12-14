module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:core.object;
export import :core.value.core;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {
struct Property;
class OrdinaryDataSlot {
    ObjectId object_;
    const Property *property_;
    rstd::uint64_t layout_version_;

    OrdinaryDataSlot(ObjectId object, const Property *property, rstd::uint64_t layout_version)
        : object_(object), property_(property), layout_version_(layout_version) {}
    friend class Heap;

  public:
    auto object() const -> ObjectId { return object_; }
};

class PropertyKeyData {
    RSTD_ENUM_DEFAULT(PropertyKeyData, (String), (String, (JsString value;)),
                      (Symbol, (JsSymbol value;)))
};
class PropertyKey {
    PropertyKeyData key_;

  public:
    PropertyKey() = default;
    PropertyKey(JsString value) : key_(PropertyKeyData::String(rstd::move(value))) {}
    PropertyKey(JsSymbol value) : key_(PropertyKeyData::Symbol(rstd::move(value))) {}
    static auto accepts(const Value &value) -> bool {
        return value.is_String() || value.is_Symbol();
    }
    static auto from_value(const Value &value) -> PropertyKey {
        rstd_assert(accepts(value));
        return value.is_String() ? PropertyKey(value.as_String().value)
                                 : PropertyKey(value.as_Symbol().value);
    }
    auto is_string() const -> bool { return key_.is_String(); }
    auto string() const -> const JsString & { return key_.as_String().value; }
    auto symbol() const -> const JsSymbol & { return key_.as_Symbol().value; }
    auto value() const -> Value {
        return is_string() ? Value::String(string()) : Value::Symbol(symbol());
    }
    enum class StringPropertyKind { Ordinary, Length, PossibleIndex };
    auto string_property_kind() const -> StringPropertyKind {
        if (!is_string() || string().empty())
            return StringPropertyKind::Ordinary;
        const auto &name = string();
        const auto first = name.at(usize()).to_primitive();
        if (first >= '0' && first <= '9')
            return StringPropertyKind::PossibleIndex;
        constexpr char16_t length[] = u"length";
        if (name.length() != usize(sizeof(length) / sizeof(*length) - 1))
            return StringPropertyKind::Ordinary;
        for (usize i{}; i < name.length(); ++i)
            if (name.at(i).to_primitive() != length[i.to_primitive()])
                return StringPropertyKind::Ordinary;
        return StringPropertyKind::Length;
    }
    auto function_name() const -> JsString {
        if (is_string())
            return string();
        auto &description = symbol().description();
        if (description.is_none())
            return JsString{};
        using namespace rstd::literals;
        return JsString::from_utf8("["_str)
            .concat(*description)
            .concat(JsString::from_utf8("]"_str));
    }
    friend auto operator==(const PropertyKey &a, const PropertyKey &b) -> bool {
        return a.is_string() == b.is_string() &&
               (a.is_string() ? a.string() == b.string() : a.symbol() == b.symbol());
    }
};
inline auto array_index(const JsString &key) -> Option<rstd::uint32_t> {
    if (key.empty() || key.length() > usize(10))
        return None();
    if (key.length() > usize(1) && key.at(usize()) == u16('0'))
        return None();
    rstd::uint64_t value = 0;
    for (auto unit : key.units()) {
        auto c = unit.to_primitive();
        if (c < '0' || c > '9')
            return None();
        value = value * 10 + c - '0';
    }
    if (value >= 0xffffffffu)
        return None();
    return Some(static_cast<rstd::uint32_t>(value));
}

inline auto array_index(const PropertyKey &key) -> Option<rstd::uint32_t> {
    return key.is_string() ? array_index(key.string()) : None();
}

inline auto array_index(double key) -> Option<rstd::uint32_t> {
    if (!(key >= 0 && key < 0xffffffffu))
        return None();
    auto index = static_cast<rstd::uint32_t>(key);
    if (key != index)
        return None();
    return Some(rstd::uint32_t(index));
}

struct PropertyDescriptor {
    Option<Value> value;
    Option<bool> writable;
    Option<Value> getter;
    Option<Value> setter;
    Option<bool> enumerable;
    Option<bool> configurable;

    auto clone() const -> PropertyDescriptor {
        return {value.is_some() ? Some(Value(*value)) : None(),
                writable,
                getter.is_some() ? Some(Value(*getter)) : None(),
                setter.is_some() ? Some(Value(*setter)) : None(),
                enumerable,
                configurable};
    }
    auto is_data() const -> bool { return value.is_some() || writable.is_some(); }
    auto is_accessor() const -> bool { return getter.is_some() || setter.is_some(); }
};

class LiteralLayout {
    Vec<JsString> names_;

  public:
    static constexpr unsigned limit = 8;
    explicit LiteralLayout(Vec<JsString> names) : names_(rstd::move(names)) {}
    auto size() const -> usize { return names_.len(); }
    auto name(usize index) const -> const JsString & { return names_[index]; }
};

struct DataProperty {
    PropertyKey key;
    Value value;
    bool writable{true};
    bool enumerable{true};
    bool configurable{true};
};

struct AccessorProperty {
    PropertyKey key;
    Value getter;
    Value setter;
    bool enumerable{};
    bool configurable{};
};
struct Property {
    PropertyKey key;
    Value value;
    bool writable{};
    bool enumerable{};
    bool configurable{};
    bool accessor{};
    Value getter;
    Value setter;

    Property(const PropertyKey &name, const Value &input)
        : key(name), value(input), writable(true), enumerable(true), configurable(true) {}
    explicit Property(DataProperty data)
        : key(rstd::move(data.key)), value(rstd::move(data.value)), writable(data.writable),
          enumerable(data.enumerable), configurable(data.configurable) {}
    explicit Property(AccessorProperty data)
        : key(rstd::move(data.key)), enumerable(data.enumerable), configurable(data.configurable),
          accessor(true), getter(rstd::move(data.getter)), setter(rstd::move(data.setter)) {}
};
inline auto property_descriptor(const Property &property) -> PropertyDescriptor {
    PropertyDescriptor descriptor;
    descriptor.enumerable = Some(bool(property.enumerable));
    descriptor.configurable = Some(bool(property.configurable));
    if (property.accessor) {
        descriptor.getter = Some(Value(property.getter));
        descriptor.setter = Some(Value(property.setter));
    } else {
        descriptor.value = Some(Value(property.value));
        descriptor.writable = Some(bool(property.writable));
    }
    return descriptor;
}
inline auto compatible_property_descriptor(bool extensible, const PropertyDescriptor &descriptor,
                                           const Option<Property> &current) -> bool {
    if (descriptor.is_data() && descriptor.is_accessor())
        return false;
    if (current.is_none())
        return extensible;
    if (current->configurable)
        return true;
    if ((descriptor.configurable.is_some() && *descriptor.configurable) ||
        (descriptor.enumerable.is_some() && *descriptor.enumerable != current->enumerable))
        return false;
    if ((descriptor.is_accessor() && !current->accessor) ||
        (descriptor.is_data() && current->accessor))
        return false;
    if (current->accessor)
        return (descriptor.getter.is_none() || same_value(*descriptor.getter, current->getter)) &&
               (descriptor.setter.is_none() || same_value(*descriptor.setter, current->setter));
    if (current->writable)
        return true;
    return (descriptor.writable.is_none() || !*descriptor.writable) &&
           (descriptor.value.is_none() || same_value(*descriptor.value, current->value));
}
inline auto complete_property(const PropertyKey &key, const PropertyDescriptor &descriptor)
    -> Property {
    bool enumerable = descriptor.enumerable.is_some() && *descriptor.enumerable;
    bool configurable = descriptor.configurable.is_some() && *descriptor.configurable;
    if (descriptor.is_accessor())
        return Property(AccessorProperty{
            key, descriptor.getter.is_some() ? *descriptor.getter : Value{},
            descriptor.setter.is_some() ? *descriptor.setter : Value{}, enumerable, configurable});
    return Property(DataProperty{key, descriptor.value.is_some() ? *descriptor.value : Value{},
                                 descriptor.writable.is_some() && *descriptor.writable, enumerable,
                                 configurable});
}
class PropertyRead {
    RSTD_ENUM(PropertyRead, (Value, (vecjs::Value value;)), (Getter, (vecjs::Value function;)))
};
class PropertyDefinition {
    RSTD_ENUM(PropertyDefinition, (Defined, (bool success;)),
              (ArrayLength, (ObjectId object; PropertyDescriptor descriptor;)),
              (TypedArrayElement, (ObjectId object; double index; Value value;)))
};
class PropertyWrite {
    RSTD_ENUM(PropertyWrite, (Stored, (bool success;)), (Setter, (Value function;)),
              (ArrayLength, (ObjectId object; PropertyDescriptor descriptor;)),
              (TypedArrayElement, (ObjectId object; double index;)))
};

} // namespace vecjs

export namespace rstd {
template <> struct Impl<hash::Hash, vecjs::PropertyKey> : ImplBase<vecjs::PropertyKey> {
    template <class H>
        requires Impled<H, hash::Hasher>
    void hash(H &state) const noexcept {
        const auto &key = this->self();
        hash::write_value(state, static_cast<unsigned>(key.is_string()));
        if (key.is_string()) {
            for (auto unit : key.string().units())
                hash::write_value(state, unit);
        } else {
            hash::write_value(state, key.symbol().identity_hash());
        }
    }
};
} // namespace rstd
