module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl_list;
import :builtins.common;
import :builtins.intl;
import :core.array.iterator.core;
import :execution.object.list;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_list {
using Fn = NativeFunction;

template <class Context>
auto construct(Context &context, Value target, Value locales, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    if (target.is_Undefined())
        return Ok(context.type_error("Intl.ListFormat requires new"_str));
    auto proto = rstd_try(
        prototype_from_constructor(context, target, PrototypeIntrinsic::IntlListFormat, span));
    if (proto.abrupt())
        return Ok(rstd::move(proto));
    auto parent = context.heap().root(*proto.value()).unwrap();
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Undefined() && !options.is_Object())
        return Ok(context.type_error("expected Intl.ListFormat options"_str));
    constexpr ref<str> matchers[] = {"lookup"_str, "best fit"_str};
    constexpr ref<str> types[] = {"conjunction"_str, "disjunction"_str, "unit"_str};
    constexpr ref<str> styles[] = {"narrow"_str, "short"_str, "long"_str};
    liintl::ListFormat state;
    ref<str> matcher;
    auto matched = rstd_try(
        intl::string_option(context, options, "localeMatcher"_str, matchers, matcher, span));
    if (matched.abrupt())
        return Ok(rstd::move(matched));
    state.locale = intl::resolve_locale(requested, liintl::supports_list_locale);
    auto type =
        rstd_try(intl::string_option(context, options, "type"_str, types, state.type, span));
    if (type.abrupt())
        return Ok(rstd::move(type));
    auto style =
        rstd_try(intl::string_option(context, options, "style"_str, styles, state.style, span));
    if (style.abrupt())
        return Ok(rstd::move(style));
    return normal(context.heap()
                      .make_list_format(parent.value().as_Object().id, rstd::move(state))
                      .unwrap()
                      .value());
}

template <class Context>
auto strings(Context &context, Value input, Vec<JsString> &items, Span span)
    -> Result<Completion, Diagnostic> {
    if (input.is_Undefined())
        return normal(Value{});
    auto acquired = rstd_try(iteration::get(context, input, span));
    if (acquired.is_Abrupt())
        return Ok(rstd::move(acquired.as_Abrupt().completion));
    auto record = rstd::move(acquired.as_Iterator().record);
    for (;;) {
        rstd_try(context.tick(span));
        auto item = rstd_try(iteration::step_value(context, record, span));
        if (item.abrupt())
            return Ok(rstd::move(item));
        if (item.value().is_none())
            return normal(Value{});
        if (!item.value()->is_String())
            return iteration::close(context, record, context.type_error("expected a string"_str),
                                    span);
        items.push(JsString(item.value()->as_String().value));
    }
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value new_target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0), second = argument(args, 1);
    if (fn == Fn::IntlListFormat)
        return construct(context, new_target, first, second, span);
    if (fn == Fn::ListFormatSupportedLocalesOf)
        return intl::supported_locales(context, first, second, span, liintl::supports_list_locale);
    auto &heap = context.heap();
    auto state = heap.list_format(receiver);
    if (!state)
        return Ok(context.type_error("invalid Intl.ListFormat receiver"_str));
    if (fn == Fn::ListFormatResolvedOptions) {
        auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = object.value().as_Object().id;
        data(heap, id, "locale"_str, Value::String(text(state->locale.base_name())), true);
        data(heap, id, "type"_str, Value::String(text(state->type)), true);
        data(heap, id, "style"_str, Value::String(text(state->style)), true);
        return normal(object.value());
    }
    Vec<JsString> items;
    auto read = rstd_try(strings(context, first, items, span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    Vec<Value> values;
    Vec<Root> roots;
    JsString output;
    auto emit = [&](ref<str> type, const JsString &value) {
        if (fn == Fn::ListFormatFormat) {
            output.append(value);
            return;
        }
        auto part = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = part.value().as_Object().id;
        data(heap, id, "type"_str, Value::String(text(type)), true);
        data(heap, id, "value"_str, Value::String(value), true);
        values.push(part.value());
        roots.push(rstd::move(part));
    };
    unsigned index = 0;
    for (auto &item : items) {
        auto sep =
            state->separator(index++, unsigned(items.len().to_primitive()), item.to_utf8_lossy());
        if (!sep.is_empty())
            emit("literal"_str, text(sep));
        emit("element"_str, item);
    }
    if (fn == Fn::ListFormatFormat)
        return normal(Value::String(rstd::move(output)));
    auto array = rstd_try(array_from_list(context, values.as_slice(), span));
    return normal(array.value());
}

template <class Context> void initialize(Context &context, ObjectId owner) {
    auto proto = context.intrinsics().list_format_prototype;
    auto id =
        intl::register_constructor(context, owner, proto, Fn::IntlListFormat, "ListFormat"_str, 0);
    method(context, id, Fn::ListFormatSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::ListFormatResolvedOptions, "resolvedOptions"_str, 0);
    method(context, proto, Fn::ListFormatFormat, "format"_str, 1);
    method(context, proto, Fn::ListFormatToParts, "formatToParts"_str, 1);
}
} // namespace vecjs::builtins::intl_list
