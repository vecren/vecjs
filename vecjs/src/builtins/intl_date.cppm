module;
#include <rstd/macro.hpp>
export module vecjs:builtins.intl_date;
import :builtins.common;
import :builtins.intl;
import :execution.object.list;
import :core.temporal_iso;
import :core.date;
import liintl;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::intl_date {
using namespace vecjs::temporal;
using Fn = NativeFunction;
using Text = ref<str>;
using Options = liintl::DateTimeOptions;
using State = DateTimeFormatState;
enum class Kind {
    Legacy,
    Date,
    Time,
    DateTime,
    Instant,
    Zoned,
    YearMonth,
    MonthDay,
    DateOnly,
    TimeOnly,
    Both
};
enum class Values { Name, Number, Month, Zone, Style, Cycle, LocaleMatcher, FormatMatcher };
struct Component {
    Text name;
    Text Options::*member;
    Values allowed;
};
inline constexpr Component components[] = {
    {"weekday"_str, &Options::weekday, Values::Name},
    {"era"_str, &Options::era, Values::Name},
    {"year"_str, &Options::year, Values::Number},
    {"month"_str, &Options::month, Values::Month},
    {"day"_str, &Options::day, Values::Number},
    {"dayPeriod"_str, &Options::day_period, Values::Name},
    {"hour"_str, &Options::hour, Values::Number},
    {"minute"_str, &Options::minute, Values::Number},
    {"second"_str, &Options::second, Values::Number},
    {"fractionalSecondDigits"_str, nullptr, Values::Number},
    {"timeZoneName"_str, &Options::time_zone_name, Values::Zone},
};

inline auto choice(const JsString &s, Values values) -> Text {
    constexpr Text names[] = {"narrow"_str, "short"_str, "long"_str};
    constexpr Text numbers[] = {"numeric"_str, "2-digit"_str};
    constexpr Text zone[] = {"short"_str,      "long"_str,         "shortOffset"_str,
                             "longOffset"_str, "shortGeneric"_str, "longGeneric"_str};
    constexpr Text styles[] = {"full"_str, "long"_str, "medium"_str, "short"_str};
    constexpr Text cycles[] = {"h11"_str, "h12"_str, "h23"_str, "h24"_str};
    constexpr Text locale[] = {"lookup"_str, "best fit"_str};
    constexpr Text format[] = {"basic"_str, "best fit"_str};
    auto match = [&](const auto &options) -> Text {
        for (auto v : options)
            if (s.equals_ascii(v))
                return v;
        return {};
    };
    switch (values) {
    case Values::Name:
        return match(names);
    case Values::Month:
        if (auto v = match(names); !v.is_empty())
            return v;
        [[fallthrough]];
    case Values::Number:
        return match(numbers);
    case Values::Zone:
        return match(zone);
    case Values::Style:
        return match(styles);
    case Values::Cycle:
        return match(cycles);
    case Values::LocaleMatcher:
        return match(locale);
    case Values::FormatMatcher:
        return match(format);
    }
    return {};
}

inline auto has_date(const Options &o) -> bool {
    return !o.weekday.is_empty() || !o.year.is_empty() || !o.month.is_empty() || !o.day.is_empty();
}
inline auto has_time(const Options &o) -> bool {
    return !o.hour.is_empty() || !o.minute.is_empty() || !o.second.is_empty() ||
           !o.day_period.is_empty() || o.fractional_second_digits;
}

inline auto zone_string(TimeZone zone) -> String {
    if (zone.name)
        return String::make(zone.name->name());
    vecjs::date::DateText s;
    append_offset(s, zone.fixed_offset);
    return s.finish().to_utf8_lossy();
}

template <class Context>
auto prepare(Context &context, State &state, Value locales, Value options, Span span,
             Kind kind = Kind::Legacy) -> Result<Completion, Diagnostic> {
    Vec<liintl::Locale> requested;
    auto parsed = rstd_try(intl::canonicalize(context, locales, requested, span));
    if (parsed.abrupt())
        return Ok(rstd::move(parsed));
    state.locale = intl::resolve_locale(requested, liintl::supports_date_locale);
    auto &o = state.options;
    auto &locale = state.locale;
    auto &heap = context.heap();
    if (kind != Kind::Legacy && !options.is_Undefined() && !options.is_Object())
        return Ok(context.type_error("expected date-time options"_str));
    if (!options.is_Undefined() && !options.is_Object()) {
        auto boxed = rstd_try(context.to_object(options, span));
        if (boxed.abrupt())
            return Ok(rstd::move(boxed));
        options = *boxed.value();
    }
    auto root = heap.root(options).unwrap();
    auto field = [&](Text key) -> Result<Completion, Diagnostic> {
        if (options.is_Undefined())
            return normal(Value{});
        return context.get(options, text(key), span);
    };
    auto string_field = [&](Text key) -> Result<Completion, Diagnostic> {
        auto v = rstd_try(field(key));
        if (v.abrupt() || v.value()->is_Undefined())
            return Ok(rstd::move(v));
        return coercion::to_string(context, *v.value(), span);
    };
    auto select = [&](Text name, Values choices, Text &result) -> Result<Completion, Diagnostic> {
        auto v = rstd_try(string_field(name));
        if (v.abrupt() || v.value()->is_Undefined())
            return Ok(rstd::move(v));
        result = choice(v.value()->as_String().value, choices);
        if (result.is_empty())
            return Ok(context.range_error("invalid date-time option"_str));
        return normal(Value{});
    };
    Text ignored;
    auto matcher = rstd_try(select("localeMatcher"_str, Values::LocaleMatcher, ignored));
    if (matcher.abrupt())
        return Ok(rstd::move(matcher));
    auto base = locale.base();
    auto calendars = base.preferences("ca"_str);
    if (!calendars.is_empty())
        if (auto id = liintl::calendar_id(calendars[usize()]))
            o.calendar = *id;
    auto systems = base.preferences("nu"_str);
    o.numbering_system = systems.is_empty() ? "latn"_str : systems[usize()];
    auto cycles = base.preferences("hc"_str);
    o.hour_cycle = cycles.is_empty() ? "h23"_str : cycles[usize()];
    constexpr intl::OptionKey keys[] = {{"calendar"_str, "ca"_str},
                                        {"numberingSystem"_str, "nu"_str}};
    for (auto key : keys) {
        auto option = rstd_try(string_field(key.name));
        if (option.abrupt())
            return Ok(rstd::move(option));
        bool present = !option.value()->is_Undefined();
        if (present &&
            !base.set_keyword(key.key, option.value()->as_String().value.to_utf8_lossy()))
            return Ok(context.range_error("invalid Unicode locale type"_str));
        auto extension = locale.keyword(key.key);
        auto value = (present ? base : locale).keyword(key.key);
        if (!value)
            continue;
        bool supported = false;
        if (key.key == "ca"_str) {
            if (auto id = liintl::calendar_id(*value)) {
                o.calendar = *id;
                supported = true;
            }
        } else {
            for (auto system : liintl::numbering_systems)
                if (system == *value) {
                    o.numbering_system = system;
                    supported = true;
                    break;
                }
        }
        if (!supported && present && extension) {
            if (key.key == "ca"_str) {
                if (auto id = liintl::calendar_id(*extension)) {
                    o.calendar = *id;
                    continue;
                }
            } else {
                for (auto system : liintl::numbering_systems)
                    if (system == *extension) {
                        o.numbering_system = system;
                        supported = true;
                        break;
                    }
                if (supported)
                    continue;
            }
        }
        if (extension && (!supported || *extension != *value))
            locale.remove_keyword(key.key);
    }
    auto twelve = rstd_try(field("hour12"_str));
    if (twelve.abrupt())
        return Ok(rstd::move(twelve));
    Text cycle;
    auto hc = rstd_try(select("hourCycle"_str, Values::Cycle, cycle));
    if (hc.abrupt())
        return Ok(rstd::move(hc));
    if (auto v = locale.keyword("hc"_str)) {
        auto valid = choice(text(*v), Values::Cycle);
        if (valid.is_empty() || !twelve.value()->is_Undefined() ||
            (!cycle.is_empty() && cycle != valid))
            locale.remove_keyword("hc"_str);
        else
            o.hour_cycle = valid;
    }
    if (!twelve.value()->is_Undefined())
        o.hour_cycle =
            twelve.value()->to_boolean()
                ? (locale.language() == "ja"_str || o.hour_cycle == "h11"_str ? "h11"_str
                                                                              : "h12"_str)
                : (o.hour_cycle == "h24"_str ? "h24"_str : "h23"_str);
    else if (!cycle.is_empty())
        o.hour_cycle = cycle;
    auto zone = rstd_try(string_field("timeZone"_str));
    if (zone.abrupt())
        return Ok(rstd::move(zone));
    if (!zone.value()->is_Undefined()) {
        if (kind == Kind::Zoned)
            return Ok(context.type_error("timeZone conflicts with ZonedDateTime"_str));
        auto parsed_zone = parse_zone(zone.value()->as_String().value, true);
        if (!parsed_zone)
            return Ok(context.range_error("invalid time zone"_str));
        state.zone = *parsed_zone;
    }
    bool explicit_components = false;
    for (auto c : components) {
        if (c.member) {
            auto result = rstd_try(select(c.name, c.allowed, o.*c.member));
            if (result.abrupt())
                return Ok(rstd::move(result));
            explicit_components |= !(o.*c.member).is_empty();
        } else {
            auto v = rstd_try(field(c.name));
            if (v.abrupt())
                return Ok(rstd::move(v));
            if (!v.value()->is_Undefined()) {
                auto number = rstd_try(coercion::to_number(context, *v.value(), span));
                if (number.abrupt())
                    return Ok(rstd::move(number));
                auto n = number.value()->as_Number().value;
                if (!(n >= 1 && n <= 3))
                    return Ok(context.range_error("invalid fractionalSecondDigits"_str));
                o.fractional_second_digits = unsigned(n);
                explicit_components = true;
            }
        }
    }
    auto format = rstd_try(select("formatMatcher"_str, Values::FormatMatcher, ignored));
    if (format.abrupt())
        return Ok(rstd::move(format));
    auto ds = rstd_try(select("dateStyle"_str, Values::Style, o.date_style));
    if (ds.abrupt())
        return Ok(rstd::move(ds));
    auto ts = rstd_try(select("timeStyle"_str, Values::Style, o.time_style));
    if (ts.abrupt())
        return Ok(rstd::move(ts));
    if (!o.date_style.is_empty() || !o.time_style.is_empty()) {
        if (explicit_components ||
            (!o.date_style.is_empty() && (kind == Kind::Time || kind == Kind::TimeOnly)) ||
            (!o.time_style.is_empty() && (kind == Kind::Date || kind == Kind::DateOnly ||
                                          kind == Kind::MonthDay || kind == Kind::YearMonth)))
            return Ok(context.type_error("conflicting date-time styles and components"_str));
    }
    return normal(Value{});
}

inline auto adjusted(Options o, Kind kind) -> Option<Options> {
    o.year_month = kind == Kind::YearMonth;
    o.month_day = kind == Kind::MonthDay;
    bool only_date = kind == Kind::Date || o.year_month || o.month_day;
    bool only_time = kind == Kind::Time;
    o.plain = only_date || only_time || kind == Kind::DateTime;
    if (o.plain)
        o.time_zone_name = {};
    bool styled = !o.date_style.is_empty() || !o.time_style.is_empty();
    bool explicit_fields = has_date(o) || has_time(o);
    if (only_date) {
        o.hour = o.minute = o.second = o.day_period = o.time_style = {};
        o.fractional_second_digits = 0;
        if (o.year_month || o.month_day)
            o.weekday = {};
        if (o.year_month)
            o.day = {};
        if (o.month_day)
            o.era = o.year = {};
    } else if (only_time) {
        o.weekday = o.year = o.month = o.day = o.era = o.date_style = {};
    }
    if (styled) {
        if (o.date_style.is_empty() && o.time_style.is_empty())
            return None();
    } else if (kind == Kind::DateOnly && !has_date(o)) {
        o.year = o.month = o.day = "numeric"_str;
    } else if (kind == Kind::TimeOnly && !has_time(o)) {
        o.hour = o.minute = o.second = "numeric"_str;
    } else if (!has_date(o) && !has_time(o)) {
        if (explicit_fields)
            return None();
        if (!only_time && kind != Kind::TimeOnly) {
            if (!o.month_day)
                o.year = "numeric"_str;
            o.month = "numeric"_str;
            if (!o.year_month)
                o.day = "numeric"_str;
        }
        if (!only_date && kind != Kind::Legacy && kind != Kind::DateOnly)
            o.hour = o.minute = o.second = "numeric"_str;
        if (kind == Kind::Zoned && o.time_zone_name.is_empty())
            o.time_zone_name = "short"_str;
    }
    return Some(o);
}

template <class Context>
auto resolved(Context &context, const State &state) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = object.value().as_Object().id;
    auto set = [&](Text name, Text value) {
        if (!value.is_empty())
            data(heap, id, name, Value::String(text(value)), true);
    };
    auto o = adjusted(state.options, Kind::Legacy).unwrap();
    auto tag = state.locale.base();
    constexpr Text keys[] = {"ca"_str, "hc"_str, "nu"_str};
    for (auto key : keys)
        if (auto value = state.locale.keyword(key))
            tag.set_keyword(key, *value);
    set("locale"_str, tag.to_string());
    set("calendar"_str, liintl::calendar_name(o.calendar));
    set("numberingSystem"_str, o.numbering_system);
    set("timeZone"_str, zone_string(state.zone));
    if (!o.hour.is_empty() || !o.time_style.is_empty()) {
        set("hourCycle"_str, o.hour_cycle);
        auto hour12 = o.hour_cycle == "h11"_str || o.hour_cycle == "h12"_str;
        data(heap, id, "hour12"_str, Value::Boolean(hour12), true);
    }
    for (auto c : components) {
        if (c.member)
            set(c.name, o.*c.member);
        else if (o.fractional_second_digits)
            data(heap, id, c.name, Value::Number(o.fractional_second_digits), true);
    }
    set("dateStyle"_str, o.date_style);
    set("timeStyle"_str, o.time_style);
    return normal(object.value());
}

struct Input {
    Kind kind{Kind::Legacy};
    PlainDateTime local{};
    TimeZone zone{};
    Integer offset{};
    bool invalid{}, prohibited{};
    void instant(Instant value, TimeZone z) {
        zone = z;
        offset = z.offset_at(value);
        local = value.local(offset);
    }
};

template <class Context>
auto convert(Context &context, Value value, const State &state, Input &input, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    input.zone = state.zone;
    if (auto d = heap.plain_date_value(value)) {
        input.kind = Kind::Date;
        input.local.date = *d;
    } else if (auto d = heap.plain_date_time_value(value)) {
        input.kind = Kind::DateTime;
        input.local = *d;
    } else if (auto t = heap.plain_time_value(value)) {
        input.kind = Kind::Time;
        input.local.time = *t;
    } else if (auto ym = heap.plain_year_month_value(value)) {
        input.kind = Kind::YearMonth;
        input.local.date = ym->value;
    } else if (auto md = heap.plain_month_day_value(value)) {
        input.kind = Kind::MonthDay;
        input.local.date = md->value;
    } else if (auto i = heap.instant_value(value)) {
        input.kind = Kind::Instant;
        input.instant(*i, state.zone);
    } else if (auto z = heap.zoned_date_time_value(value)) {
        input.prohibited = input.kind != Kind::Zoned;
        input.kind = Kind::Zoned;
        input.instant(z->instant, z->zone);
        input.local.date.calendar = z->calendar;
    } else {
        double millis;
        if (value.is_Undefined()) {
            auto now = rstd::time::SystemTime::now().as_unix_time();
            millis = double(now.seconds.to_primitive()) * 1000 +
                     now.nanoseconds.to_primitive() / 1000000;
        } else {
            auto n = rstd_try(coercion::to_number(context, value, span));
            if (n.abrupt())
                return Ok(rstd::move(n));
            millis = vecjs::date::time_clip(n.value()->as_Number().value);
        }
        auto instant = Instant::from_milliseconds(millis);
        if (instant)
            input.instant(*instant, state.zone);
        else
            input.invalid = true;
    }
    return normal(Value{});
}

inline auto parts(const State &state, const Input &input) -> Option<Vec<liintl::Part>> {
    auto o = adjusted(state.options, input.kind);
    if (!o)
        return None();
    auto zone =
        input.zone.name ? String::make(input.zone.name->primary_name()) : zone_string(input.zone);
    liintl::DateTimeInput point{input.local.date.days, input.local.time.ns, zone.as_str(),
                                int(input.offset / second)};
    return Some(liintl::format_datetime(state.locale, point, *o));
}

template <class Context>
auto render(Context &context, const State &state, const Input &first, bool as_parts, Span span,
            const Input *end = nullptr) -> Result<Completion, Diagnostic> {
    if (end && end->kind != first.kind)
        return Ok(context.type_error("date range endpoints have different types"_str));
    if (first.prohibited)
        return Ok(context.type_error("use ZonedDateTime.toLocaleString for zoned dates"_str));
    auto compatible = [&](const Input &input) {
        auto id = input.local.date.calendar;
        return id == state.options.calendar ||
               (id == CalendarId::Iso && input.kind != Kind::YearMonth &&
                input.kind != Kind::MonthDay);
    };
    if (first.invalid || (end && end->invalid))
        return Ok(context.range_error("invalid date-time"_str));
    if (!compatible(first) || (end && !compatible(*end)))
        return Ok(context.range_error("calendar does not match the formatter"_str));
    auto output = parts(state, first);
    if (!output)
        return Ok(context.type_error("formatter has no compatible date-time fields"_str));
    liintl::DateRange range;
    if (end) {
        auto other = parts(state, *end);
        if (!other)
            return Ok(context.type_error("formatter has no compatible date-time fields"_str));
        range = liintl::date_range(state.locale, state.options, rstd::move(*output),
                                   rstd::move(*other));
        *output = rstd::move(range.pieces);
    }
    if (!as_parts)
        return normal(Value::String(text(liintl::format_parts(*output))));
    auto &heap = context.heap();
    Vec<Root> roots;
    Vec<Value> values;
    for (usize i{}; i < output->len(); ++i) {
        const auto &part = (*output)[i];
        auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = object.value().as_Object().id;
        data(heap, id, "type"_str, Value::String(text(part.type)), true);
        data(heap, id, "value"_str, Value::String(text(part.value)), true);
        if (end) {
            auto label = range.source(i);
            data(heap, id, "source"_str, Value::String(text(label)), true);
        }
        values.push(object.value());
        roots.push(rstd::move(object));
    }
    auto array = rstd_try(array_from_list(context, values.as_slice(), span));
    return normal(array.value());
}

template <class Context>
auto to_locale_string(Context &context, Value receiver, slice<Value> args, Kind kind, Span span)
    -> Result<Completion, Diagnostic> {
    State state;
    auto read = rstd_try(prepare(context, state, argument(args, 0), argument(args, 1), span, kind));
    if (read.abrupt())
        return Ok(rstd::move(read));
    Input input{kind};
    auto converted = rstd_try(convert(context, receiver, state, input, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    return render(context, state, input, false, span);
}

template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto a = argument(args, 0), b = argument(args, 1);
    auto &heap = context.heap();
    if (fn == Fn::DateTimeFormatSupportedLocalesOf)
        return intl::supported_locales(context, a, b, span, liintl::supports_date_locale);
    if (fn == Fn::IntlDateTimeFormat) {
        auto proto = context.intrinsics().date_time_format_prototype;
        if (!target.is_Undefined()) {
            auto selected = rstd_try(prototype_from_constructor(
                context, target, PrototypeIntrinsic::IntlDateTimeFormat, span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            proto = selected.value()->as_Object().id;
        }
        auto parent = heap.root(Value::Object(proto)).unwrap();
        State state;
        auto result = rstd_try(prepare(context, state, a, b, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        auto created = heap.make_date_time_format(proto, rstd::move(state)).unwrap();
        return intl::chain(context, receiver, target, proto, created.value(), span);
    }
    auto state = heap.date_time_format(receiver);
    if (!state && (fn == Fn::DateTimeFormatResolvedOptions || fn == Fn::DateTimeFormatGetFormat)) {
        auto wrapped = rstd_try(
            intl::unwrap(context, receiver, context.intrinsics().date_time_format_prototype, span));
        if (wrapped.abrupt())
            return Ok(rstd::move(wrapped));
        receiver = *wrapped.value();
        state = heap.date_time_format(receiver);
    }
    auto retained = heap.root(receiver).unwrap();
    if (!state)
        return Ok(context.type_error("incompatible Intl.DateTimeFormat receiver"_str));
    if (fn == Fn::DateTimeFormatResolvedOptions)
        return resolved(context, *state);
    if (fn == Fn::DateTimeFormatGetFormat)
        return intl::bound_format(context, receiver, state->bound, Fn::DateTimeFormatFormat, span);
    bool range = fn == Fn::DateTimeFormatRange || fn == Fn::DateTimeFormatRangeToParts;
    if (range && (a.is_Undefined() || b.is_Undefined()))
        return Ok(context.type_error("two dates required"_str));
    Input first, end;
    auto x = rstd_try(convert(context, a, *state, first, span));
    if (x.abrupt())
        return Ok(rstd::move(x));
    if (range) {
        auto y = rstd_try(convert(context, b, *state, end, span));
        if (y.abrupt())
            return Ok(rstd::move(y));
    }
    return render(context, *state, first,
                  fn == Fn::DateTimeFormatToParts || fn == Fn::DateTimeFormatRangeToParts, span,
                  range ? &end : nullptr);
}

template <class Context> void initialize(Context &context, ObjectId ns) {
    auto &heap = context.heap();
    auto proto = context.intrinsics().date_time_format_prototype;
    auto id = intl::register_constructor(context, ns, proto, Fn::IntlDateTimeFormat,
                                         "DateTimeFormat"_str, 0);
    auto get = context.make_function(Fn::DateTimeFormatGetFormat, "get format"_str, 0);
    (void)heap
        .define_accessor_property(proto, {text("format"_str), get.value(), Value{}, false, true})
        .unwrap();
    method(context, id, Fn::DateTimeFormatSupportedLocalesOf, "supportedLocalesOf"_str, 1);
    method(context, proto, Fn::DateTimeFormatResolvedOptions, "resolvedOptions"_str, 0);
    method(context, proto, Fn::DateTimeFormatToParts, "formatToParts"_str, 1);
    method(context, proto, Fn::DateTimeFormatRange, "formatRange"_str, 2);
    method(context, proto, Fn::DateTimeFormatRangeToParts, "formatRangeToParts"_str, 2);
}
} // namespace vecjs::builtins::intl_date
