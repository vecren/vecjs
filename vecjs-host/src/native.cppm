module;
#include <rstd/macro.hpp>

export module vecjs.host:native;

import vecjs;
export import bindgento.values;
import :modules.loader;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::host {
using bindgento::values::NativeCase;
using bindgento::values::NativeConversion;
using bindgento::values::NativeEnum;
using bindgento::values::NativeMember;
using bindgento::values::NativeName;
using bindgento::values::NativeRecord;
using bindgento::values::NativeScalar;

template <NativeScalar T> auto decode_native(const Value &value) -> Result<T, ref<str>> {
    if constexpr (rstd::mtp::same_as<T, String>) {
        if (!value.is_String() || !value.as_String().value.is_well_formed())
            return Err("expected a well-formed string"_str);
        return Ok(value.as_String().value.to_utf8_lossy());
    } else if constexpr (rstd::mtp::same_as<T, bool>) {
        if (!value.is_Boolean())
            return Err("expected a boolean"_str);
        return Ok(value.as_Boolean().value);
    } else {
        if (!value.is_Number())
            return Err("expected a number"_str);
        return bindgento::values::decode_number<T>(value.as_Number().value);
    }
}
} // namespace vecjs::host

namespace vecjs::host {
using bindgento::values::Converted;
using HostResult = Result<Completion, Diagnostic>;

struct Scalars {
    template <NativeScalar T> auto decode(const Value &value) -> Converted<T> {
        return decode_native<T>(value);
    }
    template <NativeScalar T> auto encode(const T &value) -> Converted<Value> {
        if constexpr (rstd::mtp::same_as<T, bool>)
            return Ok(Value::Boolean(value));
        else if constexpr (rstd::mtp::same_as<T, String>)
            return Ok(Value::String(JsString::from_utf8(value.as_str())));
        else
            return Ok(Value::Number(rstd_try(bindgento::values::encode_number(value))));
    }
};

struct NativeValues {
    using Value = vecjs::Value;
    static auto object_value(const Value &value) -> bool { return value.is_Object(); }
    static auto same(const Value &a, const Value &b) -> bool {
        return a.as_Object().id == b.as_Object().id;
    }
    static auto is_null(const Value &value) -> bool { return value.is_Null(); }
    static auto null() -> Value { return Value::Null(); }
    static auto text(ref<str> name) -> Value { return Value::String(JsString::from_utf8(name)); }
    template <NativeScalar T> static auto scalar(const Value &input) -> Converted<T> {
        return decode_native<T>(input);
    }
    template <NativeScalar T> static auto put_scalar(const T &input) -> Converted<Value> {
        return Scalars{}.encode(input);
    }
};

class NativeCall : public NativeValues, public bindgento::values::Traversal<NativeValues> {
    HostContext host_;
    Option<HostResult> failure_;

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
        if (failure_.is_some())
            return failure_.take().unwrap();
        if (result.is_err())
            return Ok(host_->type_error(result.unwrap_err()));
        return Ok(Completion::normal(result.unwrap()));
    }

    auto property(const Value &value, ref<str> key) -> Converted<Value> {
        return get(value, JsString::from_utf8(key));
    }
    auto append(const Value &target, usize index, Value item) -> Converted<empty> {
        return define(target, number::to_string(double(index.to_primitive())), rstd::move(item));
    }
    auto set(const Value &target, ref<str> key, Value item) -> Converted<empty> {
        return define(target, JsString::from_utf8(key), rstd::move(item));
    }
    auto object() -> Converted<Value> { return checked(host_->make_object()); }
    auto array() -> Converted<Value> { return checked(host_->make_array()); }
    auto keys(const Value &target) -> Converted<Value> {
        return checked(host_->object_keys(target));
    }
    auto get(const Value &target, JsString key) -> Converted<Value> {
        return checked(host_->get(target, rstd::move(key)));
    }
    auto at(const Value &target, usize index) -> Converted<Value> {
        return get(target, number::to_string(double(index.to_primitive())));
    }
    auto define(const Value &target, JsString key, Value value) -> Converted<empty> {
        auto result = rstd_try(checked(host_->define(target, rstd::move(key),
                                                     {.value = Some(rstd::move(value)),
                                                      .writable = Some(true),
                                                      .getter = None(),
                                                      .setter = None(),
                                                      .enumerable = Some(true),
                                                      .configurable = Some(true)})));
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
        return checked_length(count);
    }
};

template <class Policy> struct NativeCodec : bindgento::values::Codec<Policy, NativeCall> {
    using bindgento::values::Codec<Policy, NativeCall>::Codec;
};
} // namespace vecjs::host

export namespace vecjs::host {
template <class T, class Policy>
auto decode_native(Runtime &runtime, const Value &input, ref<str> path = {}) -> Result<T, String> {
    Option<T> value;
    String error;
    auto result = runtime.with_host_context([&](HostContext context) -> HostResult {
        rstd_try(context->retain(input));
        NativeCall state(context);
        NativeCodec<Policy> codec{state, path};
        auto item = codec.template decode<T>(input);
        if (item.is_err()) {
            error = String::make(item.unwrap_err());
            return state.finish(Ok(Value{}));
        }
        value = Some(item.unwrap());
        return Ok(Completion::normal(Value{}));
    });
    if (result.is_err())
        return Err(String::make(result.unwrap_err().message));
    if (result->completion().abrupt()) {
        auto thrown = *result->completion().value();
        if (thrown.is_Object()) {
            auto message = runtime.heap().own_data_property(thrown.as_Object().id,
                                                            JsString::from_utf8("message"_str));
            if (message.is_ok() && *message)
                thrown = (*message)->value;
        }
        if (thrown.is_String())
            return Err(thrown.as_String().value.to_utf8_lossy());
        return Err(rstd::format("{}: property access threw", path));
    }
    if (!value)
        return Err(rstd::move(error));
    return Ok(value.unwrap());
}

class NativeFunction {
  public:
    using Invoke = auto (*)(HostContext, slice<Value>) -> Result<Completion, Diagnostic>;

  private:
    ref<str> name_;
    unsigned arity_;
    Invoke entry_;

    constexpr NativeFunction(ref<str> name, unsigned arity, Invoke entry)
        : name_(name), arity_(arity), entry_(entry) {}

    template <auto Fn, class Types, class R, class... A>
    static constexpr auto bind(ref<str> name, R (*)(A...)) -> NativeFunction {
        static_assert(Fn != nullptr && (!__is_reference(A) && ...) && !__is_reference(R),
                      "native functions require by-value parameters and results");
        return {name, sizeof...(A), [](HostContext context, slice<Value> args) -> HostResult {
                    if (args.len() != usize(sizeof...(A)))
                        return Ok(context->type_error("wrong native argument count"_str));
                    auto parameter = [&](unsigned i) -> const Value & { return args[usize(i)]; };
                    if constexpr (rstd::mtp::same_as<Types, void> && (NativeScalar<A> && ...) &&
                                  (NativeScalar<R> || rstd::mtp::same_as<R, void>)) {
                        Scalars codec;
                        auto result = bindgento::values::invoke<Fn, Value>(codec, Fn, parameter);
                        if (result.is_err())
                            return Ok(context->type_error(result.unwrap_err()));
                        return Ok(Completion::normal(result.unwrap()));
                    } else {
                        NativeCall state(context);
                        NativeCodec<Types> codec{state};
                        return state.finish(
                            bindgento::values::invoke<Fn, Value>(codec, Fn, parameter));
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
                return Err(
                    Diagnostic{DiagnosticKind::HostError, {}, "invalid native function"_str});
            auto value = runtime.make_host_function(function.name(), function.arity(),
                                                    bind(function.entry()));
            if (value.is_err())
                return Err(
                    Diagnostic{DiagnosticKind::HostError, {}, "cannot bind JS function"_str});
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
} // namespace vecjs::host
