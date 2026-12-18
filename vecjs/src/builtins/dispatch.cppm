module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:builtins.dispatch;
export import :builtins.common;
export import :execution.interpreter.request;
import :builtins.array.core;
export import :builtins.array.from_async;
import :builtins.global.numeric;
import :builtins.global.uri;
import :builtins.json;
import :builtins.array.buffer;
import :builtins.array.shared;
import :builtins.array.atomics;
import :builtins.array.data_view;
import :builtins.array.typed;
import :builtins.bigint;
import :builtins.date;
import :builtins.temporal;
import :builtins.string;
import :builtins.math;
import :builtins.object.core;
import :builtins.object.legacy;
import :builtins.collection.map;
import :builtins.collection.set;
import :builtins.collection.weak;
import :builtins.collection.weak_ref;
import :builtins.collection.finalization;
import :builtins.symbol;
import :execution.object.descriptor;
import :execution.object.list;
import :builtins.object.reflect;
import :builtins.object.proxy;
import :builtins.regexp;
import :builtins.array.iterator.core;
export import :builtins.promise;
export import :builtins.array.iterator.async;
import :builtins.error;
export import :builtins.resource;
export import :builtins.intl_collator;
export import :builtins.intl_date;
export import :builtins.shadow_realm;
import :builtins.intl;
import :builtins.intl_number;
import :builtins.intl_plural;
import :builtins.intl_display;
import :builtins.intl_duration;
import :builtins.intl_list;
import :builtins.intl_segmenter;
import :builtins.intl_relative;
import :core.value.number;
import :core.unicode.query;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins {
inline auto native_source_name(const JsString &name) -> bool {
    usize index{};
    if (name.length() > usize(4)) {
        auto prefix = name.substring(usize(), usize(4));
        if (prefix == text("get "_str) || prefix == text("set "_str))
            index = usize(4);
    }
    if (index < name.length() && name.at(index) == u16('[')) {
        auto property = name.substring(index, name.length());
        for (unsigned i = 0; i < static_cast<unsigned>(WellKnownSymbol::Count); ++i) {
            auto symbol = text(symbol_name(static_cast<WellKnownSymbol>(i)));
            if (property == text("[Symbol."_str).concat(symbol).concat(text("]"_str)))
                return true;
        }
        return false;
    }
    if (index == name.length() || !unicode::identifier_start(name.code_point_at(index)))
        return false;
    while (index < name.length()) {
        auto point = name.code_point_at(index);
        if (!unicode::identifier_continue(point))
            return false;
        index += usize(point > 0xffff ? 2 : 1);
    }
    return true;
}

inline auto numeric_builtin(NativeFunction function) -> Option<NumericBuiltin> {
    return math::handles(function) ? math::numeric_builtin(function) : None<NumericBuiltin>();
}

template <class Context>
auto invoke_numeric(Context &context, const NumericBuiltin &function, slice<Value> arguments,
                    Span span) -> Result<Completion, Diagnostic> {
    return math::invoke_numeric(context, function, arguments, span);
}

inline auto accepts_primitive_constructor(NativeFunction function, const Value *first,
                                          bool constructing) -> bool {
    if (!first || function == NativeFunction::Boolean)
        return true;
    return !first->is_Object() &&
           (!first->is_Symbol() || (function == NativeFunction::String && !constructing));
}

inline void write_primitive_constructor(Value &result, NativeFunction function,
                                        const Value *first) {
    if (function == NativeFunction::Boolean) {
        result.replace_Boolean(first && first->to_boolean());
    } else if (function == NativeFunction::Number) {
        result.replace_Number(!first               ? 0.0
                              : first->is_BigInt() ? first->as_BigInt().value.to_double()
                                                   : coercion::primitive_number(*first));
    } else if (!first) {
        result.replace_String(JsString{});
    } else {
        result.replace_String(first->is_Symbol() ? first->as_Symbol().value.descriptive_string()
                                                 : coercion::primitive_string(*first));
    }
}

inline auto primitive_constructor_value(NativeFunction function, const Value *first) -> Value {
    Value result;
    write_primitive_constructor(result, function, first);
    return result;
}

// Only non-reentrant operations can consume a borrowed argument and receiver.
template <class Enter>
[[gnu::always_inline]] auto try_unary_into(Value &result, NativeFunction function,
                                           const Value &receiver, const Value &input, bool append,
                                           Enter &&enter, bool *malformed) -> bool {
    if (append && function != NativeFunction::StringSubstring)
        return false;
    switch (function) {
    case NativeFunction::Number:
    case NativeFunction::String:
    case NativeFunction::Boolean:
        if (!accepts_primitive_constructor(function, &input, false))
            return false;
        return enter(0, [&] { write_primitive_constructor(result, function, &input); });
    case NativeFunction::StringSubstring:
        if (!receiver.is_String() || !input.is_Number())
            return false;
        return enter(0, [&] {
            const auto &value = receiver.as_String().value;
            string::with_substring(
                value, input.as_Number().value, number::infinity(), [&](usize start, usize finish) {
                    if (append)
                        result.as_String().value.append_substring(value, start, finish);
                    else
                        result.replace_String(value.substring(start, finish));
                });
        });
    case NativeFunction::StringFromCharCode:
        if (!input.is_Number())
            return false;
        return enter(1, [&] {
            result.replace_String(string_factory::from_char_code(input.as_Number().value));
        });
    case NativeFunction::EncodeURI:
    case NativeFunction::EncodeURIComponent:
    case NativeFunction::DecodeURI:
    case NativeFunction::DecodeURIComponent:
        if (!malformed || !input.is_String())
            return false;
        return enter(
            0, [&] { *malformed = !uri::convert_into(result, function, input.as_String().value); });
    default:
        return false;
    }
}

// Matched signatures cannot invoke user code. The caller enters before executing the kernel.
template <class Enter, class Fallback, class Finish>
[[gnu::always_inline]]
auto invoke_primitive_into(Value &result, NativeFunction function, const Value &receiver,
                           slice<Value> args, Span span, Enter &&enter, Fallback &&fallback,
                           Finish finish) -> Result<decltype(finish()), Diagnostic> {
    const auto *first = args.is_empty() ? nullptr : &args[usize()];
    switch (function) {
    case NativeFunction::Boolean:
    case NativeFunction::Number:
    case NativeFunction::String:
        if (accepts_primitive_constructor(function, first, false))
            return enter([&] [[gnu::always_inline]] (auto &) {
                write_primitive_constructor(result, function, first);
                return Ok(finish());
            });
        break;
    case NativeFunction::StringFromCharCode:
        for (const auto &argument : args)
            if (!argument.is_Number())
                return fallback();
        return enter([&](auto &context) {
            return string_factory::with_char_codes(context, args, span, [&](JsString value) {
                result.replace_String(rstd::move(value));
                return finish();
            });
        });
    case NativeFunction::StringSubstring: {
        const auto *last = args.len() < usize(2) ? nullptr : &args[usize(1)];
        if (receiver.is_String() && (!first || first->is_Number() || first->is_Undefined()) &&
            (!last || last->is_Number() || last->is_Undefined())) {
            return enter([&] [[gnu::always_inline]] (auto &) {
                const auto &input = receiver.as_String().value;
                const auto start = first && first->is_Number() ? first->as_Number().value : 0;
                const auto end =
                    last && last->is_Number() ? last->as_Number().value : number::infinity();
                result.replace_String(string::substring(input, start, end));
                return Ok(finish());
            });
        }
        break;
    }
    case NativeFunction::EncodeURI:
    case NativeFunction::EncodeURIComponent:
    case NativeFunction::DecodeURI:
    case NativeFunction::DecodeURIComponent:
        if (first && first->is_String())
            return enter([&](auto &context) -> Result<decltype(finish()), Diagnostic> {
                if (!uri::convert_into(result, function, first->as_String().value))
                    return Ok(uri::malformed(context));
                return Ok(finish());
            });
        break;
    default:
        break;
    }
    return fallback();
}

template <class Enter, class Fallback, class Finish>
auto invoke_primitive(NativeFunction function, const Value &receiver, slice<Value> args, Span span,
                      Enter &&enter, Fallback &&fallback, Finish finish)
    -> Result<decltype(finish(Value{})), Diagnostic> {
    Value result;
    return invoke_primitive_into(result, function, receiver, args, span, enter, fallback,
                                 [&] { return finish(rstd::move(result)); });
}

template <class Enter, class Fallback>
auto invoke_primitive(NativeFunction function, const Value &receiver, slice<Value> args, Span span,
                      Enter &&enter, Fallback &&fallback) -> Result<ValueResult, Diagnostic> {
    return invoke_primitive(function, receiver, args, span, enter, fallback, ValueResult::normal);
}

template <class Context>
auto to_object(Context &context, Value value, Span) -> Result<Completion, Diagnostic> {
    if (value.is_Object())
        return normal(value);
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    switch (value.tag()) {
    case Value::Tag::Boolean:
        return normal(
            heap.make_boolean(value.as_Boolean().value, Some(intrinsics.boolean_prototype))
                .unwrap()
                .value());
    case Value::Tag::Number:
        return normal(heap.make_number(value.as_Number().value, Some(intrinsics.number_prototype))
                          .unwrap()
                          .value());
    case Value::Tag::BigInt:
        return normal(heap.make_bigint(value.as_BigInt().value, Some(intrinsics.bigint_prototype))
                          .unwrap()
                          .value());
    case Value::Tag::Symbol:
        return normal(heap.make_symbol(value.as_Symbol().value, Some(intrinsics.symbol_prototype))
                          .unwrap()
                          .value());
    case Value::Tag::String:
        return normal(heap.make_string(value.as_String().value, Some(intrinsics.string_prototype))
                          .unwrap()
                          .value());
    default:
        return Ok(context.type_error("cannot convert null or undefined to object"_str));
    }
}
template <class Context>
auto primitive_receiver(Context &context, Value receiver, Value::Tag type)
    -> Result<Completion, Diagnostic> {
    if (receiver.tag() == type)
        return normal(receiver);
    if (receiver.is_Object()) {
        auto value = context.heap().primitive_value(receiver.as_Object().id).unwrap();
        if (value.is_some() && value->tag() == type)
            return normal(*value);
    }
    return Ok(context.type_error("incompatible primitive receiver"_str));
}
template <class Context>
auto define_properties(Context &context, Value object, Value properties, Span span)
    -> Result<Completion, Diagnostic> {
    auto converted = rstd_try(context.to_object(properties, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    properties = *converted.value();
    auto properties_root = context.heap().root(properties).unwrap();
    auto object_root = context.heap().root(object).unwrap();
    struct Pending {
        PropertyKey key;
        PropertyDescriptor descriptor;
        Vec<Root> roots;
    };
    Vec<Pending> pending;
    auto queried_keys = rstd_try(context.own_keys(properties, span));
    if (queried_keys.is_Abrupt())
        return Ok(rstd::move(queried_keys.as_Abrupt().value));
    const auto &keys = queried_keys.as_Keys().values;
    for (const auto &key : keys) {
        auto queried_property = rstd_try(context.own_property(properties, key, span));
        if (queried_property.is_Abrupt())
            return Ok(rstd::move(queried_property.as_Abrupt().value));
        const auto &own = queried_property.as_Property().value;
        if (own.is_none() || !own->enumerable)
            continue;
        auto value = rstd_try(context.get(properties, key, span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto desc = rstd_try(descriptor(context, *value.value(), span));
        if (desc.is_Abrupt())
            return Ok(rstd::move(desc.as_Abrupt().value));
        pending.push(Pending{key, rstd::move(desc.as_Descriptor().value),
                             rstd::move(desc.as_Descriptor().roots)});
    }
    for (const auto &entry : pending) {
        auto result =
            rstd_try(define(context, object.as_Object().id, entry.key, entry.descriptor, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
    }
    return normal(object);
}
template <class Context>
auto object_to_string(Context &context, Value receiver, Span span)
    -> Result<Completion, Diagnostic> {
    if (receiver.is_Undefined())
        return normal(Value::String(text("[object Undefined]"_str)));
    if (receiver.is_Null())
        return normal(Value::String(text("[object Null]"_str)));
    auto object = rstd_try(context.to_object(receiver, span));
    if (object.abrupt())
        return Ok(rstd::move(object));
    auto source = context.heap().root(*object.value()).unwrap();
    auto array = rstd_try(context.is_array(source.value(), span));
    if (array.abrupt())
        return Ok(rstd::move(array));
    auto tag = array.value()->as_Boolean().value
                   ? text("Array"_str)
                   : text(context.heap().builtin_tag(source.value().as_Object().id).unwrap());
    auto custom = rstd_try(
        context.get(*object.value(),
                    PropertyKey(context.symbols().well_known(WellKnownSymbol::ToStringTag)), span));
    if (custom.abrupt())
        return Ok(rstd::move(custom));
    if (custom.value()->is_String())
        tag = custom.value()->as_String().value;
    return normal(Value::String(text("[object "_str).concat(tag).concat(text("]"_str))));
}
template <class Context>
auto prepare_forward_call(Context &context, NativeFunction function, Value receiver,
                          slice<Value> args, Span span) -> Result<CallPreparation, Diagnostic> {
    if (function == NativeFunction::ReflectApply)
        return reflect::prepare_apply(context, args, span);
    if (!context.is_callable(receiver))
        return Ok(CallPreparation::Abrupt(context.type_error("receiver is not callable"_str)));
    Vec<Value> forwarded;
    if (function == NativeFunction::Call) {
        for (usize i(1); i < args.len(); ++i)
            forwarded.push(Value(args[i]));
    } else {
        auto array = argument(args, 1);
        if (!array.is_Null() && !array.is_Undefined()) {
            auto list = rstd_try(array_like_list(context, array, span));
            if (list.is_Abrupt())
                return Ok(CallPreparation::Abrupt(rstd::move(list.as_Abrupt().value)));
            forwarded = rstd::move(list.as_List().values);
        }
    }
    return Ok(CallPreparation::Call(
        CallRequest{receiver, argument(args, 0), rstd::move(forwarded), span}));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value callee, Value receiver,
            slice<Value> args, Value new_target, Span span) -> Result<Completion, Diagnostic> {
    if (proxy::handles(function))
        return proxy::invoke(context, function, args, new_target);
    if (regexp::handles(function))
        return regexp::invoke(context, function, callee, receiver, args, new_target, span);
    if (array_buffer::handles(function))
        return array_buffer::invoke(context, function, receiver, args, new_target, span);
    if (shared_array_buffer::handles(function))
        return shared_array_buffer::invoke(context, function, receiver, args, new_target, span);
    if (atomics::handles(function))
        return atomics::invoke(context, function, args, span);
    if (data_view::handles(function))
        return data_view::invoke(context, function, receiver, args, new_target, span);
    if (typed_array::handles(function))
        return typed_array::invoke(context, function, receiver, args, new_target, span);
    if (function == NativeFunction::ArrayFromAsync)
        return array_from_async::invoke(context, receiver, args, span);
    if (async_iterator::handles(function))
        return async_iterator::invoke(context, function, receiver, args, span);
    if (function >= NativeFunction::IntlCollator && function <= NativeFunction::CollatorCompare)
        return intl_collator::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlNumberFormat &&
        function <= NativeFunction::NumberFormatRangeToParts)
        return intl_number::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlDateTimeFormat &&
        function <= NativeFunction::DateTimeFormatRangeToParts)
        return intl_date::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::ShadowRealm &&
        function <= NativeFunction::ShadowRealmImportValue)
        return shadow_realm::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlGetCanonicalLocales &&
        function <= NativeFunction::LocaleToString)
        return intl::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlPluralRules &&
        function <= NativeFunction::PluralRulesSelectRange)
        return intl_plural::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlDisplayNames && function <= NativeFunction::DisplayNamesOf)
        return intl_display::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlDurationFormat &&
        function <= NativeFunction::DurationFormatToParts)
        return intl_duration::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlSegmenter &&
        function <= NativeFunction::SegmentIteratorNext)
        return intl_segmenter::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlListFormat && function <= NativeFunction::ListFormatToParts)
        return intl_list::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::IntlRelativeTimeFormat &&
        function <= NativeFunction::RelativeTimeFormatToParts)
        return intl_relative::invoke(context, function, receiver, args, new_target, span);
    if (resource::handles(function))
        return resource::invoke(context, function, receiver, args, new_target, span);
    if (error::handles(function))
        return error::invoke(context, function, callee, receiver, args, new_target, span);
    if (promise::handles(function))
        return promise::invoke(context, function, receiver, args, new_target, span);
    if (iterator::handles(function))
        return iterator::invoke(context, function, callee, receiver, args, new_target, span);
    if (reflect::handles(function))
        return reflect::invoke(context, function, args, span);
    if (symbol::handles(function))
        return symbol::invoke(context, function, receiver, args, new_target, span);
    if (finalization::handles(function))
        return finalization::invoke(context, function, receiver, args, new_target, span);
    if (weak_ref::handles(function))
        return weak_ref::invoke(context, function, receiver, args, new_target, span);
    if (weak_collection::handles(function))
        return weak_collection::invoke(context, function, receiver, args, new_target, span);
    if (set::handles(function))
        return set::invoke(context, function, receiver, args, new_target, span);
    if (map::handles(function))
        return map::invoke(context, function, receiver, args, new_target, span);
    if (object_legacy::handles(function))
        return object_legacy::invoke(context, function, receiver, args, span);
    if (object::handles(function))
        return object::invoke(context, function, args, span);
    if (array_string::handles(function))
        return array_string::invoke(context, function, receiver, args, span);
    if (global_numeric::handles(function))
        return global_numeric::invoke(context, function, args, span);
    if (uri::handles(function))
        return uri::invoke(context, function, args, span);
    if (bigint::handles(function))
        return bigint::invoke(context, function, receiver, args, new_target, span);
    if (function >= NativeFunction::TemporalInstant &&
        function <= NativeFunction::DateToTemporalInstant)
        return temporal::invoke(context, function, receiver, args, new_target, span);
    if (date::handles(function))
        return date::invoke(context, function, receiver, args, new_target, span);
    if (array::handles(function))
        return array::invoke(context, function, receiver, args, span);
    if (array_factory::handles(function))
        return array_factory::invoke(context, function, receiver, args, span);
    if (array_transform::handles(function))
        return array_transform::invoke(context, function, receiver, args, span);
    if (array_flatten::handles(function))
        return array_flatten::invoke(context, function, receiver, args, span);
    if (array_copy::handles(function))
        return array_copy::invoke(context, function, receiver, args, span);
    if (array_mutation::handles(function))
        return array_mutation::invoke(context, function, receiver, args, span);
    if (string_factory::handles(function))
        return string_factory::invoke(context, function, args, span);
    if (string::handles(function))
        return string::invoke(context, function, receiver, args, span);
    if (math::handles(function))
        return math::invoke(context, function, args, span);
    if (json::handles(function))
        return json::invoke(context, function, args, span);
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto first = argument(args, 0), second = argument(args, 1);
    if (function == NativeFunction::Empty)
        return normal(Value{});
    if (function == NativeFunction::AbstractModuleSource)
        return Ok(context.type_error("AbstractModuleSource cannot be constructed"_str));
    if (function == NativeFunction::ModuleSourceTag)
        return normal(heap.module_source_tag(receiver));
    if (function == NativeFunction::ThrowTypeError)
        return Ok(context.type_error("restricted function property"_str));
    if (function == NativeFunction::Call || function == NativeFunction::Apply) {
        auto prepared = rstd_try(prepare_forward_call(context, function, receiver, args, span));
        if (prepared.is_Abrupt())
            return Ok(rstd::move(prepared.as_Abrupt().value));
        const auto &call = prepared.as_Call().value;
        return context.call(call.callee, call.receiver, call.arguments.as_slice(), call.span);
    }
    if (function == NativeFunction::Function || function == NativeFunction::GeneratorFunction ||
        function == NativeFunction::AsyncFunction ||
        function == NativeFunction::AsyncGeneratorFunction) {
        JsString parameters, body;
        for (usize i; i < args.len(); ++i) {
            auto value = rstd_try(coercion::to_string(context, args[i], span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            auto part = value.value()->as_String().value;
            if (i + usize(1) == args.len())
                body = part;
            else {
                if (i > usize())
                    parameters = parameters.concat(text(","_str));
                parameters = parameters.concat(part);
            }
        }
        return context.dynamic_function(
            rstd::move(parameters), rstd::move(body),
            new_target.is_Undefined() ? callee : new_target, span,
            function == NativeFunction::AsyncGeneratorFunction ? DynamicFunctionKind::AsyncGenerator
            : function == NativeFunction::AsyncFunction        ? DynamicFunctionKind::Async
            : function == NativeFunction::GeneratorFunction    ? DynamicFunctionKind::Generator
                                                               : DynamicFunctionKind::Ordinary);
    }
    if (function == NativeFunction::Bind) {
        if (!context.is_callable(receiver))
            return Ok(context.type_error("bind receiver is not callable"_str));
        Vec<Value> bound_args;
        for (usize i(1); i < args.len(); ++i)
            bound_args.push(Value(args[i]));
        auto prototype = rstd_try(context.get_prototype(receiver, span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        auto bound =
            heap.make_bound_function(receiver, first, bound_args.as_slice(),
                                     prototype.value()->is_Null()
                                         ? None()
                                         : Some(ObjectId(prototype.value()->as_Object().id)))
                .unwrap();
        return copy_name_and_length(context, bound.value(), receiver, "bound "_str,
                                    bound_args.len(), span);
    }
    if (function == NativeFunction::FunctionToString) {
        if (!context.is_callable(receiver))
            return Ok(context.type_error("toString receiver is not callable"_str));
        if (heap.proxy(receiver.as_Object().id).unwrap().is_some())
            return normal(Value::String(text("function () { [native code] }"_str)));
        auto target = heap.callable(receiver.as_Object().id).unwrap().unwrap();
        if (target.is_ECMAScript()) {
            const auto &code = target.as_ECMAScript().code;
            return normal(Value::String(code.script.source().slice(
                code.class_source.is_some() ? *code.class_source
                                            : code.script.function(code.function).span)));
        }
        auto name = target.is_Native() ? target.as_Native().initial_name
                    : target.is_Host() ? target.as_Host().code.name()
                                       : JsString{};
        if (!native_source_name(name))
            return normal(Value::String(text("function () { [native code] }"_str)));
        return normal(Value::String(
            text("function "_str).concat(name).concat(text("() { [native code] }"_str))));
    }
    if (function == NativeFunction::Object) {
        if (!new_target.is_Undefined() && !same_value(new_target, callee)) {
            auto proto = rstd_try(
                prototype_from_constructor(context, new_target, PrototypeIntrinsic::Object, span));
            if (proto.abrupt())
                return Ok(rstd::move(proto));
            return normal(
                heap.make_object(Some(ObjectId(proto.value()->as_Object().id))).unwrap().value());
        }
        if (first.is_Null() || first.is_Undefined())
            return normal(heap.make_object(Some(intrinsics.object_prototype)).unwrap().value());
        return context.to_object(first, span);
    }
    if (function == NativeFunction::Array) {
        auto proto = rstd_try(
            prototype_from_constructor(context, new_target.is_Undefined() ? callee : new_target,
                                       PrototypeIntrinsic::Array, span));
        if (proto.abrupt())
            return Ok(rstd::move(proto));
        rstd::uint32_t count = 0;
        if (args.len() == usize(1) && first.is_Number()) {
            double number = first.as_Number().value;
            count = number::to_uint32(number);
            if (static_cast<double>(count) != number)
                return Ok(context.range_error("invalid array length"_str));
        } else {
            if (args.len().to_primitive() > 0xffffffffu)
                return Ok(context.range_error("invalid array length"_str));
            count = static_cast<rstd::uint32_t>(args.len().to_primitive());
        }
        auto array = heap.make_array(count, Some(ObjectId(proto.value()->as_Object().id))).unwrap();
        if (!(args.len() == usize(1) && first.is_Number()))
            for (usize i; i < args.len(); ++i)
                (void)heap
                    .define_data_property(
                        array.value().as_Object().id,
                        {number::to_string(static_cast<double>(i.to_primitive())), args[i]})
                    .unwrap();
        return normal(array.value());
    }
    if (function == NativeFunction::Boolean || function == NativeFunction::Number ||
        function == NativeFunction::String) {
        Value primitive;
        const auto fallback = function == NativeFunction::Boolean  ? PrototypeIntrinsic::Boolean
                              : function == NativeFunction::Number ? PrototypeIntrinsic::Number
                                                                   : PrototypeIntrinsic::String;
        auto *argument = args.is_empty() ? nullptr : &first;
        if (accepts_primitive_constructor(function, argument, !new_target.is_Undefined())) {
            write_primitive_constructor(primitive, function, argument);
        } else if (function == NativeFunction::Number) {
            auto converted = rstd_try(coercion::to_numeric(context, first, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            primitive = converted.value()->is_BigInt()
                            ? Value::Number(converted.value()->as_BigInt().value.to_double())
                            : *converted.value();
        } else {
            auto converted = rstd_try(coercion::to_string(context, first, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            primitive = *converted.value();
        }
        if (new_target.is_Undefined())
            return normal(primitive);
        auto prototype = rstd_try(prototype_from_constructor(context, new_target, fallback, span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        auto proto = Some(ObjectId(prototype.value()->as_Object().id));
        if (primitive.is_Boolean())
            return normal(heap.make_boolean(primitive.as_Boolean().value, proto).unwrap().value());
        if (primitive.is_Number())
            return normal(heap.make_number(primitive.as_Number().value, proto).unwrap().value());
        return normal(heap.make_string(primitive.as_String().value, proto).unwrap().value());
    }
    switch (function) {
    case NativeFunction::BooleanValueOf:
    case NativeFunction::BooleanToString:
    case NativeFunction::NumberValueOf:
    case NativeFunction::NumberToString:
    case NativeFunction::StringValueOf:
    case NativeFunction::StringToString: {
        auto type = (function == NativeFunction::BooleanValueOf ||
                     function == NativeFunction::BooleanToString)
                        ? Value::Tag::Boolean
                    : (function == NativeFunction::NumberValueOf ||
                       function == NativeFunction::NumberToString)
                        ? Value::Tag::Number
                        : Value::Tag::String;
        auto primitive = rstd_try(primitive_receiver(context, receiver, type));
        if (primitive.abrupt())
            return Ok(rstd::move(primitive));
        if (function == NativeFunction::NumberValueOf ||
            function == NativeFunction::BooleanValueOf || type == Value::Tag::String)
            return Ok(rstd::move(primitive));
        if (function == NativeFunction::NumberToString) {
            double radix = 10;
            if (!first.is_Undefined()) {
                auto number = rstd_try(coercion::to_number(context, first, span));
                if (number.abrupt())
                    return Ok(rstd::move(number));
                auto value = f64(number.value()->as_Number().value);
                radix = value.is_nan() ? 0 : value.trunc().to_primitive();
            }
            if (radix < 2 || radix > 36)
                return Ok(context.range_error("invalid number radix"_str));
            double value = primitive.value()->as_Number().value;
            return normal(Value::String(number::to_string(value, unsigned(radix))));
        }
        return normal(Value::String(coercion::primitive_string(*primitive.value())));
    }
    case NativeFunction::NumberToLocaleString: {
        auto value = rstd_try(primitive_receiver(context, receiver, Value::Tag::Number));
        if (value.abrupt())
            return Ok(rstd::move(value));
        return intl_number::to_locale_string(context, *value.value(), args, span);
    }
    case NativeFunction::NumberToFixed:
    case NativeFunction::NumberToExponential:
    case NativeFunction::NumberToPrecision: {
        auto primitive = rstd_try(primitive_receiver(context, receiver, Value::Tag::Number));
        if (primitive.abrupt())
            return Ok(rstd::move(primitive));
        double value = primitive.value()->as_Number().value;
        if (function == NativeFunction::NumberToPrecision && first.is_Undefined())
            return normal(Value::String(number::to_string(value)));
        double digits = 0;
        if (!first.is_Undefined()) {
            auto converted = rstd_try(coercion::to_number(context, first, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            digits = number::to_integer(converted.value()->as_Number().value);
        }
        if (function != NativeFunction::NumberToFixed && !f64(value).is_finite())
            return normal(Value::String(number::to_string(value)));
        double minimum = function == NativeFunction::NumberToPrecision ? 1 : 0;
        if (!f64(digits).is_finite() || digits < minimum || digits > 100)
            return Ok(context.range_error("invalid number precision"_str));
        auto count = unsigned(digits);
        if (function == NativeFunction::NumberToFixed)
            return normal(Value::String(number::to_fixed(value, count)));
        if (function == NativeFunction::NumberToExponential)
            return normal(Value::String(number::to_exponential(
                value, first.is_Undefined() ? None<unsigned>() : Some(count))));
        return normal(Value::String(number::to_precision(value, count)));
    }
    case NativeFunction::NumberIsFinite:
    case NativeFunction::NumberIsInteger:
    case NativeFunction::NumberIsNaN:
    case NativeFunction::NumberIsSafeInteger: {
        if (!first.is_Number())
            return normal(Value::Boolean(false));
        auto value = f64(first.as_Number().value);
        bool result = function == NativeFunction::NumberIsNaN ? value.is_nan() : value.is_finite();
        if (function == NativeFunction::NumberIsInteger ||
            function == NativeFunction::NumberIsSafeInteger)
            result = result && value.trunc() == value;
        if (function == NativeFunction::NumberIsSafeInteger)
            result = result && value.abs() <= f64(9007199254740991.0);
        return normal(Value::Boolean(result));
    }
    case NativeFunction::HasInstance:
        return context.ordinary_has_instance(receiver, first, span);
    case NativeFunction::ObjectValueOf:
        return context.to_object(receiver, span);
    case NativeFunction::ObjectToString:
        return object_to_string(context, receiver, span);
    case NativeFunction::ToLocaleString: {
        auto method = rstd_try(context.get(receiver, text("toString"_str), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        return context.call(*method.value(), receiver, {}, span);
    }
    case NativeFunction::HasOwnProperty:
    case NativeFunction::PropertyIsEnumerable: {
        auto key = rstd_try(coercion::to_property_key(context, first, span));
        if (key.abrupt())
            return Ok(rstd::move(key));
        auto object = rstd_try(context.to_object(receiver, span));
        if (object.abrupt())
            return Ok(rstd::move(object));
        auto queried = rstd_try(
            context.own_property(*object.value(), PropertyKey::from_value(*key.value()), span));
        if (queried.is_Abrupt())
            return Ok(rstd::move(queried.as_Abrupt().value));
        const auto &property = queried.as_Property().value;
        return normal(
            Value::Boolean(property.is_some() &&
                           (function == NativeFunction::HasOwnProperty || property->enumerable)));
    }
    case NativeFunction::IsPrototypeOf: {
        if (!first.is_Object())
            return normal(Value::Boolean(false));
        auto object = rstd_try(context.to_object(receiver, span));
        if (object.abrupt())
            return Ok(rstd::move(object));
        return has_prototype(context, first, object.value()->as_Object().id, span);
    }
    case NativeFunction::ObjectCreate: {
        if (!first.is_Object() && !first.is_Null())
            return Ok(context.type_error("prototype is not an object or null"_str));
        auto object =
            heap.make_object(first.is_Object() ? Some(first.as_Object().id) : None()).unwrap();
        if (second.is_Undefined())
            return normal(object.value());
        return define_properties(context, object.value(), second, span);
    }
    case NativeFunction::DefineProperty: {
        if (!first.is_Object())
            return Ok(context.type_error("target is not an object"_str));
        auto key = rstd_try(coercion::to_property_key(context, second, span));
        if (key.abrupt())
            return Ok(rstd::move(key));
        auto desc = rstd_try(descriptor(context, argument(args, 2), span));
        if (desc.is_Abrupt())
            return Ok(rstd::move(desc.as_Abrupt().value));
        return define(context, first.as_Object().id, PropertyKey::from_value(*key.value()),
                      desc.as_Descriptor().value, span);
    }
    case NativeFunction::DefineProperties:
        if (!first.is_Object())
            return Ok(context.type_error("target is not an object"_str));
        return define_properties(context, first, second, span);
    case NativeFunction::GetOwnPropertyDescriptor: {
        auto object = rstd_try(context.to_object(first, span));
        if (object.abrupt())
            return Ok(rstd::move(object));
        auto source = heap.root(*object.value()).unwrap();
        auto key = rstd_try(coercion::to_property_key(context, second, span));
        if (key.abrupt())
            return Ok(rstd::move(key));
        auto queried = rstd_try(
            context.own_property(source.value(), PropertyKey::from_value(*key.value()), span));
        if (queried.is_Abrupt())
            return Ok(rstd::move(queried.as_Abrupt().value));
        const auto &property = queried.as_Property().value;
        return from_descriptor(context, property);
    }
    case NativeFunction::GetPrototypeOf: {
        auto object = rstd_try(context.to_object(first, span));
        if (object.abrupt())
            return Ok(rstd::move(object));
        return context.get_prototype(*object.value(), span);
    }
    case NativeFunction::SetPrototypeOf:
        if (first.is_Null() || first.is_Undefined())
            return Ok(context.type_error("target is null or undefined"_str));
        if (!second.is_Object() && !second.is_Null())
            return Ok(context.type_error("prototype is not an object or null"_str));
        if (first.is_Object()) {
            auto changed = rstd_try(context.set_prototype(first, second, span));
            if (changed.abrupt())
                return Ok(rstd::move(changed));
            if (!changed.value()->as_Boolean().value)
                return Ok(context.type_error("cannot set prototype"_str));
        }
        return normal(first);
    case NativeFunction::PreventExtensions:
        if (first.is_Object()) {
            auto prevented = rstd_try(context.prevent_extensions(first, span));
            if (prevented.abrupt())
                return Ok(rstd::move(prevented));
            if (!prevented.value()->as_Boolean().value)
                return Ok(context.type_error("cannot prevent extensions"_str));
        }
        return normal(first);
    case NativeFunction::IsExtensible:
        if (!first.is_Object())
            return normal(Value::Boolean(false));
        return context.is_extensible(first, span);
    case NativeFunction::ObjectIs:
        return normal(Value::Boolean(same_value(first, second)));
    case NativeFunction::ArrayIsArray:
        return context.is_array(first, span);
    case NativeFunction::ArrayToString: {
        auto object = rstd_try(context.to_object(receiver, span));
        if (object.abrupt())
            return Ok(rstd::move(object));
        auto method = rstd_try(context.get(*object.value(), text("join"_str), span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        if (!context.is_callable(*method.value()))
            return object_to_string(context, *object.value(), span);
        return context.call(*method.value(), *object.value(), {}, span);
    }
    default:
        rstd::panic("unhandled native function");
    }
}

template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    array::initialize(context, intrinsics.array_prototype);
    array_transform::initialize(context, intrinsics.array_prototype);
    array_flatten::initialize(context, intrinsics.array_prototype);
    array_mutation::initialize(context, intrinsics.array_prototype);
    array_copy::initialize(context, intrinsics.array_prototype);
    string::initialize(context, intrinsics.string_prototype);
    math::initialize(context, global);
    json::initialize(context, global);
    array_buffer::initialize(context, global);
    shared_array_buffer::initialize(context, global);
    atomics::initialize(context, global);
    data_view::initialize(context, global);
    typed_array::initialize(context, global);
    symbol::initialize(context, global);
    reflect::initialize(context, global);
    iterator::initialize(context, global);
    promise::initialize(context, global);
    auto method = [&](ObjectId owner, NativeFunction function, ref<str> name, unsigned length) {
        auto value = context.make_function(function, name, length);
        data(heap, owner, name, value.value());
    };
    auto constructor = [&](NativeFunction function, ref<str> name, unsigned length,
                           ObjectId prototype, Option<ObjectId> existing = {}) {
        auto value = existing.is_some() ? heap.root(Value::Object(*existing)).unwrap()
                                        : context.make_function(function, name, length);
        auto id = value.value().as_Object().id;
        (void)heap
            .define_data_property(
                id, {text("prototype"_str), Value::Object(prototype), false, false, false})
            .unwrap();
        data(heap, prototype, "constructor"_str, value.value());
        data(heap, global, name, value.value());
        return value;
    };
    auto function =
        constructor(NativeFunction::Function, "Function"_str, 1, intrinsics.function_prototype);
    method(intrinsics.function_prototype, NativeFunction::Bind, "bind"_str, 1);
    method(intrinsics.function_prototype, NativeFunction::FunctionToString, "toString"_str, 0);
    auto has_instance =
        context.make_function(NativeFunction::HasInstance, "[Symbol.hasInstance]"_str, 1);
    (void)heap
        .define_data_property(intrinsics.function_prototype,
                              {context.symbols().well_known(WellKnownSymbol::HasInstance),
                               has_instance.value(), false, false, false})
        .unwrap();
    proxy::initialize(context, global);
    (void)heap
        .define_data_property(intrinsics.regexp_constructor,
                              {text("prototype"_str), Value::Object(intrinsics.regexp_prototype),
                               false, false, false})
        .unwrap();
    data(heap, intrinsics.regexp_prototype, "constructor"_str,
         Value::Object(intrinsics.regexp_constructor));
    data(heap, global, "RegExp"_str, Value::Object(intrinsics.regexp_constructor));
    regexp::initialize(context, intrinsics.regexp_constructor);
    (void)constructor(NativeFunction::FinalizationRegistry, "FinalizationRegistry"_str, 1,
                      intrinsics.finalization_prototype);
    finalization::initialize(context);
    (void)constructor(NativeFunction::WeakRef, "WeakRef"_str, 1, intrinsics.weak_ref_prototype);
    weak_ref::initialize(context);
    (void)constructor(NativeFunction::WeakMap, "WeakMap"_str, 0, intrinsics.weak_map_prototype);
    (void)constructor(NativeFunction::WeakSet, "WeakSet"_str, 0, intrinsics.weak_set_prototype);
    weak_collection::initialize(context);
    auto set = constructor(NativeFunction::Set, "Set"_str, 0, intrinsics.set_prototype);
    set::initialize(context, set.value().as_Object().id);
    auto map = constructor(NativeFunction::Map, "Map"_str, 0, intrinsics.map_prototype);
    map::initialize(context, map.value().as_Object().id);
    auto object = constructor(NativeFunction::Object, "Object"_str, 1, intrinsics.object_prototype);
    auto array = constructor(NativeFunction::Array, "Array"_str, 1, intrinsics.array_prototype,
                             Some(intrinsics.array_constructor));
    auto boolean =
        constructor(NativeFunction::Boolean, "Boolean"_str, 1, intrinsics.boolean_prototype);
    auto number = constructor(NativeFunction::Number, "Number"_str, 1, intrinsics.number_prototype);
    bigint::initialize(context, global);
    date::initialize(context, global);
    temporal::initialize(context, global);
    auto string = constructor(NativeFunction::String, "String"_str, 1, intrinsics.string_prototype);
    string_factory::initialize(context, string.value().as_Object().id);
    method(intrinsics.boolean_prototype, NativeFunction::BooleanValueOf, "valueOf"_str, 0);
    method(intrinsics.boolean_prototype, NativeFunction::BooleanToString, "toString"_str, 0);
    method(intrinsics.number_prototype, NativeFunction::NumberValueOf, "valueOf"_str, 0);
    method(intrinsics.number_prototype, NativeFunction::NumberToString, "toString"_str, 1);
    method(intrinsics.number_prototype, NativeFunction::NumberToFixed, "toFixed"_str, 1);
    method(intrinsics.number_prototype, NativeFunction::NumberToExponential, "toExponential"_str,
           1);
    method(intrinsics.number_prototype, NativeFunction::NumberToPrecision, "toPrecision"_str, 1);
    method(intrinsics.string_prototype, NativeFunction::StringValueOf, "valueOf"_str, 0);
    method(intrinsics.string_prototype, NativeFunction::StringToString, "toString"_str, 0);
    method(intrinsics.number_prototype, NativeFunction::NumberToLocaleString, "toLocaleString"_str,
           0);
    auto number_id = number.value().as_Object().id;
    global_numeric::initialize(context, global, number_id);
    uri::initialize(context, global);
    method(number_id, NativeFunction::NumberIsFinite, "isFinite"_str, 1);
    method(number_id, NativeFunction::NumberIsInteger, "isInteger"_str, 1);
    method(number_id, NativeFunction::NumberIsNaN, "isNaN"_str, 1);
    method(number_id, NativeFunction::NumberIsSafeInteger, "isSafeInteger"_str, 1);
    struct Constant {
        ref<str> name;
        double value;
    };
    const Constant constants[] = {{"EPSILON"_str, 0x1p-52},
                                  {"MAX_SAFE_INTEGER"_str, 9007199254740991.0},
                                  {"MIN_SAFE_INTEGER"_str, -9007199254740991.0},
                                  {"MAX_VALUE"_str, 0x1.fffffffffffffp1023},
                                  {"MIN_VALUE"_str, 0x1p-1074},
                                  {"NaN"_str, number::nan()},
                                  {"POSITIVE_INFINITY"_str, number::infinity()},
                                  {"NEGATIVE_INFINITY"_str, -number::infinity()}};
    for (const auto &constant : constants)
        (void)heap
            .define_data_property(number_id, {text(constant.name), Value::Number(constant.value),
                                              false, false, false})
            .unwrap();
    error::initialize(context, global);
    resource::initialize(context, global);
    shadow_realm::initialize(context, global);
    auto intl_ns = intl::initialize(context, global);
    intl_number::initialize(context, intl_ns.value().as_Object().id);
    intl_plural::initialize(context, intl_ns.value().as_Object().id);
    intl_display::initialize(context, intl_ns.value().as_Object().id);
    intl_duration::initialize(context, intl_ns.value().as_Object().id);
    intl_list::initialize(context, intl_ns.value().as_Object().id);
    intl_segmenter::initialize(context, intl_ns.value().as_Object().id);
    intl_relative::initialize(context, intl_ns.value().as_Object().id);
    intl_collator::initialize(context, intl_ns.value().as_Object().id);
    intl_date::initialize(context, intl_ns.value().as_Object().id);
    struct Method {
        NativeFunction function;
        ref<str> name;
        unsigned length;
    };
    const Method object_methods[] = {
        {NativeFunction::ObjectValueOf, "valueOf"_str, 0},
        {NativeFunction::ObjectToString, "toString"_str, 0},
        {NativeFunction::HasOwnProperty, "hasOwnProperty"_str, 1},
        {NativeFunction::PropertyIsEnumerable, "propertyIsEnumerable"_str, 1},
        {NativeFunction::IsPrototypeOf, "isPrototypeOf"_str, 1},
        {NativeFunction::ToLocaleString, "toLocaleString"_str, 0}};
    for (const auto &m : object_methods)
        method(intrinsics.object_prototype, m.function, m.name, m.length);
    object::initialize(context, object.value().as_Object().id);
    object_legacy::initialize(context, intrinsics.object_prototype);
    const Method statics[] = {
        {NativeFunction::ObjectCreate, "create"_str, 2},
        {NativeFunction::DefineProperty, "defineProperty"_str, 3},
        {NativeFunction::DefineProperties, "defineProperties"_str, 2},
        {NativeFunction::GetOwnPropertyDescriptor, "getOwnPropertyDescriptor"_str, 2},
        {NativeFunction::GetPrototypeOf, "getPrototypeOf"_str, 1},
        {NativeFunction::SetPrototypeOf, "setPrototypeOf"_str, 2},
        {NativeFunction::PreventExtensions, "preventExtensions"_str, 1},
        {NativeFunction::IsExtensible, "isExtensible"_str, 1},
        {NativeFunction::OwnPropertySymbols, "getOwnPropertySymbols"_str, 1},
        {NativeFunction::OwnPropertyNames, "getOwnPropertyNames"_str, 1},
        {NativeFunction::ObjectKeys, "keys"_str, 1},
        {NativeFunction::ObjectIs, "is"_str, 2}};
    for (const auto &m : statics)
        method(object.value().as_Object().id, m.function, m.name, m.length);
    method(array.value().as_Object().id, NativeFunction::ArrayIsArray, "isArray"_str, 1);
    array_factory::initialize(context, array.value().as_Object().id);
    array_string::initialize(context, intrinsics.array_prototype);
    auto array_to_string = context.make_function(NativeFunction::ArrayToString, "toString"_str, 0);
    data(heap, intrinsics.array_prototype, "toString"_str, array_to_string.value());
    data(heap, intrinsics.typed_array_prototype, "toString"_str, array_to_string.value());
}
} // namespace vecjs::builtins
