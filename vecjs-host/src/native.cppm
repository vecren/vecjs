module;
#include <rstd/macro.hpp>

export module vecjs.host:native;

import vecjs;
import :modules.loader;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::host {
template <class T>
concept NativeScalar = rstd::mtp::same_as<T, i32> || rstd::mtp::same_as<T, u32> ||
                       rstd::mtp::same_as<T, bool> || rstd::mtp::same_as<T, String>;

template <NativeScalar T>
auto decode_native(const Value &value) -> Result<T, ref<str>> {
    if constexpr (rstd::mtp::same_as<T, i32>) {
        if (value.is_Number()) {
            const auto number = value.as_Number().value;
            if (number >= -2147483648. && number <= 2147483647. &&
                double(rstd::int32_t(number)) == number)
                return Ok(i32(rstd::int32_t(number)));
        }
        return Err("expected a signed 32-bit integer"_str);
    } else if constexpr (rstd::mtp::same_as<T, u32>) {
        if (value.is_Number()) {
            const auto number = value.as_Number().value;
            if (number >= 0. && number <= 4294967295. && double(rstd::uint32_t(number)) == number)
                return Ok(u32(rstd::uint32_t(number)));
        }
        return Err("expected an unsigned 32-bit integer"_str);
    } else if constexpr (rstd::mtp::same_as<T, String>) {
        if (!value.is_String() || !value.as_String().value.is_well_formed())
            return Err("expected a well-formed string"_str);
        return Ok(value.as_String().value.to_utf8_lossy());
    } else {
        if (!value.is_Boolean())
            return Err("expected a boolean"_str);
        return Ok(value.as_Boolean().value);
    }
}

template <rstd::size_t N>
struct NativeName {
    char bytes[N];
    constexpr NativeName(const char (&name)[N]) {
        for (rstd::size_t i = 0; i < N; ++i)
            bytes[i] = name[i];
    }
    auto text() const -> ref<str> {
        return ref<str>::from_raw_parts_unchecked(reinterpret_cast<const rstd::byte *>(bytes), usize(N - 1));
    }
};

template <auto Pointer, NativeName Name> struct NativeMember;
template <class O, class T, T O::*Pointer, NativeName Name>
struct NativeMember<Pointer, Name> {
    using Type = T;
    static constexpr auto pointer = Pointer;
    static constexpr auto name = Name;
};
template <class... Fields> struct NativeRecord {};

template <auto Variant, NativeName Name>
struct NativeCase {
    static constexpr auto value = Variant;
    static constexpr auto name = Name;
};
template <class... Cases> struct NativeEnum {};
}

namespace vecjs::host {
template <class T> using Converted = Result<T, ref<str>>;
using HostResult = Result<Completion, Diagnostic>;

struct Scalars {
    template <NativeScalar T>
    auto decode(const Value &value) -> Converted<T> { return decode_native<T>(value); }
    template <NativeScalar T>
    auto encode(const T &value) -> Converted<Value> {
        if constexpr (rstd::mtp::same_as<T, bool>)
            return Ok(Value::Boolean(value));
        else if constexpr (rstd::mtp::same_as<T, String>)
            return Ok(Value::String(JsString::from_utf8(value.as_str())));
        else
            return Ok(Value::Number(double(value.to_primitive())));
    }
};

class NativeCall {
    HostContext host_;
    Option<HostResult> failure_;
    static constexpr unsigned node_limit_ = 100000;
    static constexpr unsigned depth_limit_ = 32;
    unsigned depth_{};
    unsigned remaining_{node_limit_};
    ObjectId ancestors_[depth_limit_];

    // HostServices retains the returned values for the lifetime of the call.
    auto checked(HostResult result) -> Converted<Value> {
        if (result.is_err() || result->abrupt()) {
            failure_ = Some(rstd::move(result));
            return Err("JavaScript operation failed"_str);
        }
        return Ok(rstd::move(result.unwrap()).take_value());
    }

  public:
    explicit NativeCall(HostContext host) : host_(host) {}
    auto finish(Converted<Value> result) -> HostResult {
        if (failure_.is_some()) return failure_.take().unwrap();
        if (result.is_err()) return Ok(host_->type_error(result.unwrap_err()));
        return Ok(Completion::normal(result.unwrap()));
    }

    struct Limits {
        unsigned depth;
        bool per_value;
    };
    class Frame {
        NativeCall &call_;
        ref<str> error_;
      public:
        explicit Frame(NativeCall &call, const Value &input = {}, Limits limits = {depth_limit_, false})
            : call_(call) {
            if (limits.per_value && !call.depth_) call.remaining_ = node_limit_;
            if (call.depth_ >= limits.depth || call.depth_ == depth_limit_ || !call.remaining_) {
                error_ = "native conversion limit exceeded"_str;
                return;
            }
            if (input.is_Object()) {
                for (unsigned i = 0; i < call.depth_; ++i) {
                    if (call.ancestors_[i] == input.as_Object().id) {
                        error_ = "cyclic input to native function"_str;
                        return;
                    }
                }
            }
            --call.remaining_;
            call.ancestors_[call.depth_++] = input.is_Object() ? input.as_Object().id : ObjectId{};
        }
        Frame(const Frame &) = delete;
        ~Frame() { if (error_.is_empty()) --call_.depth_; }
        auto error() const -> ref<str> { return error_; }
    };

    auto object() -> Converted<Value> { return checked(host_->make_object()); }
    auto array() -> Converted<Value> { return checked(host_->make_array()); }
    auto keys(const Value &target) -> Converted<Value> { return checked(host_->object_keys(target)); }
    auto get(const Value &target, JsString key) -> Converted<Value> {
        return checked(host_->get(target, rstd::move(key)));
    }
    auto at(const Value &target, usize index) -> Converted<Value> {
        return get(target, number::to_string(double(index.to_primitive())));
    }
    auto define(const Value &target, JsString key, Value value) -> Converted<empty> {
        auto result = rstd_try(checked(host_->define(target, rstd::move(key),
            {.value = Some(rstd::move(value)), .writable = Some(true), .getter = None(), .setter = None(),
             .enumerable = Some(true), .configurable = Some(true)})));
        if (!result.is_Boolean() || !result.as_Boolean().value)
            return Err("cannot create native result property"_str);
        return Ok(empty{});
    }
    auto record(const Value &value) -> Converted<empty> {
        if (!value.is_Object() || rstd_try(checked(host_->is_array(value))).as_Boolean().value)
            return Err("expected an object"_str);
        return Ok(empty{});
    }
    auto length(const Value &value) -> Converted<usize> {
        if (!rstd_try(checked(host_->is_array(value))).as_Boolean().value)
            return Err("expected an array"_str);
        auto size = rstd_try(get(value, JsString::from_utf8("length"_str)));
        auto count = rstd_try(decode_native<u32>(size)).to_primitive();
        if (count > remaining_) return Err("native array exceeds conversion limit"_str);
        return Ok(usize(count));
    }
};

template <class Policy>
struct NativeCodec {
    NativeCall &call;

    template <class T>
    auto decode(const Value &input) -> Converted<T> {
        NativeCall::Frame frame(call, input);
        if (!frame.error().is_empty()) return Err(frame.error());
        return read(input, static_cast<T *>(nullptr));
    }
    template <class T>
    auto encode(const T &value) -> Converted<Value> {
        NativeCall::Frame frame(call);
        if (!frame.error().is_empty()) return Err(frame.error());
        return write(value);
    }

    template <class T>
    auto read(const Value &input, Option<T> *) -> Converted<Option<T>> {
        if (input.is_Null()) return Ok(None<T>());
        auto item = rstd_try(read(input, static_cast<T *>(nullptr)));
        return Ok(Some(rstd::move(item)));
    }
    template <class T>
    auto read(const Value &input, Vec<T> *) -> Converted<Vec<T>> {
        auto length = rstd_try(call.length(input));
        auto values = Vec<T>::with_capacity(length);
        for (usize i{}; i < length; ++i) {
            auto item = rstd_try(call.at(input, i));
            values.push(rstd_try(decode<T>(item)));
        }
        return Ok(rstd::move(values));
    }
    template <class T>
    auto read(const Value &input, T *) -> Converted<T> {
        if constexpr (NativeScalar<T>)
            return decode_native<T>(input);
        else
            return from<T>(input, Policy::describe(static_cast<T *>(nullptr)));
    }

    template <class T, class... Fields>
    auto from(const Value &input, NativeRecord<Fields...> record, auto &&...values) -> Converted<T> {
        constexpr auto index = sizeof...(values);
        if constexpr (!index) rstd_try(call.record(input));
        if constexpr (index == sizeof...(Fields)) {
            return Ok(T{rstd::move(values)...});
        } else {
            using Field = rstd::mtp::pack_element_t<index, Fields...>;
            auto property = rstd_try(call.get(input, JsString::from_utf8(Field::name.text())));
            auto value = rstd_try(decode<typename Field::Type>(property));
            return from<T>(input, record, rstd::move(values)..., rstd::move(value));
        }
    }
    template <class T, class... Cases>
    auto from(const Value &input, NativeEnum<Cases...>) -> Converted<T> {
        auto name = rstd_try(decode_native<String>(input));
        Option<T> result;
        auto match = [&]<class Case>() {
            if (name.as_str() == Case::name.text()) result = Some(T(Case::value));
        };
        (match.template operator()<Cases>(), ...);
        if (!result) return Err("unknown native enum variant"_str);
        return Ok(result.unwrap());
    }

    template <class T>
    auto write(const Option<T> &value) -> Converted<Value> {
        if (!value) return Ok(Value::Null());
        return write(*value);
    }
    template <class T>
    auto write(const Vec<T> &items) -> Converted<Value> {
        auto result = rstd_try(call.array());
        usize index{};
        for (const auto &item : items) {
            auto value = rstd_try(encode(item));
            rstd_try(call.define(result, number::to_string(double(index.to_primitive())), rstd::move(value)));
            ++index;
        }
        return Ok(rstd::move(result));
    }
    template <class T>
    auto write(const T &value) -> Converted<Value> {
        if constexpr (NativeScalar<T>)
            return Scalars{}.encode(value);
        else
            return into(value, Policy::describe(static_cast<T *>(nullptr)));
    }
    template <class T, class... Fields>
    auto into(const T &value, NativeRecord<Fields...>) -> Converted<Value> {
        auto result = rstd_try(call.object());
        auto set = [&]<class Field>() -> Converted<empty> {
            auto child = rstd_try(encode(value.*Field::pointer));
            return call.define(result, JsString::from_utf8(Field::name.text()), rstd::move(child));
        };
        auto status = Converted<empty>(Ok(empty{}));
        if (!((status = set.template operator()<Fields>()).is_ok() && ...))
            return Err(status.unwrap_err());
        return Ok(rstd::move(result));
    }
    template <class T, class... Cases>
    auto into(const T &value, NativeEnum<Cases...>) -> Converted<Value> {
        Option<Value> result;
        auto match = [&]<class Case>() {
            if (value == Case::value)
                result = Some(Value::String(JsString::from_utf8(Case::name.text())));
        };
        (match.template operator()<Cases>(), ...);
        if (!result) return Err("unknown native enum variant"_str);
        return Ok(result.unwrap());
    }
};
}

export namespace vecjs::host {
class NativeFunction {
  public:
    using Invoke = auto (*)(HostContext, slice<Value>) -> Result<Completion, Diagnostic>;

  private:
    ref<str> name_;
    unsigned arity_;
    Invoke entry_;

    constexpr NativeFunction(ref<str> name, unsigned arity, Invoke entry)
        : name_(name), arity_(arity), entry_(entry) {}

    template <auto Fn, class Codec, class R, class... A>
    static auto call(Codec &codec, slice<Value> args, R (*)(A...), auto &&...values) -> Converted<Value> {
        constexpr auto index = sizeof...(values);
        if constexpr (index < sizeof...(A)) {
            using T = rstd::mtp::pack_element_t<index, A...>;
            auto next = rstd_try(codec.template decode<T>(args[usize(index)]));
            return call<Fn>(codec, args, Fn, rstd::move(values)..., rstd::move(next));
        } else if constexpr (rstd::mtp::same_as<R, void>) {
            Fn(rstd::move(values)...);
            return Ok(Value{});
        } else {
            return codec.encode(Fn(rstd::move(values)...));
        }
    }

    template <auto Fn, class Types, class R, class... A>
    static constexpr auto bind(ref<str> name, R (*)(A...)) -> NativeFunction {
        static_assert(Fn != nullptr && (!__is_reference(A) && ...) && !__is_reference(R),
                      "native functions require by-value parameters and results");
        return {name, sizeof...(A), [](HostContext context, slice<Value> args) -> HostResult {
            if (args.len() != usize(sizeof...(A)))
                return Ok(context->type_error("wrong native argument count"_str));
            if constexpr (rstd::mtp::same_as<Types, void> && (NativeScalar<A> && ...) &&
                          (NativeScalar<R> || rstd::mtp::same_as<R, void>)) {
                Scalars codec;
                auto result = call<Fn>(codec, args, Fn);
                if (result.is_err()) return Ok(context->type_error(result.unwrap_err()));
                return Ok(Completion::normal(result.unwrap()));
            } else {
                NativeCall state(context);
                NativeCodec<Types> codec{state};
                return state.finish(call<Fn>(codec, args, Fn));
            }
        }};
    }

  public:
    template <auto Fn, class Types = void>
    static constexpr auto typed(ref<str> name) -> NativeFunction {
        return bind<Fn, Types>(name, Fn);
    }

    constexpr auto name() const -> ref<str> { return name_; }
    constexpr auto arity() const -> unsigned { return arity_; }
    constexpr auto entry() const -> Invoke { return entry_; }
};

struct NativeModule {
    ref<str> name;
    slice<NativeFunction> functions{};

    auto install_with(Runtime &runtime, FileModuleLoader &loader, Vec<HostModuleExport> exports,
                      auto bind) const -> Result<ModuleId, Diagnostic> {
        for (const auto &function : functions) {
            if (function.name().is_empty())
                return Err(Diagnostic{DiagnosticKind::HostError, {}, "invalid native function"_str});
            auto value = runtime.make_host_function(function.name(), function.arity(), bind(function.entry()));
            if (value.is_err())
                return Err(Diagnostic{DiagnosticKind::HostError, {}, "cannot bind JS function"_str});
            exports.push({JsString::from_utf8(function.name()), value.unwrap()});
        }
        return loader.register_builtin(JsString::from_utf8(name), rstd::move(exports));
    }

    auto install(Runtime &runtime, FileModuleLoader &loader) const -> Result<ModuleId, Diagnostic> {
        return install_with(runtime, loader, Vec<HostModuleExport>::with_capacity(functions.len()),
                            [](NativeFunction::Invoke invoke) {
            return [invoke](HostContext context, Value, slice<Value> args,
                            slice<Value>) -> Result<Completion, Diagnostic> {
                return invoke(context, args);
            };
        });
    }
};
}
