module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl_number;
import :builtins.common;
import :builtins.intl_digits;
import :core.value.number;
import :execution.object.list;
import liintl;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_number {
using Fn = NativeFunction;
using State = NumberFormatState;
using Text = ref<str>;

template <class Context>
auto prepare(Context &context, State &state, Value locales, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Undefined() && !options.is_Object()) {
        auto boxed = rstd_try(context.to_object(options, span));
        if (boxed.abrupt())
            return Ok(rstd::move(boxed));
        options = *boxed.value();
    }
    auto root = context.heap().root(options).unwrap();
    auto field = [&](Text name) -> Result<Completion, Diagnostic> {
        if (options.is_Undefined())
            return normal(Value{});
        return context.get(options, text(name), span);
    };
    auto string_field = [&](Text name) -> Result<Completion, Diagnostic> {
        auto input = rstd_try(field(name));
        if (input.abrupt() || input.value()->is_Undefined())
            return Ok(rstd::move(input));
        auto saved = context.heap().root(*input.value()).unwrap();
        return coercion::to_string(context, saved.value(), span);
    };
    auto select = [&](Text name, const auto &choices, Text &out) {
        return intl::string_option(context, options, name, choices, out, span);
    };

    auto &o = state.options;
    constexpr Text matchers[] = {"lookup"_str, "best fit"_str};
    Text ignored;
    auto matcher = rstd_try(select("localeMatcher"_str, matchers, ignored));
    if (matcher.abrupt())
        return Ok(rstd::move(matcher));
    auto system = rstd_try(string_field("numberingSystem"_str));
    if (system.abrupt())
        return Ok(rstd::move(system));
    state.locale = intl::resolve_locale(requested, liintl::supports_number_locale);
    auto keywords = state.locale.base();
    Text numbering{};
    if (!system.value()->is_Undefined()) {
        auto name = system.value()->as_String().value.to_utf8_lossy();
        if (!keywords.set_keyword("nu"_str, name))
            return Ok(context.range_error("invalid numbering system"_str));
        numbering = keywords.keyword("nu"_str).unwrap();
    }
    o.numbering = liintl::resolve_numbering(state.locale, numbering);

    constexpr Text styles[] = {"decimal"_str, "currency"_str, "percent"_str, "unit"_str};
    auto style = rstd_try(select("style"_str, styles, o.style));
    if (style.abrupt())
        return Ok(rstd::move(style));
    auto currency = rstd_try(string_field("currency"_str));
    if (currency.abrupt())
        return Ok(rstd::move(currency));
    if (!currency.value()->is_Undefined()) {
        auto code = liintl::currency_code(currency.value()->as_String().value.to_utf8_lossy());
        if (!code)
            return Ok(context.range_error("invalid currency code"_str));
        o.currency = rstd::move(*code);
    } else if (o.style == "currency"_str)
        return Ok(context.type_error("currency code required"_str));
    constexpr Text currencies[] = {"code"_str, "symbol"_str, "narrowSymbol"_str, "name"_str};
    auto display = rstd_try(select("currencyDisplay"_str, currencies, o.currency_display));
    if (display.abrupt())
        return Ok(rstd::move(display));
    constexpr Text signs[] = {"standard"_str, "accounting"_str};
    auto sign = rstd_try(select("currencySign"_str, signs, o.currency_sign));
    if (sign.abrupt())
        return Ok(rstd::move(sign));
    auto unit = rstd_try(string_field("unit"_str));
    if (unit.abrupt())
        return Ok(rstd::move(unit));
    if (!unit.value()->is_Undefined()) {
        o.unit = unit.value()->as_String().value.to_utf8_lossy();
        if (!liintl::valid_unit(o.unit))
            return Ok(context.range_error("invalid unit identifier"_str));
    } else if (o.style == "unit"_str)
        return Ok(context.type_error("unit identifier required"_str));
    constexpr Text units[] = {"short"_str, "narrow"_str, "long"_str};
    auto width = rstd_try(select("unitDisplay"_str, units, o.unit_display));
    if (width.abrupt())
        return Ok(rstd::move(width));
    constexpr Text notations[] = {"standard"_str, "scientific"_str, "engineering"_str,
                                  "compact"_str};
    auto notation = rstd_try(select("notation"_str, notations, o.notation));
    if (notation.abrupt())
        return Ok(rstd::move(notation));
    int low = 0, high = o.style == "percent"_str ? 0 : 3;
    if (o.style == "currency"_str && o.notation == "standard"_str)
        low = high = liintl::currency_digits(o.currency);
    auto digits = rstd_try(intl::digit_options(context, options, o.digits, low, high,
                                               o.notation == "compact"_str, span));
    if (digits.abrupt())
        return Ok(rstd::move(digits));
    constexpr Text widths[] = {"short"_str, "long"_str};
    auto compact = rstd_try(select("compactDisplay"_str, widths, o.compact));
    if (compact.abrupt())
        return Ok(rstd::move(compact));
    if (o.notation == "compact"_str)
        o.grouping = "min2"_str;
    auto grouping = rstd_try(field("useGrouping"_str));
    if (grouping.abrupt())
        return Ok(rstd::move(grouping));
    if (!grouping.value()->is_Undefined()) {
        if (!grouping.value()->to_boolean())
            o.grouping = {};
        else if (grouping.value()->is_Boolean())
            o.grouping = "always"_str;
        else {
            auto saved = context.heap().root(*grouping.value()).unwrap();
            auto converted = rstd_try(coercion::to_string(context, saved.value(), span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            auto &value = converted.value()->as_String().value;
            if (value == text("always"_str))
                o.grouping = "always"_str;
            else if (value == text("min2"_str))
                o.grouping = "min2"_str;
            else if (value == text("auto"_str))
                o.grouping = "auto"_str;
            else if (value != text("true"_str) && value != text("false"_str))
                return Ok(context.range_error("invalid grouping option"_str));
        }
    }
    constexpr Text modes[] = {"auto"_str, "never"_str, "always"_str, "exceptZero"_str,
                              "negative"_str};
    return select("signDisplay"_str, modes, o.sign);
}

template <class Context>
auto resolved(Context &context, const State &state) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = object.value().as_Object().id;
    auto &o = state.options;
    auto set = [&](Text key, Text value) { data(heap, id, key, Value::String(text(value)), true); };
    set("locale"_str, state.locale.to_string());
    set("numberingSystem"_str, o.numbering);
    set("style"_str, o.style);
    if (o.style == "currency"_str) {
        set("currency"_str, o.currency);
        set("currencyDisplay"_str, o.currency_display);
        set("currencySign"_str, o.currency_sign);
    } else if (o.style == "unit"_str) {
        set("unit"_str, o.unit);
        set("unitDisplay"_str, o.unit_display);
    }
    intl::resolved_digits(heap, id, o.digits);
    if (o.grouping.is_empty())
        data(heap, id, "useGrouping"_str, Value::Boolean(false), true);
    else
        set("useGrouping"_str, o.grouping);
    set("notation"_str, o.notation);
    if (o.notation == "compact"_str)
        set("compactDisplay"_str, o.compact);
    set("signDisplay"_str, o.sign);
    intl::resolved_rounding(heap, id, o.digits);
    return normal(object.value());
}

template <class Context>
auto convert(Context &context, Value input, String &out, Span span)
    -> Result<Completion, Diagnostic> {
    auto primitive = rstd_try(coercion::to_primitive(context, input, coercion::Hint::Number, span));
    if (primitive.abrupt())
        return Ok(rstd::move(primitive));
    auto &v = *primitive.value();
    if (v.is_BigInt()) {
        out = v.as_BigInt().value.to_string().to_utf8_lossy();
        return normal(Value{});
    }
    if (v.is_String()) {
        out = number::mathematical_value(v.as_String().value);
        return normal(Value{});
    }
    auto n = rstd_try(coercion::to_number(context, v, span));
    if (n.abrupt())
        return Ok(rstd::move(n));
    double value = n.value()->as_Number().value;
    out = value == 0 && f64(value).is_sign_negative() ? String::make("-0"_str)
                                                      : number::to_string(value).to_utf8_lossy();
    return normal(Value{});
}

template <class Context>
auto render(Context &context, const State &state, Value first, Value second, bool range, bool parts,
            Span span) -> Result<Completion, Diagnostic> {
    if (range && (first.is_Undefined() || second.is_Undefined()))
        return Ok(context.type_error("two numbers required"_str));
    String start, end;
    auto a = rstd_try(convert(context, first, start, span));
    if (a.abrupt())
        return Ok(rstd::move(a));
    if (range) {
        auto b = rstd_try(convert(context, second, end, span));
        if (b.abrupt())
            return Ok(rstd::move(b));
        if (start.as_str() == "NaN"_str || end.as_str() == "NaN"_str)
            return Ok(context.range_error("invalid number range"_str));
    }
    auto result = range ? liintl::format_number_range(state.locale, state.options, start, end)
                        : liintl::format_number(state.locale, state.options, start);
    if (!parts) {
        String formatted;
        for (auto &part : result)
            formatted.push_str(part.value);
        return normal(Value::String(text(formatted)));
    }
    auto &heap = context.heap();
    Vec<Root> roots;
    Vec<Value> values;
    for (auto &part : result) {
        auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = object.value().as_Object().id;
        data(heap, id, "type"_str, Value::String(text(part.type)), true);
        data(heap, id, "value"_str, Value::String(text(part.value)), true);
        if (range)
            data(heap, id, "source"_str, Value::String(text(part.source)), true);
        values.push(object.value());
        roots.push(rstd::move(object));
    }
    auto result_array = rstd_try(array_from_list(context, values.as_slice(), span));
    return normal(result_array.value());
}

template <class Context>
auto to_locale_string(Context &context, Value input, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    State state;
    auto parsed = rstd_try(prepare(context, state, argument(args, 0), argument(args, 1), span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    return render(context, state, input, Value{}, false, false, span);
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0), second = argument(args, 1);
    auto &heap = context.heap();
    if (fn == Fn::NumberFormatSupportedLocalesOf)
        return intl::supported_locales(context, first, second, span,
                                       liintl::supports_number_locale);
    if (fn == Fn::IntlNumberFormat) {
        auto proto = context.intrinsics().number_format_prototype;
        if (!target.is_Undefined()) {
            auto selected = rstd_try(prototype_from_constructor(
                context, target, PrototypeIntrinsic::IntlNumberFormat, span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            proto = selected.value()->as_Object().id;
        }
        auto parent = heap.root(Value::Object(proto)).unwrap();
        State state;
        auto prepared = rstd_try(prepare(context, state, first, second, span));
        if (prepared.abrupt())
            return Ok(rstd::move(prepared));
        auto created = heap.make_number_format(proto, rstd::move(state)).unwrap();
        return intl::chain(context, receiver, target, proto, created.value(), span);
    }
    auto state = heap.number_format(receiver);
    if (!state && (fn == Fn::NumberFormatResolvedOptions || fn == Fn::NumberFormatGetFormat)) {
        auto wrapped = rstd_try(
            intl::unwrap(context, receiver, context.intrinsics().number_format_prototype, span));
        if (wrapped.abrupt())
            return Ok(rstd::move(wrapped));
        receiver = *wrapped.value();
        state = heap.number_format(receiver);
    }
    if (!state)
        return Ok(context.type_error("invalid Intl.NumberFormat receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    if (fn == Fn::NumberFormatResolvedOptions)
        return resolved(context, *state);
    if (fn == Fn::NumberFormatGetFormat)
        return intl::bound_format(context, receiver, state->bound, Fn::NumberFormatFormat, span);
    bool range = fn == Fn::NumberFormatRange || fn == Fn::NumberFormatRangeToParts;
    bool parts = fn == Fn::NumberFormatToParts || fn == Fn::NumberFormatRangeToParts;
    return render(context, *state, first, second, range, parts, span);
}

template <class Context> void initialize(Context &context, ObjectId ns) {
    auto proto = context.intrinsics().number_format_prototype;
    auto id =
        intl::register_constructor(context, ns, proto, Fn::IntlNumberFormat, "NumberFormat"_str, 0);
    auto get = context.make_function(Fn::NumberFormatGetFormat, "get format"_str, 0);
    (void)context.heap()
        .define_accessor_property(proto, {text("format"_str), get.value(), Value{}, false, true})
        .unwrap();
    method(context, id, Fn::NumberFormatSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::NumberFormatResolvedOptions, "resolvedOptions"_str, 0);
    method(context, proto, Fn::NumberFormatToParts, "formatToParts"_str, 1);
    method(context, proto, Fn::NumberFormatRange, "formatRange"_str, 2);
    method(context, proto, Fn::NumberFormatRangeToParts, "formatRangeToParts"_str, 2);
}
} // namespace vecjs::builtins::intl_number
