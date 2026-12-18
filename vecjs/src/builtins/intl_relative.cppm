module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl_relative;
import :builtins.common;
import :builtins.intl;
import :core.value.number;
import :execution.object.list;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_relative {
using Fn = NativeFunction;

template <class Context>
auto construct(Context &context, Value target, Value locales, Value input, Span span)
    -> Result<Completion, Diagnostic> {
    if (target.is_Undefined())
        return Ok(context.type_error("Intl.RelativeTimeFormat requires new"_str));
    auto proto = rstd_try(prototype_from_constructor(
        context, target, PrototypeIntrinsic::IntlRelativeTimeFormat, span));
    if (proto.abrupt())
        return Ok(rstd::move(proto));
    auto &heap = context.heap();
    auto parent = heap.root(*proto.value()).unwrap();
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    auto boxed = rstd_try(input.is_Undefined() ? normal(Value{}) : context.to_object(input, span));
    if (boxed.abrupt())
        return Ok(rstd::move(boxed));
    auto root = heap.root(*boxed.value()).unwrap();
    auto options = root.value();
    constexpr ref<str> matchers[] = {"lookup"_str, "best fit"_str};
    constexpr ref<str> styles[] = {"long"_str, "short"_str, "narrow"_str};
    constexpr ref<str> numeric[] = {"always"_str, "auto"_str};
    ref<str> matcher;
    liintl::RelativeTimeFormat state;
    auto matched = rstd_try(
        intl::string_option(context, options, "localeMatcher"_str, matchers, matcher, span));
    if (matched.abrupt())
        return Ok(rstd::move(matched));
    String requested_numbering;
    if (options.is_Object()) {
        auto prop = rstd_try(context.get(options, text("numberingSystem"_str), span));
        if (prop.abrupt())
            return Ok(rstd::move(prop));
        if (!prop.value()->is_Undefined()) {
            auto str = rstd_try(coercion::to_string(context, *prop.value(), span));
            if (str.abrupt())
                return Ok(rstd::move(str));
            requested_numbering = str.value()->as_String().value.to_utf8_lossy();
            liintl::Locale validated;
            if (!validated.set_keyword("nu"_str, requested_numbering))
                return Ok(context.range_error("invalid numbering system"_str));
        }
    }
    state.locale = intl::resolve_locale(requested, liintl::supports_relative_locale);
    state.number.numbering = liintl::resolve_numbering(state.locale, requested_numbering);
    auto style =
        rstd_try(intl::string_option(context, options, "style"_str, styles, state.style, span));
    if (style.abrupt())
        return Ok(rstd::move(style));
    auto mode = rstd_try(
        intl::string_option(context, options, "numeric"_str, numeric, state.numeric, span));
    if (mode.abrupt())
        return Ok(rstd::move(mode));
    return normal(heap.make_relative_time_format(parent.value().as_Object().id, rstd::move(state))
                      .unwrap()
                      .value());
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value new_target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0), second = argument(args, 1);
    if (fn == Fn::IntlRelativeTimeFormat)
        return construct(context, new_target, first, second, span);
    if (fn == Fn::RelativeTimeFormatSupportedLocalesOf)
        return intl::supported_locales(context, first, second, span,
                                       liintl::supports_relative_locale);
    auto &heap = context.heap();
    auto state = heap.relative_time_format(receiver);
    if (!state)
        return Ok(context.type_error("invalid Intl.RelativeTimeFormat receiver"_str));
    if (fn == Fn::RelativeTimeFormatResolvedOptions) {
        auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = object.value().as_Object().id;
        data(heap, id, "locale"_str, Value::String(text(state->locale.to_string())), true);
        data(heap, id, "style"_str, Value::String(text(state->style)), true);
        data(heap, id, "numeric"_str, Value::String(text(state->numeric)), true);
        data(heap, id, "numberingSystem"_str, Value::String(text(state->number.numbering)), true);
        return normal(object.value());
    }
    auto input = rstd_try(coercion::to_number(context, first, span));
    if (input.abrupt())
        return Ok(rstd::move(input));
    auto converted = rstd_try(coercion::to_string(context, second, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto n = f64(input.value()->as_Number().value);
    if (!n.is_finite())
        return Ok(context.range_error("relative time must be finite"_str));
    auto magnitude = number::to_string(n.abs().to_primitive()).to_utf8_lossy();
    auto unit = converted.value()->as_String().value.to_utf8_lossy();
    auto parts = state->format(magnitude, n.is_sign_negative(), unit);
    if (!parts)
        return Ok(context.range_error("invalid relative time unit"_str));
    if (fn == Fn::RelativeTimeFormatFormat) {
        String output;
        for (auto &part : *parts)
            output.push_str(part.value);
        return normal(Value::String(text(output)));
    }
    Vec<Value> values;
    Vec<Root> roots;
    for (auto &part : *parts) {
        auto obj = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = obj.value().as_Object().id;
        data(heap, id, "type"_str, Value::String(text(part.type)), true);
        data(heap, id, "value"_str, Value::String(text(part.value)), true);
        if (!part.unit.is_empty())
            data(heap, id, "unit"_str, Value::String(text(part.unit)), true);
        values.push(obj.value());
        roots.push(rstd::move(obj));
    }
    auto array = rstd_try(array_from_list(context, values.as_slice(), span));
    return normal(array.value());
}

template <class Context> void initialize(Context &context, ObjectId owner) {
    auto proto = context.intrinsics().relative_time_format_prototype;
    auto id = intl::register_constructor(context, owner, proto, Fn::IntlRelativeTimeFormat,
                                         "RelativeTimeFormat"_str, 0);
    method(context, id, Fn::RelativeTimeFormatSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::RelativeTimeFormatResolvedOptions, "resolvedOptions"_str, 0);
    method(context, proto, Fn::RelativeTimeFormatFormat, "format"_str, 2);
    method(context, proto, Fn::RelativeTimeFormatToParts, "formatToParts"_str, 2);
}
} // namespace vecjs::builtins::intl_relative
