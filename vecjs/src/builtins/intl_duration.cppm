module;
#include <rstd/macro.hpp>
export module vecjs:builtins.intl_duration;
import :builtins.common;
import :builtins.intl;
import :builtins.intl_digits;
import :builtins.temporal_options;
import :builtins.temporal_duration_fields;
import :execution.object.list;
import :core.temporal_duration;
import :core.value.bigint;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_duration {
using Fn = NativeFunction;
using Text = ref<str>;
using State = liintl::DurationFormat;
using temporal::duration_fields;
using vecjs::temporal::Duration;

template <class Context>
auto prepare(Context &context, Value locales, Value options, State &state, Span span)
    -> Result<Completion, Diagnostic> {
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Undefined() && !options.is_Object())
        return Ok(context.type_error("expected duration format options"_str));
    auto &locale = state.list.locale;
    locale = intl::resolve_locale(requested, liintl::supports_number_locale);
    constexpr Text matchers[] = {"lookup"_str, "best fit"_str};
    constexpr Text styles[] = {"long"_str, "short"_str, "narrow"_str, "digital"_str};
    constexpr Text words[] = {"long"_str, "short"_str, "narrow"_str};
    constexpr Text clock[] = {"long"_str, "short"_str, "narrow"_str, "numeric"_str, "2-digit"_str};
    constexpr Text fractions[] = {"long"_str, "short"_str, "narrow"_str, "numeric"_str};
    constexpr Text displays[] = {"always"_str, "auto"_str};
    Text matcher;
    auto match = rstd_try(
        intl::string_option(context, options, "localeMatcher"_str, matchers, matcher, span));
    if (match.abrupt())
        return Ok(rstd::move(match));
    String numbering;
    if (!options.is_Undefined()) {
        auto field = rstd_try(context.get(options, text("numberingSystem"_str), span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        if (!field.value()->is_Undefined()) {
            auto value = rstd_try(coercion::to_string(context, *field.value(), span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            auto tag = locale.base();
            if (!tag.set_keyword("nu"_str, value.value()->as_String().value.to_utf8_lossy()))
                return Ok(context.range_error("invalid numbering system"_str));
            numbering = String::make(tag.keyword("nu"_str).unwrap());
        }
    }
    state.numbering = liintl::resolve_numbering(locale, numbering);
    auto style =
        rstd_try(intl::string_option(context, options, "style"_str, styles, state.style, span));
    if (style.abrupt())
        return Ok(rstd::move(style));
    bool digital = state.style == "digital"_str;
    state.list.type = "unit"_str;
    state.list.style = digital ? "short"_str : state.style;
    for (unsigned i = 0; i < 10; ++i) {
        auto &unit = state.units[i];
        auto name = duration_fields[i];
        auto read = [&](const auto &choices) {
            return intl::string_option(context, options, name, choices, unit, span);
        };
        auto selected = rstd_try(i < 4 ? read(words) : i < 7 ? read(clock) : read(fractions));
        if (selected.abrupt())
            return Ok(rstd::move(selected));
        bool prev = i && state.numeric(i - 1);
        bool supplied = !unit.is_empty();
        if (!supplied)
            unit = (prev || (digital && i >= 4)) ? "numeric"_str : state.list.style;
        Text display;
        auto shown = rstd_try(intl::string_option(context, options, rstd::format("{}Display", name),
                                                  displays, display, span));
        if (shown.abrupt())
            return Ok(rstd::move(shown));
        if (prev && !state.numeric(i))
            return Ok(context.range_error("expected consecutive numeric units"_str));
        if (prev && i < 7)
            unit = "2-digit"_str;
        bool fractional = i >= 7 && state.numeric(i);
        if (fractional && display == "always"_str)
            return Ok(context.range_error("fractional units cannot be displayed separately"_str));
        state.always[i] = display.is_empty()
                              ? !fractional && (supplied || (digital && i >= 4 && i <= 6) || prev)
                              : display == "always"_str;
    }
    if (!options.is_Undefined()) {
        auto field = rstd_try(context.get(options, text("fractionalDigits"_str), span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        if (!field.value()->is_Undefined()) {
            auto n = rstd_try(coercion::to_number(context, *field.value(), span));
            if (n.abrupt())
                return Ok(rstd::move(n));
            auto value = n.value()->as_Number().value;
            if (!(value >= 0 && value <= 9))
                return Ok(context.range_error("invalid fractional digit count"_str));
            state.fraction = int(value);
        }
    }
    return normal(Value{});
}

template <class Context>
auto render(Context &context, const Duration &duration, const State &state, bool parts, Span span)
    -> Result<Completion, Diagnostic> {
    String values[10];
    auto last = state.combined_unit();
    for (unsigned i = 0; i <= last; ++i) {
        auto value = i == last && last < 9
                         ? duration.total(i)
                         : JsBigInt::from_integral_double(duration.fields[i]).unwrap();
        if (value.negative())
            value = value.negate();
        values[i] = value.to_string().to_utf8_lossy();
    }
    auto output = state.format(values, duration.sign() < 0);
    if (!parts) {
        String result;
        for (auto &item : output)
            result.push_str(item.value);
        return normal(Value::String(text(result)));
    }
    auto &heap = context.heap();
    Vec<Value> items;
    Vec<Root> roots;
    for (auto &item : output) {
        auto root = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = root.value().as_Object().id;
        data(heap, id, "type"_str, Value::String(text(item.type)), true);
        data(heap, id, "value"_str, Value::String(text(item.value)), true);
        if (!item.unit.is_empty())
            data(heap, id, "unit"_str, Value::String(text(item.unit)), true);
        items.push(root.value());
        roots.push(rstd::move(root));
    }
    auto array = rstd_try(array_from_list(context, items.as_slice(), span));
    return normal(array.value());
}

template <class Context>
auto to_locale_string(Context &context, const Duration &value, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    State state;
    auto read = rstd_try(prepare(context, argument(args, 0), argument(args, 1), state, span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    return render(context, value, state, false, span);
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto a = argument(args, 0), b = argument(args, 1);
    if (fn == Fn::DurationFormatSupportedLocalesOf)
        return intl::supported_locales(context, a, b, span, liintl::supports_number_locale);
    if (fn == Fn::IntlDurationFormat) {
        if (target.is_Undefined())
            return Ok(context.type_error("Intl.DurationFormat requires new"_str));
        auto proto = rstd_try(prototype_from_constructor(
            context, target, PrototypeIntrinsic::IntlDurationFormat, span));
        if (proto.abrupt())
            return Ok(rstd::move(proto));
        auto parent = heap.root(*proto.value()).unwrap();
        State result;
        auto read = rstd_try(prepare(context, a, b, result, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        return normal(heap.make_duration_format(parent.value().as_Object().id, rstd::move(result))
                          .unwrap()
                          .value());
    }
    auto state = heap.duration_format(receiver);
    if (!state)
        return Ok(context.type_error("incompatible Intl.DurationFormat receiver"_str));
    if (fn == Fn::DurationFormatResolvedOptions) {
        auto result = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = result.value().as_Object().id;
        auto set = [&](Text name, Text value) {
            data(heap, id, name, Value::String(text(value)), true);
        };
        set("locale"_str, state->list.locale.to_string());
        set("numberingSystem"_str, state->numbering);
        set("style"_str, state->style);
        for (unsigned i = 0; i < 10; ++i) {
            set(duration_fields[i], state->units[i]);
            set(rstd::format("{}Display", duration_fields[i]),
                state->always[i] ? "always"_str : "auto"_str);
        }
        if (state->fraction >= 0)
            data(heap, id, "fractionalDigits"_str, Value::Number(state->fraction), true);
        return normal(result.value());
    }
    Duration value;
    auto read = rstd_try(temporal::duration::convert(context, a, value, false, span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    return render(context, value, *state, fn == Fn::DurationFormatToParts, span);
}

template <class Context> void initialize(Context &context, ObjectId owner) {
    auto proto = context.intrinsics().duration_format_prototype;
    auto id = intl::register_constructor(context, owner, proto, Fn::IntlDurationFormat,
                                         "DurationFormat"_str, 0);
    method(context, id, Fn::DurationFormatSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::DurationFormatResolvedOptions, "resolvedOptions"_str, 0);
    method(context, proto, Fn::DurationFormatFormat, "format"_str, 1);
    method(context, proto, Fn::DurationFormatToParts, "formatToParts"_str, 1);
}
} // namespace vecjs::builtins::intl_duration
