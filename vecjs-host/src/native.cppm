export module vecjs.host:native;

import vecjs;
import :modules.loader;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::host {
template <class T>
concept NativeScalar = rstd::mtp::same_as<T, i32> || rstd::mtp::same_as<T, bool> ||
                       rstd::mtp::same_as<T, String>;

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

class NativeFunction {
  public:
    using Invoke = auto (*)(slice<Value>) -> Result<Value, ref<str>>;

  private:
    ref<str> name_;
    unsigned arity_;
    Invoke entry_;

    constexpr NativeFunction(ref<str> name, unsigned arity, Invoke entry)
        : name_(name), arity_(arity), entry_(entry) {}

    static auto encode(i32 value) -> Value { return Value::Number(double(value.to_primitive())); }
    static auto encode(bool value) -> Value { return Value::Boolean(value); }
    static auto encode(String value) -> Value { return Value::String(JsString::from_utf8(value.as_str())); }

    template <auto Fn, class R, class... A>
    static auto call(slice<Value> args, R (*)(A...), auto &&...values) -> Result<Value, ref<str>> {
        constexpr auto index = sizeof...(values);
        if constexpr (index < sizeof...(A)) {
            using T = rstd::mtp::pack_element_t<index, A...>;
            auto next = decode_native<T>(args[usize(index)]);
            if (next.is_err())
                return Err(next.unwrap_err());
            return call<Fn>(args, Fn, rstd::move(values)..., next.unwrap());
        } else if constexpr (rstd::mtp::same_as<R, void>) {
            Fn(rstd::move(values)...);
            return Ok(Value{});
        } else {
            return Ok(encode(Fn(rstd::move(values)...)));
        }
    }

    template <auto Fn, class R, class... A>
    static constexpr auto bind(ref<str> name, R (*)(A...)) -> NativeFunction {
        static_assert(Fn != nullptr && (NativeScalar<A> && ...) &&
                          (NativeScalar<R> || rstd::mtp::same_as<R, void>),
                      "expected bool, i32 or String by value, or a void result");
        return {name, sizeof...(A), [](slice<Value> args) -> Result<Value, ref<str>> {
            if (args.len() != usize(sizeof...(A)))
                return Err("wrong native argument count"_str);
            return call<Fn>(args, Fn);
        }};
    }

  public:
    template <auto Fn>
    static constexpr auto typed(ref<str> name) -> NativeFunction {
        return bind<Fn>(name, Fn);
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
                auto result = invoke(args);
                if (result.is_err())
                    return Ok(context->type_error(result.unwrap_err()));
                return Ok(Completion::normal(result.unwrap()));
            };
        });
    }
};
}
