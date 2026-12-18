module;
#include <rstd/macro.hpp>

export module vecjs:builtins.intl;
import :builtins.common;
import :execution.object.list;
import :core.value.number;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl {
using Fn = NativeFunction;
using liintl::Locale;

template <class Context>
auto chain(Context &context, Value receiver, Value target, ObjectId prototype, Value created,
           Span span) -> Result<Completion, Diagnostic> {
    if (!target.is_Undefined() || !receiver.is_Object())
        return normal(created);
    auto root = context.heap().root(created).unwrap();
    auto check = rstd_try(has_prototype(context, receiver, prototype, span));
    if (check.abrupt())
        return Ok(rstd::move(check));
    if (!check.value()->as_Boolean().value)
        return normal(created);
    return define(context, receiver.as_Object().id, context.intrinsics().intl_fallback,
                  {.value = Some(Value(created)),
                   .writable = Some(false),
                   .enumerable = Some(false),
                   .configurable = Some(false)},
                  span);
}

template <class Context>
auto unwrap(Context &context, Value receiver, ObjectId prototype, Span span)
    -> Result<Completion, Diagnostic> {
    auto check = rstd_try(has_prototype(context, receiver, prototype, span));
    if (check.abrupt())
        return Ok(rstd::move(check));
    if (!check.value()->as_Boolean().value)
        return normal(Value{});
    return context.get(receiver, context.intrinsics().intl_fallback, span);
}

template <class Context>
auto bound_format(Context &context, Value receiver, Value &slot, NativeFunction function, Span span,
                  unsigned length = 1) -> Result<Completion, Diagnostic> {
    if (slot.is_Undefined()) {
        auto original = context.make_function(function, ""_str, length);
        auto bound = context.heap().make_bound_function(original.value(), receiver, {}).unwrap();
        auto copied = rstd_try(
            copy_name_and_length(context, bound.value(), original.value(), ""_str, {}, span));
        if (copied.abrupt())
            return Ok(rstd::move(copied));
        slot = bound.value();
    }
    return normal(slot);
}

template <class Context, rstd::size_t N>
auto string_option(Context &context, Value options, ref<str> name, const ref<str> (&allowed)[N],
                   ref<str> &out, Span span) -> Result<Completion, Diagnostic> {
    if (options.is_Undefined())
        return normal(Value{});
    auto field = rstd_try(context.get(options, text(name), span));
    if (field.abrupt() || field.value()->is_Undefined())
        return Ok(rstd::move(field));
    auto root = context.heap().root(*field.value()).unwrap();
    auto value = rstd_try(coercion::to_string(context, root.value(), span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    for (auto choice : allowed) {
        if (value.value()->as_String().value == text(choice)) {
            out = choice;
            return normal(Value{});
        }
    }
    return Ok(context.range_error("invalid internationalization option"_str));
}

inline auto optional_string(ref<str> name) -> Value {
    return name.is_empty() ? Value{} : Value::String(text(name));
}

template <class Context>
auto read_tag(Context &context, Value input, Option<Locale> &out, Span span)
    -> Result<Completion, Diagnostic> {
    if (auto locale = context.heap().locale(input)) {
        out = Some(locale->clone());
        return normal(Value{});
    }
    if (!input.is_String() && !input.is_Object())
        return Ok(context.type_error("expected a language tag"_str));
    auto converted = rstd_try(coercion::to_string(context, input, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    out = Locale::parse(converted.value()->as_String().value.to_utf8_lossy());
    if (!out)
        return Ok(context.range_error("invalid language tag"_str));
    return normal(Value{});
}

template <class Context>
auto canonicalize(Context &context, Value locales, Vec<Locale> &out, Span span)
    -> Result<Completion, Diagnostic> {
    if (locales.is_Undefined())
        return normal(Value{});
    Vec<String> names;
    auto add = [&](Value value) -> Result<Completion, Diagnostic> {
        Option<Locale> tag;
        auto parsed = rstd_try(read_tag(context, value, tag, span));
        if (parsed.abrupt())
            return Ok(rstd::move(parsed));
        auto name = tag->to_string();
        for (const auto &item : names)
            if (name.as_str() == item.as_str())
                return normal(Value{});
        names.push(rstd::move(name));
        out.push(rstd::move(*tag));
        return normal(Value{});
    };
    if (locales.is_String() || context.heap().locale(locales))
        return add(locales);
    auto boxed = rstd_try(context.to_object(locales, span));
    if (boxed.abrupt())
        return Ok(rstd::move(boxed));
    auto object = context.heap().root(*boxed.value()).unwrap();
    auto length = rstd_try(coercion::length_of_array_like(context, object.value(), span));
    if (length.abrupt())
        return Ok(rstd::move(length));
    for (double index = 0; index < length.value()->as_Number().value; ++index) {
        rstd_try(context.tick(span));
        auto key = number::to_string(index);
        auto has = rstd_try(context.has(object.value(), key, span));
        if (has.abrupt())
            return Ok(rstd::move(has));
        if (!has.value()->as_Boolean().value)
            continue;
        auto item = rstd_try(context.get(object.value(), key, span));
        if (item.abrupt())
            return Ok(rstd::move(item));
        auto retained = context.heap().root(*item.value()).unwrap();
        auto result = rstd_try(add(retained.value()));
        if (result.abrupt())
            return Ok(rstd::move(result));
    }
    return normal(Value{});
}

template <class Supports>
auto resolve_locale(const Vec<Locale> &requested, Supports supports) -> Locale {
    for (auto &locale : requested)
        if (auto match = locale.match(supports))
            return rstd::move(*match);
    return Locale::parse("en-US"_str).unwrap();
}

template <class Context, class Supports>
auto supported_locales(Context &context, Value locales, Value options, Span span, Supports supports)
    -> Result<Completion, Diagnostic> {
    Vec<Locale> requested;
    auto parsed = rstd_try(canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Undefined()) {
        auto boxed = rstd_try(context.to_object(options, span));
        if (boxed.abrupt())
            return Ok(rstd::move(boxed));
        auto root = context.heap().root(*boxed.value()).unwrap();
        auto property = rstd_try(context.get(root.value(), text("localeMatcher"_str), span));
        if (property.abrupt())
            return Ok(rstd::move(property));
        if (!property.value()->is_Undefined()) {
            auto mode = rstd_try(coercion::to_string(context, *property.value(), span));
            if (mode.abrupt())
                return Ok(rstd::move(mode));
            auto &name = mode.value()->as_String().value;
            if (name != text("lookup"_str) && name != text("best fit"_str))
                return Ok(context.range_error("invalid localeMatcher"_str));
        }
    }
    Vec<Value> values;
    for (auto &locale : requested)
        if (locale.match(supports))
            values.push(Value::String(text(locale.to_string())));
    auto array = rstd_try(array_from_list(context, values.as_slice(), span));
    return normal(array.value());
}

struct OptionKey {
    ref<str> name;
    ref<str> key;
};
inline constexpr OptionKey locale_keys[] = {
    {"calendar"_str, "ca"_str},        {"collation"_str, "co"_str},
    {"firstDayOfWeek"_str, "fw"_str},  {"hourCycle"_str, "hc"_str},
    {"caseFirst"_str, "kf"_str},       {"numeric"_str, "kn"_str},
    {"numberingSystem"_str, "nu"_str},
};

template <class Context>
auto locale_options(Context &context, Locale &locale, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    auto read = [&](ref<str> name, auto update) -> Result<Completion, Diagnostic> {
        auto entry = rstd_try(context.get(options, text(name), span));
        if (entry.abrupt() || entry.value()->is_Undefined())
            return Ok(rstd::move(entry));
        auto value = context.heap().root(*entry.value()).unwrap();
        if (name == "numeric"_str) {
            locale.set_keyword("kn"_str, value.value().to_boolean() ? "true"_str : "false"_str);
            return normal(Value{});
        }
        auto converted = rstd_try(coercion::to_string(context, value.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto str = converted.value()->as_String().value.to_utf8_lossy();
        if (!update(str.as_str()))
            return Ok(context.range_error("invalid locale option"_str));
        return normal(Value{});
    };
    struct BaseOption {
        ref<str> name;
        bool (Locale::*set)(ref<str>);
    };
    constexpr BaseOption base[] = {
        {"language"_str, &Locale::set_language},
        {"script"_str, &Locale::set_script},
        {"region"_str, &Locale::set_region},
        {"variants"_str, &Locale::set_variants},
    };
    for (auto field : base) {
        auto result =
            rstd_try(read(field.name, [&](ref<str> value) { return (locale.*field.set)(value); }));
        if (result.abrupt())
            return Ok(rstd::move(result));
    }
    locale.canonicalize();
    for (auto field : locale_keys) {
        auto result = rstd_try(read(field.name, [&](ref<str> value) {
            if (field.key == "hc"_str && value != "h11"_str && value != "h12"_str &&
                value != "h23"_str && value != "h24"_str)
                return false;
            if (field.key == "kf"_str && value != "upper"_str && value != "lower"_str &&
                value != "false"_str)
                return false;
            return locale.set_keyword(field.key, value);
        }));
        if (result.abrupt())
            return Ok(rstd::move(result));
    }
    return normal(Value{});
}

template <class Context>
auto construct(Context &context, Value target, Value tag, Value options, Span span)
    -> Result<Completion, Diagnostic> {
    if (target.is_Undefined())
        return Ok(context.type_error("Intl.Locale requires new"_str));
    auto proto =
        rstd_try(prototype_from_constructor(context, target, PrototypeIntrinsic::IntlLocale, span));
    if (proto.abrupt())
        return Ok(rstd::move(proto));
    auto parent = context.heap().root(*proto.value()).unwrap();
    Option<Locale> locale;
    auto parsed = rstd_try(read_tag(context, tag, locale, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    if (!options.is_Undefined()) {
        auto boxed = rstd_try(context.to_object(options, span));
        if (boxed.abrupt())
            return Ok(rstd::move(boxed));
        auto root = context.heap().root(*boxed.value()).unwrap();
        auto result = rstd_try(locale_options(context, *locale, root.value(), span));
        if (result.abrupt())
            return Ok(rstd::move(result));
    }
    return normal(context.heap()
                      .make_locale(parent.value().as_Object().id, rstd::move(*locale))
                      .unwrap()
                      .value());
}

template <class Context>
auto supported(Context &context, Value input, Vec<Value> &result, Span span)
    -> Result<Completion, Diagnostic> {
    auto converted = rstd_try(coercion::to_string(context, input, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto &key = converted.value()->as_String().value;
    auto add = [&](const auto &values) {
        for (auto value : values)
            result.push(Value::String(text(value)));
    };
    if (key == text("calendar"_str))
        add(liintl::calendar_names);
    else if (key == text("timeZone"_str))
        add(liintl::primary_time_zones());
    else if (key == text("currency"_str))
        add(liintl::currency_codes);
    else if (key == text("collation"_str))
        add(liintl::supported_collations);
    else if (key == text("numberingSystem"_str))
        add(liintl::numbering_systems);
    else if (key == text("unit"_str)) {
        add(liintl::number_units);
    } else
        return Ok(context.range_error("invalid Intl key"_str));
    return normal(Value{});
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value new_target, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = argument(args, 0);
    if (fn == Fn::IntlLocale)
        return construct(context, new_target, first, argument(args, 1), span);
    auto &heap = context.heap();
    Vec<Value> values;
    if (fn == Fn::IntlGetCanonicalLocales) {
        Vec<Locale> locales;
        auto result = rstd_try(canonicalize(context, first, locales, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        for (auto &locale : locales)
            values.push(Value::String(text(locale.to_string())));
    } else if (fn == Fn::IntlSupportedValuesOf) {
        auto result = rstd_try(supported(context, first, values, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
    } else {
        auto locale = heap.locale(receiver);
        if (!locale)
            return Ok(context.type_error("invalid Intl.Locale receiver"_str));
        if (fn >= Fn::LocaleCalendar && fn <= Fn::LocaleNumberingSystem) {
            auto key = locale_keys[unsigned(fn) - unsigned(Fn::LocaleCalendar)].key;
            auto value = locale->keyword(key);
            if (fn == Fn::LocaleNumeric)
                return normal(Value::Boolean(value && value->is_empty()));
            return normal(value ? Value::String(text(*value)) : Value{});
        }
        switch (fn) {
        case Fn::LocaleToString:
            return normal(Value::String(text(locale->to_string())));
        case Fn::LocaleBaseName:
            return normal(Value::String(text(locale->base_name())));
        case Fn::LocaleLanguage:
            return normal(optional_string(locale->language()));
        case Fn::LocaleScript:
            return normal(optional_string(locale->script()));
        case Fn::LocaleRegion:
            return normal(optional_string(locale->region()));
        case Fn::LocaleVariants:
            return normal(optional_string(locale->variants()));
        case Fn::LocaleMaximize:
        case Fn::LocaleMinimize:
            return normal(
                heap.make_locale(context.intrinsics().locale_prototype,
                                 fn == Fn::LocaleMaximize ? locale->maximize() : locale->minimize())
                    .unwrap()
                    .value());
        case Fn::LocaleGetTextInfo:
        case Fn::LocaleGetWeekInfo: {
            auto obj = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
            auto id = obj.value().as_Object().id;
            if (fn == Fn::LocaleGetTextInfo) {
                data(heap, id, "direction"_str, optional_string(locale->direction()), true);
            } else {
                auto w = locale->week_info();
                data(heap, id, "firstDay"_str, Value::Number(w.first_day), true);
                for (int d = 1; d <= 7; ++d) {
                    if (w.weekend_start <= w.weekend_end
                            ? d >= w.weekend_start && d <= w.weekend_end
                            : d >= w.weekend_start || d <= w.weekend_end)
                        values.push(Value::Number(d));
                }
                auto weekend = rstd_try(array_from_list(context, values.as_slice(), span));
                data(heap, id, "weekend"_str, weekend.value(), true);
            }
            return normal(obj.value());
        }
        case Fn::LocaleGetTimeZones:
            if (locale->region().is_empty())
                return normal(Value{});
            for (auto name : liintl::primary_time_zones()) {
                auto zone = liintl::TimeZoneId::parse(name);
                if (zone && zone->region() == locale->region())
                    values.push(Value::String(text(name)));
            }
            break;
        default: {
            constexpr ref<str> keys[] = {"ca"_str, "co"_str, "hc"_str, "nu"_str};
            auto key = keys[unsigned(fn) - unsigned(Fn::LocaleGetCalendars)];
            auto preferred = fn == Fn::LocaleGetCollations && !locale->keyword(key)
                                 ? liintl::available_collations(*locale)
                                 : locale->preferences(key);
            for (auto value : preferred)
                values.push(Value::String(text(value)));
        }
        }
    }
    auto array = rstd_try(array_from_list(context, values.as_slice(), span));
    return normal(array.value());
}

template <class Context>
auto register_constructor(Context &context, ObjectId owner, ObjectId proto, Fn fn, ref<str> name,
                          unsigned length) -> ObjectId {
    auto &heap = context.heap();
    auto ctor = context.make_function(fn, name, length);
    auto id = ctor.value().as_Object().id;
    data(heap, owner, name, ctor.value());
    (void)heap
        .define_data_property(id,
                              {text("prototype"_str), Value::Object(proto), false, false, false})
        .unwrap();
    data(heap, proto, "constructor"_str, ctor.value());
    auto tag = rstd::format("Intl.{}", name);
    (void)heap
        .define_data_property(proto, {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                      Value::String(text(tag)), false, false, true})
        .unwrap();
    return id;
}

template <class Context> auto initialize(Context &context, ObjectId global) -> Root {
    auto &heap = context.heap();
    auto intl = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto owner = intl.value().as_Object().id;
    data(heap, global, "Intl"_str, intl.value());
    (void)heap
        .define_data_property(owner, {JsSymbol::well_known(WellKnownSymbol::ToStringTag),
                                      Value::String(text("Intl"_str)), false, false, true})
        .unwrap();
    method(context, owner, Fn::IntlGetCanonicalLocales, "getCanonicalLocales"_str, 1);
    method(context, owner, Fn::IntlSupportedValuesOf, "supportedValuesOf"_str, 1);
    auto proto = context.intrinsics().locale_prototype;
    register_constructor(context, owner, proto, Fn::IntlLocale, "Locale"_str, 1);
    unsigned index = unsigned(Fn::LocaleBaseName);
    auto accessor = [&](ref<str> name) {
        auto label = rstd::format("get {}", name);
        auto get = context.make_function(static_cast<Fn>(index++), label.as_str(), 0);
        (void)heap.define_accessor_property(proto, {text(name), get.value(), Value{}, false, true})
            .unwrap();
    };
    constexpr ref<str> base[] = {"baseName"_str, "language"_str, "script"_str, "region"_str,
                                 "variants"_str};
    for (auto name : base)
        accessor(name);
    for (auto key : locale_keys)
        accessor(key.name);
    constexpr ref<str> names[] = {
        "getCalendars"_str, "getCollations"_str, "getHourCycles"_str, "getNumberingSystems"_str,
        "getTextInfo"_str,  "getTimeZones"_str,  "getWeekInfo"_str,   "maximize"_str,
        "minimize"_str,     "toString"_str,
    };
    for (auto name : names)
        method(context, proto, static_cast<Fn>(index++), name, 0);
    return intl;
}
} // namespace vecjs::builtins::intl
