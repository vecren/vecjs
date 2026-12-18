module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl_display;
import :builtins.common;
import :builtins.intl;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_display {
using Fn = NativeFunction;

template <class Context>
auto construct(Context &context, Value target, Value locales, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    if (target.is_Undefined())
        return Ok(context.type_error("Intl.DisplayNames requires new"_str));
    auto proto = rstd_try(
        prototype_from_constructor(context, target, PrototypeIntrinsic::IntlDisplayNames, span));
    if (proto.abrupt())
        return Ok(rstd::move(proto));
    auto parent = context.heap().root(*proto.value()).unwrap();
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Object())
        return Ok(context.type_error("expected Intl.DisplayNames options"_str));
    DisplayNamesState state;
    auto &out = state.options;
    constexpr ref<str> matchers[] = {"lookup"_str, "best fit"_str};
    constexpr ref<str> styles[] = {"narrow"_str, "short"_str, "long"_str};
    constexpr ref<str> types[] = {"language"_str, "region"_str,   "script"_str,
                                  "currency"_str, "calendar"_str, "dateTimeField"_str};
    constexpr ref<str> fallbacks[] = {"code"_str, "none"_str};
    constexpr ref<str> displays[] = {"dialect"_str, "standard"_str};
    ref<str> matcher;
    auto matched = rstd_try(
        intl::string_option(context, options, "localeMatcher"_str, matchers, matcher, span));
    if (matched.abrupt())
        return Ok(rstd::move(matched));
    state.locale = intl::resolve_locale(requested, liintl::supports_display_locale);
    auto style =
        rstd_try(intl::string_option(context, options, "style"_str, styles, out.style, span));
    if (style.abrupt())
        return Ok(rstd::move(style));
    auto type = rstd_try(intl::string_option(context, options, "type"_str, types, out.type, span));
    if (type.abrupt())
        return Ok(rstd::move(type));
    if (out.type.is_empty())
        return Ok(context.type_error("Intl.DisplayNames requires a type"_str));
    auto fallback = rstd_try(
        intl::string_option(context, options, "fallback"_str, fallbacks, out.fallback, span));
    if (fallback.abrupt())
        return Ok(rstd::move(fallback));
    auto display = rstd_try(intl::string_option(context, options, "languageDisplay"_str, displays,
                                                out.language_display, span));
    if (display.abrupt())
        return Ok(rstd::move(display));
    return normal(context.heap()
                      .make_display_names(parent.value().as_Object().id, rstd::move(state))
                      .unwrap()
                      .value());
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value new_target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0), second = argument(args, 1);
    if (fn == Fn::IntlDisplayNames)
        return construct(context, new_target, first, second, span);
    if (fn == Fn::DisplayNamesSupportedLocalesOf)
        return intl::supported_locales(context, first, second, span,
                                       liintl::supports_display_locale);
    auto &heap = context.heap();
    auto state = heap.display_names(receiver);
    if (!state)
        return Ok(context.type_error("invalid Intl.DisplayNames receiver"_str));
    auto &options = state->options;
    if (fn == Fn::DisplayNamesResolvedOptions) {
        auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = object.value().as_Object().id;
        data(heap, id, "locale"_str, Value::String(text(state->locale.base_name())), true);
        data(heap, id, "style"_str, Value::String(text(options.style)), true);
        data(heap, id, "type"_str, Value::String(text(options.type)), true);
        data(heap, id, "fallback"_str, Value::String(text(options.fallback)), true);
        if (options.type == "language"_str)
            data(heap, id, "languageDisplay"_str, Value::String(text(options.language_display)),
                 true);
        return normal(object.value());
    }
    auto input = rstd_try(coercion::to_string(context, first, span));
    if (input.abrupt())
        return Ok(rstd::move(input));
    auto code = input.value()->as_String().value.to_utf8_lossy();
    auto value = liintl::display_name(state->locale, options, code);
    if (!value)
        return Ok(context.range_error("invalid display name code"_str));
    return normal(intl::optional_string(*value));
}

template <class Context> void initialize(Context &context, ObjectId owner) {
    auto proto = context.intrinsics().display_names_prototype;
    auto id = intl::register_constructor(context, owner, proto, Fn::IntlDisplayNames,
                                         "DisplayNames"_str, 2);
    method(context, id, Fn::DisplayNamesSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::DisplayNamesResolvedOptions, "resolvedOptions"_str, 0);
    method(context, proto, Fn::DisplayNamesOf, "of"_str, 1);
}
} // namespace vecjs::builtins::intl_display
