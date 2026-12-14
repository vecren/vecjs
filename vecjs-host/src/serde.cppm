module;
#include <rstd/macro.hpp>

export module vecjs.host:serde;

import vecjs;
import :native;
import rstd.serde;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::host {
struct Serde {};
} // namespace vecjs::host

namespace vecjs::host::serde_detail {
using rstd::serde::Error;
using rstd::serde::PathTrace;
template <class T> using Fallible = Result<T, Error>;

struct State {
    using error_type = Error;
    static constexpr NativeCall::Limits limits{16, true};
    NativeCall &call;
    PathTrace path;

    auto invalid_value(ref<str> message) const -> Error {
        return Error::invalid_value(path.snapshot(), message);
    }
    auto unsupported(ref<str> message) const -> Error {
        return Error::unsupported(path.snapshot(), message);
    }
    auto invariant(ref<str> message) const -> Error {
        return Error::invariant(path.snapshot(), message);
    }
    template <class T> auto check(Converted<T> value) const -> Fallible<T> {
        if (value.is_err())
            return Err(invalid_value(value.unwrap_err()));
        return Ok(value.unwrap());
    }
};

struct SequenceWriter;
struct MapWriter;
struct Writer : State {
    using value_type = Value;
    using result_type = Fallible<Value>;
    using sequence_type = SequenceWriter;
    using map_type = MapWriter;

    template <class T> auto write(const T &value) -> result_type {
        NativeCall::Frame frame(call, {}, limits);
        if (!frame.error().is_empty())
            return Err(invalid_value(frame.error()));
        return rstd::serde::serialize(*this, value);
    }

    auto serialize_none() -> result_type { return Ok(Value::Null()); }
    auto serialize_unit() -> result_type { return Ok(Value::Null()); }
    auto serialize_bool(bool value) -> result_type { return Ok(Value::Boolean(value)); }
    auto serialize_i64(i64 value) -> result_type {
        if (value.to_primitive() < -9007199254740991LL || value.to_primitive() > 9007199254740991LL)
            return Err(invalid_value("expected a safe JavaScript integer"_str));
        return Ok(Value::Number(double(value.to_primitive())));
    }
    auto serialize_u64(u64 value) -> result_type {
        if (value.to_primitive() > 9007199254740991ULL)
            return Err(invalid_value("expected a safe JavaScript integer"_str));
        return Ok(Value::Number(double(value.to_primitive())));
    }
    auto serialize_f64(f64 value) -> result_type {
        if (!value.is_finite())
            return Err(invalid_value("expected a finite number"_str));
        return Ok(Value::Number(value.to_primitive()));
    }
    auto serialize_string(ref<str> text) -> result_type {
        return Ok(Value::String(JsString::from_utf8(text)));
    }
    auto serialize_unit_variant(ref<str> name) -> result_type { return serialize_string(name); }
    template <class T> auto serialize_some(const T &value) -> result_type {
        auto result = rstd_try(rstd::serde::serialize(*this, value));
        if (result.is_Null() || result.is_Undefined())
            return Err(unsupported("nested nullable values require a tagged representation"_str));
        return Ok(rstd::move(result));
    }
    template <class T> auto serialize_newtype(ref<str>, const T &value) -> result_type {
        return rstd::serde::serialize(*this, value);
    }
    template <class T>
    auto serialize_newtype_variant(ref<str> name, const T &value) -> result_type {
        auto result = rstd_try(check(call.object()));
        auto child = Writer{{call, path.with_field("value"_str)}};
        auto payload = rstd_try(child.write(value));
        rstd_try(check(
            call.define(result, JsString::from_utf8("tag"_str), rstd_try(serialize_string(name)))));
        rstd_try(check(call.define(result, JsString::from_utf8("value"_str), rstd::move(payload))));
        return Ok(rstd::move(result));
    }
    auto serialize_bytes(slice<u8> bytes) -> result_type;
    auto begin_sequence(usize) -> Fallible<SequenceWriter>;
    auto begin_map(usize) -> Fallible<MapWriter>;
};

struct SequenceWriter : State {
    Value result;
    usize index{};
    bool ended{};

    template <class T> auto element(const T &value) -> Fallible<empty> {
        if (ended)
            return Err(invariant("sequence already ended"_str));
        auto child = Writer{{call, path.with_index(index)}};
        auto item = rstd_try(child.write(value));
        auto key = number::to_string(double(index.to_primitive()));
        ++index;
        return check(call.define(result, rstd::move(key), rstd::move(item)));
    }
    auto end() -> Fallible<Value> {
        if (ended)
            return Err(invariant("sequence already ended"_str));
        ended = true;
        return Ok(rstd::move(result));
    }
};

struct MapWriter : State {
    Value result;
    Option<String> pending{};
    bool ended{};

    template <class T> auto key(const T &value) -> Fallible<empty> {
        if (ended || pending)
            return Err(invariant("unexpected map key"_str));
        auto child = Writer{{call, path.clone()}};
        auto encoded = rstd_try(child.write(value));
        pending = Some(rstd_try(check(decode_native<String>(encoded))));
        return Ok(empty{});
    }
    template <class T> auto value(const T &value) -> Fallible<empty> {
        if (ended || !pending)
            return Err(invariant("unexpected map value"_str));
        auto name = pending.take().unwrap();
        auto child = Writer{{call, path.with_field(name.as_str())}};
        auto field = rstd_try(child.write(value));
        return check(call.define(result, JsString::from_utf8(name.as_str()), rstd::move(field)));
    }
    auto end() -> Fallible<Value> {
        if (ended || pending)
            return Err(invariant("incomplete map"_str));
        ended = true;
        return Ok(rstd::move(result));
    }
};

auto Writer::begin_sequence(usize) -> Fallible<SequenceWriter> {
    return Ok(SequenceWriter{{call, path.clone()}, rstd_try(check(call.array()))});
}
auto Writer::begin_map(usize) -> Fallible<MapWriter> {
    return Ok(MapWriter{{call, path.clone()}, rstd_try(check(call.object()))});
}
auto Writer::serialize_bytes(slice<u8> bytes) -> result_type {
    auto sequence = rstd_try(begin_sequence(bytes.len()));
    for (auto byte : bytes)
        rstd_try(sequence.element(byte));
    return sequence.end();
}

struct SequenceReader;
struct MapReader;
struct EnumReader;
struct Reader : State {
    using sequence_type = SequenceReader;
    using map_type = MapReader;
    using enum_type = EnumReader;

    const Value &input;
    template <class T> auto read() -> Fallible<T> {
        NativeCall::Frame frame(call, input, limits);
        if (!frame.error().is_empty())
            return Err(invalid_value(frame.error()));
        return rstd::serde::deserialize<T>(*this);
    }

    auto missing_field(ref<str> name) const -> Error {
        return Error::missing_field(path.snapshot(), name);
    }
    auto unknown_field(ref<str> name) const -> Error {
        return Error::unknown_field(path.snapshot(), name);
    }
    auto unknown_variant(ref<str> name) const -> Error {
        return Error::unknown_variant(path.snapshot(), name);
    }
    auto duplicate_field(ref<str> name) const -> Error {
        return Error::duplicate_field(path.snapshot(), name);
    }
    auto ignore_value() -> Fallible<empty> { return Ok(empty{}); }
    auto deserialize_unit() -> Fallible<empty> {
        if (!input.is_Null())
            return Err(invalid_value("expected null"_str));
        return Ok(empty{});
    }
    auto deserialize_bool() -> Fallible<bool> { return check(decode_native<bool>(input)); }
    auto deserialize_string() -> Fallible<String> { return check(decode_native<String>(input)); }
    auto deserialize_f64() -> Fallible<f64> {
        if (!input.is_Number() || !f64(input.as_Number().value).is_finite())
            return Err(invalid_value("expected a finite number"_str));
        return Ok(f64(input.as_Number().value));
    }
    auto deserialize_i64() -> Fallible<i64> {
        auto n = rstd_try(deserialize_f64()).to_primitive();
        if (n < -9007199254740991. || n > 9007199254740991. || double(rstd::int64_t(n)) != n)
            return Err(invalid_value("expected a safe JavaScript integer"_str));
        return Ok(i64(rstd::int64_t(n)));
    }
    auto deserialize_u64() -> Fallible<u64> {
        auto n = rstd_try(deserialize_i64()).to_primitive();
        if (n < 0)
            return Err(invalid_value("expected a nonnegative integer"_str));
        return Ok(u64(rstd::uint64_t(n)));
    }
    auto deserialize_bytes() -> Fallible<Vec<u8>> {
        return rstd::serde::deserialize<Vec<u8>>(*this);
    }
    template <class T> auto deserialize_option() -> Fallible<Option<T>> {
        if (input.is_Null())
            return Ok(None<T>());
        auto value = rstd_try(rstd::serde::deserialize<T>(*this));
        return Ok(Some(rstd::move(value)));
    }
    template <class T> auto deserialize_newtype(ref<str>) -> Fallible<T> {
        return rstd::serde::deserialize<T>(*this);
    }

    auto begin_sequence() -> Fallible<SequenceReader>;
    auto begin_map() -> Fallible<MapReader>;
    auto begin_enum() -> Fallible<EnumReader>;
};

struct SequenceReader : State {
    const Value &input;
    usize length;
    usize index{};
    bool ended{};

    template <class T> auto next() -> Fallible<Option<T>> {
        if (ended)
            return Err(invariant("sequence already ended"_str));
        if (index == length)
            return Ok(None<T>());
        auto element = rstd_try(check(call.at(input, index)));
        auto child = Reader{{call, path.with_index(index)}, element};
        ++index;
        auto value = rstd_try(child.read<T>());
        return Ok(Some(rstd::move(value)));
    }
    auto end() -> Fallible<empty> {
        if (ended || index != length)
            return Err(invariant("incomplete sequence"_str));
        ended = true;
        return Ok(empty{});
    }
};

struct MapReader : State {
    const Value &input;
    Value keys;
    usize length;
    usize index{};
    Option<String> pending{};
    bool ended{};

    template <class T> auto next_key() -> Fallible<Option<T>> {
        if (ended || pending)
            return Err(invariant("unexpected map key"_str));
        if (index == length)
            return Ok(None<T>());
        auto key = rstd_try(check(call.at(keys, index)));
        ++index;
        pending = Some(rstd_try(check(decode_native<String>(key))));
        auto child = Reader{{call, path.clone()}, key};
        auto value = rstd_try(child.read<T>());
        return Ok(Some(rstd::move(value)));
    }
    template <class T> auto next_value() -> Fallible<T> {
        if (ended || !pending)
            return Err(invariant("unexpected map value"_str));
        auto name = pending.take().unwrap();
        auto field = rstd_try(check(call.get(input, JsString::from_utf8(name.as_str()))));
        auto child = Reader{{call, path.with_field(name.as_str())}, field};
        return child.read<T>();
    }
    auto ignore_value() -> Fallible<empty> {
        if (ended || !pending)
            return Err(invariant("unexpected map value"_str));
        pending = None();
        return Ok(empty{});
    }
    auto end() -> Fallible<empty> {
        if (ended || pending || index != length)
            return Err(invariant("incomplete map"_str));
        ended = true;
        return Ok(empty{});
    }
};

struct EnumReader : State {
    const Value &input;
    String name;
    bool consumed{};

    auto variant() const -> ref<str> { return name.as_str(); }
    auto unit() -> Fallible<empty> {
        if (consumed)
            return Err(invariant("enum already consumed"_str));
        consumed = true;
        if (!input.is_String())
            return Err(invalid_value("expected a string variant"_str));
        return Ok(empty{});
    }
    template <class T> auto value() -> Fallible<T> {
        if (consumed)
            return Err(invariant("enum already consumed"_str));
        consumed = true;
        if (!input.is_Object())
            return Err(invalid_value("expected a variant payload"_str));
        auto data = rstd_try(check(call.get(input, JsString::from_utf8("value"_str))));
        auto child = Reader{{call, path.with_field("value"_str)}, data};
        return child.read<T>();
    }
};

auto Reader::begin_sequence() -> Fallible<SequenceReader> {
    return Ok(SequenceReader{{call, path.clone()}, input, rstd_try(check(call.length(input)))});
}
auto Reader::begin_map() -> Fallible<MapReader> {
    rstd_try(check(call.record(input)));
    auto keys = rstd_try(check(call.keys(input)));
    auto length = rstd_try(check(call.length(keys)));
    return Ok(MapReader{{call, path.clone()}, input, rstd::move(keys), length});
}
auto Reader::begin_enum() -> Fallible<EnumReader> {
    if (input.is_String())
        return Ok(EnumReader{{call, path.clone()}, input, rstd_try(deserialize_string())});
    auto fields = rstd_try(begin_map());
    if (fields.length != usize(2))
        return Err(invalid_value("expected a variant tag and value"_str));
    bool tag{}, payload{};
    while (auto key = rstd_try(fields.next_key<String>())) {
        if (key->as_str() == "tag"_str)
            tag = true;
        if (key->as_str() == "value"_str)
            payload = true;
        rstd_try(fields.ignore_value());
    }
    if (!tag || !payload)
        return Err(invalid_value("expected a variant tag and value"_str));
    auto raw = rstd_try(check(call.get(input, JsString::from_utf8("tag"_str))));
    auto name = rstd_try(check(decode_native<String>(raw)));
    return Ok(EnumReader{{call, path.clone()}, input, rstd::move(name)});
}

static_assert(rstd::serde::Serializer<Writer>);
static_assert(rstd::serde::Deserializer<Reader>);
} // namespace vecjs::host::serde_detail

namespace vecjs::host {
template <> struct NativeCodec<Serde> {
    NativeCall &call;
    String message{};

    template <class T> auto convert(serde_detail::Fallible<T> value) -> Converted<T> {
        if (value.is_err()) {
            message = rstd::format("{}", value.unwrap_err());
            return Err(message.as_str());
        }
        return Ok(value.unwrap());
    }
    template <class T> auto decode(const Value &input) -> Converted<T> {
        auto reader = serde_detail::Reader{{call, {}}, input};
        return convert(reader.read<T>());
    }
    template <class T> auto encode(const T &value) -> Converted<Value> {
        auto writer = serde_detail::Writer{{call, {}}};
        return convert(writer.write(value));
    }
};
} // namespace vecjs::host
