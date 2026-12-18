export module vecjs:core.temporal;
export import liintl;
import :core.date;
import :core.value.bigint;
import rstd;
using namespace rstd::prelude;

export namespace vecjs::temporal {
using liintl::CalendarId;
using Integer = rstd::int64_t;
constexpr Integer second = 1000000000;
constexpr Integer minute = 60 * second;
constexpr Integer hour = 60 * minute;
constexpr Integer day = 24 * hour;

struct PlainDate {
    Integer days{};
    CalendarId calendar{CalendarId::Iso};
    auto fields() const -> liintl::DateFields { return liintl::fields(calendar, days); }
    static auto from_day(Integer n, CalendarId calendar = CalendarId::Iso) -> Option<PlainDate> {
        if (n < -100000001 || n > 100000000)
            return None();
        return Some(PlainDate{n, calendar});
    }
    static auto month_length(Integer year, unsigned month) -> unsigned {
        return unsigned(date::make_day(year, month, 1) - date::make_day(year, month - 1, 1));
    }
    static auto from_fields(double y, double m, double d, bool constrain) -> Option<PlainDate> {
        if (y < -271821 || y > 275760 || m < 1 || d < 1 || (!constrain && m > 12))
            return None();
        if (m > 12)
            m = 12;
        auto last = month_length(Integer(y), unsigned(m));
        if (!constrain && d > last)
            return None();
        return from_day(Integer(date::make_day(y, m - 1, d > last ? last : d)));
    }
    auto parts() const -> date::UtcParts { return date::parts_from_day(days, 0); }
    auto weekday() const -> Integer { return date::modulo(days + 3, 7) + 1; }
    auto week_year() const -> Integer { return date::parts_from_day(days + 4 - weekday(), 0).year; }
    auto week_number() const -> Integer {
        return (days + 4 - weekday() - date::day_from_year(week_year())) / 7 + 1;
    }
    auto add(Integer years, Integer months, Integer extra_days, bool constrain) const
        -> Option<PlainDate> {
        if (!years && !months)
            return from_day(days + extra_days, calendar);
        auto base = liintl::add_months(calendar, days, years, months, constrain);
        if (!base)
            return None();
        return from_day(*base + extra_days, calendar);
    }
    auto add(Integer months, Integer extra_days) const -> Option<PlainDate> {
        return add(0, months, extra_days, true);
    }
};

struct ReferenceDate {
    PlainDate value;
    static auto year_month(double year, double month, double day, bool constrain = false)
        -> Option<ReferenceDate> {
        if (year < -271821 || year > 275760 || month < 1 || day < 1 || (!constrain && month > 12))
            return None();
        if (month > 12)
            month = 12;
        if ((year == -271821 && month < 4) || (year == 275760 && month > 9))
            return None();
        if (day > PlainDate::month_length(Integer(year), unsigned(month)))
            return None();
        // A reference day may extend past the date limits within either boundary month.
        return Some(ReferenceDate{{Integer(date::make_day(year, month - 1, day))}});
    }
    static auto month_day(double year, double month, double day, bool constrain)
        -> Option<ReferenceDate> {
        // The input year only selects leap-year rules. The ISO reference year is always 1972.
        auto cycle = (f64(year) % f64(400)).to_primitive();
        auto d = PlainDate::from_fields(cycle, month, day, constrain);
        if (!d)
            return None();
        auto p = d->parts();
        return Some(
            ReferenceDate{PlainDate::from_fields(1972, p.month + 1, p.day, false).unwrap()});
    }
    static auto from_date(PlainDate input, bool ym, bool constrain = true)
        -> Option<ReferenceDate> {
        auto p = input.fields();
        if (ym) {
            input.days -= p.day - 1;
        } else {
            auto d = liintl::month_day_reference(input.calendar, p.code, p.day, constrain);
            if (!d)
                return None();
            input.days = *d;
        }
        return Some(ReferenceDate{input});
    }
    auto first() const -> Option<PlainDate> {
        return PlainDate::from_day(value.days - (value.fields().day - 1), value.calendar);
    }
};

enum class Rounding { Down, Up, HalfDown, HalfUp, HalfEven };

inline auto round_up(bool nonzero, int half_order, Rounding mode, bool odd) -> bool {
    bool up = mode == Rounding::Up && nonzero;
    if (mode != Rounding::Down && mode != Rounding::Up)
        up = half_order > 0 ||
             (half_order == 0 && (mode == Rounding::HalfUp || (mode == Rounding::HalfEven && odd)));
    return up;
}
inline auto round_clock(Integer time, Integer increment, Rounding mode, Integer days = 0)
    -> Integer {
    auto lower = time / increment;
    auto remainder = time % increment;
    // A day can contain an odd number of increments, so ties use epoch parity.
    auto odd = (lower + (days % 2) * (day / increment)) % 2 != 0;
    int half_order = remainder * 2 < increment ? -1 : remainder * 2 > increment ? 1 : 0;
    bool up = round_up(remainder != 0, half_order, mode, odd);
    return (lower + up) * increment;
}

constexpr Integer clock_scales[] = {hour, minute, second, 1000000, 1000, 1};
constexpr Integer clock_limits[] = {24, 60, 60, 1000, 1000, 1000};

struct PlainTime {
    Integer ns{};
    auto component(unsigned index) const -> Integer {
        return ns / clock_scales[index] % clock_limits[index];
    }
    static auto from_fields(const double (&values)[6], bool constrain) -> Option<PlainTime> {
        Integer ns{};
        for (unsigned i = 0; i < 6; ++i) {
            auto n = values[i];
            if (n < 0 || n >= clock_limits[i]) {
                if (!constrain)
                    return None();
                n = n < 0 ? 0 : clock_limits[i] - 1;
            }
            ns += Integer(n) * clock_scales[i];
        }
        return Some(PlainTime{ns});
    }
};

struct PlainDateTime {
    PlainDate date;
    PlainTime time;
    auto valid() const -> bool { return date.days != -100000001 || time.ns != 0; }
    auto compare(PlainDateTime other) const -> int {
        if (date.days != other.date.days)
            return date.days < other.date.days ? -1 : 1;
        return time.ns == other.time.ns ? 0 : time.ns < other.time.ns ? -1 : 1;
    }
    auto rounded(Integer increment, Rounding mode, bool dated) const -> Option<PlainDateTime> {
        auto ns = round_clock(time.ns, increment, mode);
        auto d = PlainDate::from_day(date.days + (dated ? ns / day : 0), date.calendar);
        if (!d)
            return None();
        PlainDateTime result{*d, {ns % day}};
        if (dated && !result.valid())
            return None();
        return Some(result);
    }
};

inline void append_fraction(date::DateText &output, unsigned fraction, int digits) {
    if (digits == -1) {
        digits = 9;
        while (digits && fraction % 10 == 0) {
            --digits;
            fraction /= 10;
        }
    } else {
        for (int i = 9; i > digits && digits > 0; --i)
            fraction /= 10;
    }
    if (digits > 0) {
        output.character('.');
        output.digits(fraction, unsigned(digits));
    }
}

// A nonnegative time within the day keeps sub-millisecond precision before 1970.
class Instant {
    Integer days_;
    Integer time_;
    Instant(Integer days, Integer time) : days_(days), time_(time) {}

  public:
    static auto from_parts(Integer days, Integer time) -> Option<Instant> {
        const auto carry = date::floor_div(time, day);
        if (days < -100000000 - carry || days > 100000000 - carry)
            return None();
        days += carry;
        time = date::modulo(time, day);
        if (days == 100000000 && time != 0)
            return None();
        return Some(Instant(days, time));
    }
    static auto from_milliseconds(double value) -> Option<Instant> {
        auto ms = f64(value);
        if (!ms.is_finite() || ms.trunc() != ms || ms.abs() > f64(8640000000000000.0))
            return None();
        auto ticks = static_cast<Integer>(value);
        return from_parts(ticks / 86400000, ticks % 86400000 * 1000000);
    }
    static auto from_nanoseconds(const JsBigInt &ns) -> Option<Instant> {
        auto scale = JsBigInt::from_i64(day);
        auto limit = scale.multiply(JsBigInt::from_i64(100000000));
        if (ns.compare(limit) > 0 || ns.compare(limit.negate()) < 0)
            return None();
        auto days = ns.divide(scale).unwrap();
        auto remainder = ns.remainder(scale).unwrap();
        return from_parts(static_cast<Integer>(days.to_double()),
                          static_cast<Integer>(remainder.to_double()));
    }
    auto milliseconds() const -> Integer { return days_ * 86400000 + time_ / 1000000; }
    auto nanoseconds() const -> JsBigInt {
        return JsBigInt::from_i64(days_)
            .multiply(JsBigInt::from_i64(day))
            .add(JsBigInt::from_i64(time_));
    }
    auto compare(Instant other) const -> int {
        if (days_ != other.days_)
            return days_ < other.days_ ? -1 : 1;
        return time_ == other.time_ ? 0 : time_ < other.time_ ? -1 : 1;
    }
    auto rounded(Integer increment, Rounding mode) const -> Instant {
        return from_parts(days_, round_clock(time_, increment, mode, days_)).unwrap();
    }
    auto local(Integer offset) const -> PlainDateTime {
        auto time = time_ + offset;
        return {{days_ + date::floor_div(time, day)}, {date::modulo(time, day)}};
    }
    auto local_parts(Integer offset) const -> date::UtcParts {
        auto value = local(offset);
        return date::parts_from_day(value.date.days, value.time.ns / 1000000);
    }
    auto fraction() const -> unsigned { return unsigned(time_ % second); }
};

struct TimeZone {
    Option<liintl::TimeZoneId> name{Some(liintl::TimeZoneId{})};
    Integer fixed_offset{};

    auto operator==(const TimeZone &other) const -> bool {
        if (name)
            return other.name && *name == *other.name;
        return !other.name && fixed_offset == other.fixed_offset;
    }
    auto offset_at(Instant instant) const -> Integer {
        if (!name)
            return fixed_offset;
        return name->offset_at(date::floor_div(instant.milliseconds(), 1000)) * second;
    }
    auto offsets(PlainDateTime local) const -> liintl::LocalOffsets {
        if (name)
            return name->local_offsets(local.date.days * 86400 + local.time.ns / second);
        auto offset = int(fixed_offset / second);
        return {liintl::LocalOffsets::Kind::Unique, offset, offset};
    }
};

enum class OffsetMode { Reject, Use, Prefer, Ignore };
enum class Disambiguation { Compatible, Earlier, Later, Reject };

inline auto minute_offset(Integer offset) -> Integer {
    return (offset + (offset < 0 ? -minute / 2 : minute / 2)) / minute * minute;
}

struct ZonedDateTime {
    Instant instant;
    TimeZone zone;
    CalendarId calendar{CalendarId::Iso};

    auto offset() const -> Integer { return zone.offset_at(instant); }
    auto local() const -> PlainDateTime {
        auto result = instant.local(offset());
        result.date.calendar = calendar;
        return result;
    }
    static auto from_local(PlainDateTime local, TimeZone zone,
                           Disambiguation choice = Disambiguation::Compatible,
                           bool start_of_day = false) -> Option<ZonedDateTime>;
};

struct DayBounds {
    ZonedDateTime start, end;
    auto length() const -> Integer {
        return (end.instant.milliseconds() - start.instant.milliseconds()) * 1000000;
    }
};

inline auto day_bounds(PlainDate date, TimeZone zone) -> Option<DayBounds> {
    auto start = ZonedDateTime::from_local({date, {}}, zone, Disambiguation::Compatible, true);
    ++date.days;
    auto end = ZonedDateTime::from_local({date, {}}, zone, Disambiguation::Compatible, true);
    if (!start || !end)
        return None();
    return Some(DayBounds{*start, *end});
}

struct RelativeDate {
    PlainDate date;
    Option<ZonedDateTime> zoned;
};

struct ZonedFields {
    PlainDateTime local;
    TimeZone zone;
    Option<Integer> offset;
    bool exact{}, minute_precision{}, start_of_day{};

    auto resolve(OffsetMode mode, Disambiguation choice = Disambiguation::Compatible) const
        -> Option<ZonedDateTime> {
        auto at = [&](Integer offset) -> Option<ZonedDateTime> {
            auto instant = Instant::from_parts(local.date.days, local.time.ns - offset);
            if (!instant)
                return None();
            return Some(ZonedDateTime{*instant, zone, local.date.calendar});
        };
        if (offset && (exact || mode == OffsetMode::Use))
            return at(*offset);
        using Kind = liintl::LocalOffsets::Kind;
        auto candidates = zone.offsets(local);
        auto before = candidates.before * second, after = candidates.after * second;
        if (offset && mode != OffsetMode::Ignore) {
            if (local.date.days < -100000000)
                return None();
            auto matches = [&](Integer candidate) {
                return candidate == *offset ||
                       (minute_precision && minute_offset(candidate) == *offset);
            };
            if (candidates.kind != Kind::Gap) {
                if (matches(before))
                    return at(before);
                if (matches(after))
                    return at(after);
            }
            if (mode == OffsetMode::Reject)
                return None();
        }
        if (candidates.kind == Kind::Unique)
            return at(before);
        if (start_of_day) {
            if (candidates.kind == Kind::Overlap)
                return at(before);
            auto instant = Instant::from_parts(candidates.transition / 86400,
                                               candidates.transition % 86400 * second);
            if (!instant)
                return None();
            return Some(ZonedDateTime{*instant, zone, local.date.calendar});
        }
        if (choice == Disambiguation::Reject)
            return None();
        if (candidates.kind == Kind::Gap)
            return at(choice == Disambiguation::Earlier ? after : before);
        return at(choice == Disambiguation::Later ? after : before);
    }
};

inline auto ZonedDateTime::from_local(PlainDateTime local, TimeZone zone, Disambiguation choice,
                                      bool start_of_day) -> Option<ZonedDateTime> {
    return ZonedFields{local, zone, None(), false, false, start_of_day}.resolve(OffsetMode::Ignore,
                                                                                choice);
}
} // namespace vecjs::temporal
