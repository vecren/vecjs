module;
#include <rstd/macro.hpp>
export module vecjs:builtins.temporal_reference;
import :builtins.temporal_date;
import :builtins.temporal_duration;
import :builtins.temporal_fields;
import :builtins.common;
import :builtins.intl_date;
import :core.temporal_calendar;
import :core.date;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::temporal::reference {
using namespace vecjs::temporal;

template <class Context>
auto create(Context &context, bool ym, ReferenceDate value, Value target = {}, Span span = {})
    -> Result<Completion, Diagnostic> {
    auto proto = ym ? context.intrinsics().plain_year_month_prototype
                    : context.intrinsics().plain_month_day_prototype;
    if (!target.is_Undefined()) {
        auto selected =
            rstd_try(prototype_from_constructor(context, target,
                                                ym ? PrototypeIntrinsic::TemporalPlainYearMonth
                                                   : PrototypeIntrinsic::TemporalPlainMonthDay,
                                                span));
        if (selected.abrupt())
            return Ok(rstd::move(selected));
        proto = selected.value()->as_Object().id;
    }
    auto result = ym ? context.heap().make_plain_year_month(value, proto)
                     : context.heap().make_plain_month_day(value, proto);
    return normal(result.unwrap().value());
}
template <class Context>
auto invoke(Context &context, Fn fn, Value receiver, slice<Value> args, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    bool ym = fn < Fn::TemporalPlainMonthDay || fn == Fn::PlainDateToPlainYearMonth;
    auto first = argument(args, 0), options = argument(args, 1);
    if (fn == Fn::PlainDateToPlainYearMonth || fn == Fn::PlainDateToPlainMonthDay) {
        auto date = context.heap().plain_date_value(receiver);
        if (!date)
            return Ok(context.type_error("expected a PlainDate"_str));
        auto ref = ReferenceDate::from_date(*date, ym);
        if (!ref)
            return Ok(context.range_error("invalid reference date"_str));
        return create(context, ym, *ref);
    }
    if (fn == Fn::TemporalPlainYearMonth || fn == Fn::TemporalPlainMonthDay) {
        if (target.is_Undefined())
            return Ok(context.type_error("Temporal constructor requires new"_str));
        double parts[2];
        for (unsigned i = 0; i < 2; ++i) {
            auto field = rstd_try(fields::integer(context, argument(args, i), parts[i], span));
            if (field.abrupt())
                return Ok(rstd::move(field));
        }
        CalendarId id = CalendarId::Iso;
        auto cal = argument(args, 2);
        if (!cal.is_Undefined()) {
            auto check = rstd_try(fields::calendar(context, cal, true, id));
            if (check.abrupt())
                return Ok(rstd::move(check));
        }
        double reference = ym ? 1 : 1972;
        if (!argument(args, 3).is_Undefined()) {
            auto read = rstd_try(fields::integer(context, argument(args, 3), reference, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
        }
        Option<ReferenceDate> value;
        if (ym)
            value = ReferenceDate::year_month(parts[0], parts[1], reference);
        else if (auto date = PlainDate::from_fields(reference, parts[0], parts[1], false))
            value = Some(ReferenceDate{*date});
        if (!value)
            return Ok(context.range_error("invalid ISO reference date"_str));
        value->value.calendar = id;
        return create(context, ym, *value, target, span);
    }
    auto kind = ym ? fields::Target::YearMonth : fields::Target::MonthDay;
    fields::Prepared other{};
    if (fn == Fn::PlainYearMonthFrom || fn == Fn::PlainMonthDayFrom ||
        fn == Fn::PlainYearMonthCompare) {
        bool compare = fn == Fn::PlainYearMonthCompare;
        auto a = rstd_try(fields::prepare(context, first, compare ? Value{} : options, other, span,
                                          kind, fields::Use::From));
        if (a.abrupt())
            return Ok(rstd::move(a));
        if (!compare)
            return create(context, ym, {other.local.date});
        auto left = other.local.date.days;
        auto b = rstd_try(
            fields::prepare(context, options, Value{}, other, span, kind, fields::Use::From));
        if (b.abrupt())
            return Ok(rstd::move(b));
        auto right = other.local.date.days;
        return normal(Value::Number(left == right ? 0 : left < right ? -1 : 1));
    }
    auto value = ym ? context.heap().plain_year_month_value(receiver)
                    : context.heap().plain_month_day_value(receiver);
    if (!value)
        return Ok(context.type_error("incompatible Temporal receiver"_str));
    auto id = value->value.calendar;
    switch (fn) {
    case Fn::PlainYearMonthCalendarId:
        return plain_date::property(value->value, Fn::PlainDateCalendarId);
    case Fn::PlainYearMonthEra:
        return plain_date::property(value->value, Fn::PlainDateEra);
    case Fn::PlainYearMonthEraYear:
        return plain_date::property(value->value, Fn::PlainDateEraYear);
    case Fn::PlainYearMonthYear:
        return plain_date::property(value->value, Fn::PlainDateYear);
    case Fn::PlainYearMonthMonth:
        return plain_date::property(value->value, Fn::PlainDateMonth);
    case Fn::PlainYearMonthMonthCode:
        return plain_date::property(value->value, Fn::PlainDateMonthCode);
    case Fn::PlainYearMonthDaysInMonth:
        return plain_date::property(value->value, Fn::PlainDateDaysInMonth);
    case Fn::PlainYearMonthDaysInYear:
        return plain_date::property(value->value, Fn::PlainDateDaysInYear);
    case Fn::PlainYearMonthMonthsInYear:
        return plain_date::property(value->value, Fn::PlainDateMonthsInYear);
    case Fn::PlainYearMonthInLeapYear:
        return plain_date::property(value->value, Fn::PlainDateInLeapYear);
    case Fn::PlainMonthDayCalendarId:
        return plain_date::property(value->value, Fn::PlainDateCalendarId);
    case Fn::PlainMonthDayMonthCode:
        return plain_date::property(value->value, Fn::PlainDateMonthCode);
    case Fn::PlainMonthDayDay:
        return plain_date::property(value->value, Fn::PlainDateDay);

    case Fn::PlainYearMonthWith:
    case Fn::PlainMonthDayWith: {
        other.local.date = value->value;
        auto read = rstd_try(
            fields::prepare(context, first, options, other, span, kind, fields::Use::With));
        if (read.abrupt())
            return Ok(rstd::move(read));
        return create(context, ym, {other.local.date});
    }
    case Fn::PlainYearMonthToPlainDate:
    case Fn::PlainMonthDayToPlainDate: {
        if (!first.is_Object())
            return Ok(context.type_error("expected date fields"_str));
        auto base = value->value.fields();
        fields::DateInput input;
        input.code = Some(base.code);
        if (ym) {
            input.has_year = true;
            input.year = base.year;
        } else {
            input.day = base.day;
        }
        if (!ym && liintl::has_eras(id)) {
            auto read = rstd_try(input.read_era(context, first, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
        }
        auto field = rstd_try(context.get(first, text(ym ? "day"_str : "year"_str), span));
        if (field.abrupt())
            return Ok(rstd::move(field));
        if (!field.value()->is_Undefined()) {
            auto read = rstd_try(
                fields::integer(context, *field.value(), ym ? input.day : input.year, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            if (ym && input.day <= 0)
                return Ok(context.range_error("expected a positive day"_str));
            input.has_year = true;
        }
        if (!input.complete(id, false, false))
            return Ok(context.type_error("missing date field"_str));
        auto date = input.resolve(id, false, false, true);
        if (!date)
            return Ok(context.range_error("invalid date"_str));
        return plain_date::create(context, *date);
    }
    case Fn::PlainYearMonthAdd:
    case Fn::PlainYearMonthSubtract: {
        Duration delta;
        auto read = rstd_try(duration::convert(context, first, delta, false, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        bool constrain = true;
        auto opt = rstd_try(fields::overflow(context, options, constrain, span));
        if (opt.abrupt())
            return Ok(rstd::move(opt));
        for (unsigned i = 2; i < 10; ++i)
            if (delta.fields[i])
                return Ok(context.range_error("expected only years and months"_str));
        auto start = value->first();
        if (!start)
            return Ok(context.range_error("invalid start date"_str));
        auto direction = fn == Fn::PlainYearMonthAdd ? 1 : -1;
        auto date = start->add(direction * Integer(delta.fields[0]),
                               direction * Integer(delta.fields[1]), 0, constrain);
        if (!date)
            return Ok(context.range_error("date outside supported range"_str));
        return create(context, true, {*date});
    }
    case Fn::PlainYearMonthEquals:
    case Fn::PlainMonthDayEquals:
    case Fn::PlainYearMonthUntil:
    case Fn::PlainYearMonthSince: {
        auto read = rstd_try(
            fields::prepare(context, first, Value{}, other, span, kind, fields::Use::From));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (fn == Fn::PlainYearMonthEquals || fn == Fn::PlainMonthDayEquals)
            return normal(Value::Boolean(value->value.days == other.local.date.days &&
                                         id == other.local.date.calendar));
        if (id != other.local.date.calendar)
            return Ok(context.range_error("incompatible calendars"_str));
        Precision precision;
        bool since = fn == Fn::PlainYearMonthSince;
        auto opts = rstd_try(read_options(context, options, Operation::MonthDifference,
                                          since ? other.local.date.days > value->value.days
                                                : other.local.date.days < value->value.days,
                                          precision, span));
        if (opts.abrupt())
            return Ok(rstd::move(opts));
        if (value->value.days == other.local.date.days)
            return duration::create(context, Duration{}, Value{}, span);
        auto start = value->first(), end = ReferenceDate{other.local.date}.first();
        if (!start || !end)
            return Ok(context.range_error("invalid start or end month"_str));
        DateSpan range{*start, *end};
        if (precision.smallest == 1 && precision.calendar_increment == 1) {
            Duration exact;
            auto diff = range.difference(precision.largest == 0);
            if (!diff)
                return Ok(context.range_error("invalid date difference"_str));
            exact.fields[0] = since ? -diff->years : diff->years;
            exact.fields[1] = since ? -diff->months : diff->months;
            return duration::create(context, exact, Value{}, span);
        }
        auto result = range.rounded(precision.largest, precision.smallest,
                                    precision.calendar_increment, precision.mode);
        if (!result)
            return Ok(context.range_error("calendar rounding outside supported range"_str));
        if (since)
            result->negate();
        return duration::create(context, *result, Value{}, span);
    }
    case Fn::PlainYearMonthToLocaleString:
        return intl_date::to_locale_string(context, receiver, args, intl_date::Kind::YearMonth,
                                           span);
    case Fn::PlainMonthDayToLocaleString:
        return intl_date::to_locale_string(context, receiver, args, intl_date::Kind::MonthDay,
                                           span);
    case Fn::PlainYearMonthToJSON:
    case Fn::PlainYearMonthToString:
    case Fn::PlainMonthDayToJSON:
    case Fn::PlainMonthDayToString: {
        auto p = value->value.parts();
        plain_date::CalendarDisplay suffix{};
        if (fn == Fn::PlainYearMonthToString || fn == Fn::PlainMonthDayToString) {
            auto name = rstd_try(plain_date::calendar_name(context, first, suffix, span));
            if (name.abrupt())
                return Ok(rstd::move(name));
        }
        date::DateText output;
        if (id != CalendarId::Iso || suffix == plain_date::CalendarDisplay::Always ||
            suffix == plain_date::CalendarDisplay::Critical) {
            date::append_iso_date(output, p);
            plain_date::append_calendar(output, id, suffix);
        } else {
            if (ym) {
                output.iso_year(p.year);
                output.character('-');
            }
            output.digits(p.month + 1, 2);
            if (!ym) {
                output.character('-');
                output.digits(p.day, 2);
            }
        }
        return normal(Value::String(output.finish()));
    }
    default:
        return Ok(context.type_error("cannot convert Temporal date to a primitive number"_str));
    }
}
template <class Context> void initialize(Context &context, ObjectId ns) {
    auto &heap = context.heap();
    auto getter = [&](ObjectId proto, Fn fn, ref<str> name) {
        auto label = rstd::format("get {}", name);
        auto get = context.make_function(fn, label.as_str(), 0);
        (void)heap.define_accessor_property(proto, {text(name), get.value(), Value{}, false, true})
            .unwrap();
    };
    {
        auto ctor = context.make_function(Fn::TemporalPlainYearMonth, "PlainYearMonth"_str, 2);
        auto id = ctor.value().as_Object().id;
        auto proto = context.intrinsics().plain_year_month_prototype;
        data(heap, ns, "PlainYearMonth"_str, ctor.value());
        (void)heap
            .define_data_property(
                id, {text("prototype"_str), Value::Object(proto), false, false, false})
            .unwrap();
        data(heap, proto, "constructor"_str, ctor.value());
        (void)heap
            .define_data_property(
                proto, {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                        Value::String(text("Temporal.PlainYearMonth"_str)), false, false, true})
            .unwrap();
        method(context, id, Fn::PlainYearMonthFrom, "from"_str, 1);
        method(context, context.intrinsics().plain_date_prototype, Fn::PlainDateToPlainYearMonth,
               "toPlainYearMonth"_str, 0);
        method(context, id, Fn::PlainYearMonthCompare, "compare"_str, 2);
        getter(proto, Fn::PlainYearMonthCalendarId, "calendarId"_str);
        getter(proto, Fn::PlainYearMonthEra, "era"_str);
        getter(proto, Fn::PlainYearMonthEraYear, "eraYear"_str);
        getter(proto, Fn::PlainYearMonthYear, "year"_str);
        getter(proto, Fn::PlainYearMonthMonth, "month"_str);
        getter(proto, Fn::PlainYearMonthMonthCode, "monthCode"_str);
        getter(proto, Fn::PlainYearMonthDaysInMonth, "daysInMonth"_str);
        getter(proto, Fn::PlainYearMonthDaysInYear, "daysInYear"_str);
        getter(proto, Fn::PlainYearMonthMonthsInYear, "monthsInYear"_str);
        getter(proto, Fn::PlainYearMonthInLeapYear, "inLeapYear"_str);
        method(context, proto, Fn::PlainYearMonthWith, "with"_str, 1);
        method(context, proto, Fn::PlainYearMonthEquals, "equals"_str, 1);
        method(context, proto, Fn::PlainYearMonthToPlainDate, "toPlainDate"_str, 1);
        method(context, proto, Fn::PlainYearMonthToString, "toString"_str, 0);
        method(context, proto, Fn::PlainYearMonthToJSON, "toJSON"_str, 0);
        method(context, proto, Fn::PlainYearMonthToLocaleString, "toLocaleString"_str, 0);
        method(context, proto, Fn::PlainYearMonthValueOf, "valueOf"_str, 0);
        method(context, proto, Fn::PlainYearMonthAdd, "add"_str, 1);
        method(context, proto, Fn::PlainYearMonthSubtract, "subtract"_str, 1);
        method(context, proto, Fn::PlainYearMonthUntil, "until"_str, 1);
        method(context, proto, Fn::PlainYearMonthSince, "since"_str, 1);
    }
    {
        auto ctor = context.make_function(Fn::TemporalPlainMonthDay, "PlainMonthDay"_str, 2);
        auto id = ctor.value().as_Object().id;
        auto proto = context.intrinsics().plain_month_day_prototype;
        data(heap, ns, "PlainMonthDay"_str, ctor.value());
        (void)heap
            .define_data_property(
                id, {text("prototype"_str), Value::Object(proto), false, false, false})
            .unwrap();
        data(heap, proto, "constructor"_str, ctor.value());
        (void)heap
            .define_data_property(
                proto, {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                        Value::String(text("Temporal.PlainMonthDay"_str)), false, false, true})
            .unwrap();
        method(context, id, Fn::PlainMonthDayFrom, "from"_str, 1);
        method(context, context.intrinsics().plain_date_prototype, Fn::PlainDateToPlainMonthDay,
               "toPlainMonthDay"_str, 0);
        getter(proto, Fn::PlainMonthDayCalendarId, "calendarId"_str);
        getter(proto, Fn::PlainMonthDayMonthCode, "monthCode"_str);
        getter(proto, Fn::PlainMonthDayDay, "day"_str);
        method(context, proto, Fn::PlainMonthDayWith, "with"_str, 1);
        method(context, proto, Fn::PlainMonthDayEquals, "equals"_str, 1);
        method(context, proto, Fn::PlainMonthDayToPlainDate, "toPlainDate"_str, 1);
        method(context, proto, Fn::PlainMonthDayToString, "toString"_str, 0);
        method(context, proto, Fn::PlainMonthDayToJSON, "toJSON"_str, 0);
        method(context, proto, Fn::PlainMonthDayToLocaleString, "toLocaleString"_str, 0);
        method(context, proto, Fn::PlainMonthDayValueOf, "valueOf"_str, 0);
    }
}
} // namespace vecjs::builtins::temporal::reference
