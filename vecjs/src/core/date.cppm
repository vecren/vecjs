export module vecjs:core.date;
import :core.value.string;
import rstd;

using rstd::ascii::digit_value;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::date {
struct UtcParts {
    rstd::int64_t year;
    unsigned month;
    unsigned day;
    unsigned weekday;
    unsigned hour;
    unsigned minute;
    unsigned second;
    unsigned millisecond;
};

struct Components {
    double year;
    double month;
    double day;
    double hour;
    double minute;
    double second;
    double millisecond;

    void set(unsigned field, double value) {
        switch (field) {
        case 0:
            year = value;
            break;
        case 1:
            month = value;
            break;
        case 2:
            day = value;
            break;
        case 3:
            hour = value;
            break;
        case 4:
            minute = value;
            break;
        case 5:
            second = value;
            break;
        case 6:
            millisecond = value;
            break;
        default:
            rstd::panic("invalid Date component");
        }
    }
};

constexpr rstd::int64_t milliseconds_per_day = 86400000;

constexpr auto floor_div(rstd::int64_t value, rstd::int64_t divisor) -> rstd::int64_t {
    auto quotient = value / divisor;
    return value % divisor < 0 ? quotient - 1 : quotient;
}
constexpr auto modulo(rstd::int64_t value, rstd::int64_t divisor) -> rstd::int64_t {
    auto result = value % divisor;
    return result < 0 ? result + divisor : result;
}
constexpr auto leap_year(rstd::int64_t year) -> bool {
    return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
}
constexpr auto day_from_year(rstd::int64_t year) -> rstd::int64_t {
    return 365 * (year - 1970) + floor_div(year - 1969, 4) - floor_div(year - 1901, 100) +
           floor_div(year - 1601, 400);
}
inline auto time_clip(double time) -> double {
    auto value = f64(time);
    if (!value.is_finite() || value.abs() > f64(8640000000000000.0))
        return f64::NAN_.to_primitive();
    auto clipped = value.trunc().to_primitive();
    return clipped == 0 ? 0 : clipped;
}
inline auto make_full_year(double year) -> double {
    auto value = f64(year);
    if (value.is_nan())
        return year;
    auto truncated = value.trunc().to_primitive();
    return truncated >= 0 && truncated <= 99 ? 1900 + truncated : truncated;
}
inline auto make_day(double year, double month, double day) -> double {
    auto y = f64(year), m = f64(month), d = f64(day);
    if (!y.is_finite() || !m.is_finite() || !d.is_finite())
        return f64::NAN_.to_primitive();
    y = y.trunc();
    m = m.trunc();
    d = d.trunc();
    auto normalized = y + (m / f64(12)).floor();
    if (!normalized.is_finite() || normalized.abs() > f64(20000000000000000.0))
        return f64::NAN_.to_primitive();
    auto normalized_year = static_cast<rstd::int64_t>(normalized.to_primitive());
    auto remainder = (m % f64(12)).to_primitive();
    auto normalized_month = unsigned(remainder < 0 ? remainder + 12 : remainder);
    constexpr unsigned starts[12] = {0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334};
    auto ordinal =
        starts[normalized_month] + unsigned(normalized_month > 1 && leap_year(normalized_year));
    auto first_day = day_from_year(normalized_year) + ordinal;
    return (static_cast<double>(first_day) + d.to_primitive()) - 1;
}
inline auto make_time(double hour, double minute, double second, double millisecond) -> double {
    auto h = f64(hour), m = f64(minute), s = f64(second), ms = f64(millisecond);
    if (!h.is_finite() || !m.is_finite() || !s.is_finite() || !ms.is_finite())
        return f64::NAN_.to_primitive();
    return (h.trunc() * f64(3600000) + m.trunc() * f64(60000) + s.trunc() * f64(1000) + ms.trunc())
        .to_primitive();
}
inline auto make_date(double day, double time) -> double {
    if (!f64(day).is_finite() || !f64(time).is_finite())
        return f64::NAN_.to_primitive();
    return day * milliseconds_per_day + time;
}
inline auto parts_from_day(rstd::int64_t days, rstd::int64_t within_day) -> UtcParts {
    rstd::int64_t low = -400000, high = 400001;
    while (low + 1 < high) {
        auto middle = low + (high - low) / 2;
        if (day_from_year(middle) <= days)
            low = middle;
        else
            high = middle;
    }
    auto day_within_year = unsigned(days - day_from_year(low));
    constexpr unsigned lengths[12] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    unsigned month = 0;
    while (month < 11) {
        auto count = lengths[month] + unsigned(month == 1 && leap_year(low));
        if (day_within_year < count)
            break;
        day_within_year -= count;
        ++month;
    }
    return UtcParts{low,
                    month,
                    day_within_year + 1,
                    unsigned(modulo(days + 4, 7)),
                    unsigned(within_day / 3600000),
                    unsigned((within_day / 60000) % 60),
                    unsigned((within_day / 1000) % 60),
                    unsigned(within_day % 1000)};
}
inline auto utc_parts(double time) -> Option<UtcParts> {
    auto value = f64(time);
    if (!value.is_finite() || value.abs() > f64(8640000000000000.0))
        return None<UtcParts>();
    auto milliseconds = static_cast<rstd::int64_t>(value.trunc().to_primitive());
    return Some(parts_from_day(floor_div(milliseconds, milliseconds_per_day),
                               modulo(milliseconds, milliseconds_per_day)));
}
inline auto components(double time) -> Option<Components> {
    auto parts = utc_parts(time);
    if (parts.is_none())
        return None<Components>();
    return Some(Components{double(parts->year), double(parts->month), double(parts->day),
                           double(parts->hour), double(parts->minute), double(parts->second),
                           double(parts->millisecond)});
}
inline auto compose(const Components &parts) -> double {
    return time_clip(
        make_date(make_day(parts.year, parts.month, parts.day),
                  make_time(parts.hour, parts.minute, parts.second, parts.millisecond)));
}
class DateText {
    Vec<u16> output_;

  public:
    void append(const char *text) {
        while (*text)
            output_.push(u16(static_cast<unsigned char>(*text++)));
    }
    void character(char value) { output_.push(u16(static_cast<unsigned char>(value))); }
    void digits(unsigned value, unsigned width) {
        unsigned divisor = 1;
        for (unsigned index = 1; index < width; ++index)
            divisor *= 10;
        while (divisor) {
            output_.push(u16('0' + (value / divisor) % 10));
            divisor /= 10;
        }
    }
    void human_year(rstd::int64_t year) {
        if (year < 0)
            character('-');
        auto magnitude = unsigned(year < 0 ? -year : year);
        digits(magnitude, magnitude >= 100000 ? 6 : magnitude >= 10000 ? 5 : 4);
    }
    void iso_year(rstd::int64_t year) {
        if (year < 0 || year > 9999) {
            character(year < 0 ? '-' : '+');
            digits(unsigned(year < 0 ? -year : year), 6);
        } else {
            digits(unsigned(year), 4);
        }
    }
    auto finish() -> JsString { return JsString::from_units(rstd::move(output_)); }
};

constexpr const char *weekdays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
constexpr const char *months[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun",
                                  "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};

inline void append_date(DateText &output, const UtcParts &parts) {
    output.append(weekdays[parts.weekday]);
    output.append(" ");
    output.append(months[parts.month]);
    output.append(" ");
    output.digits(parts.day, 2);
    output.append(" ");
    output.human_year(parts.year);
}
inline void append_time(DateText &output, const UtcParts &parts) {
    output.digits(parts.hour, 2);
    output.append(":");
    output.digits(parts.minute, 2);
    output.append(":");
    output.digits(parts.second, 2);
    output.append(" GMT");
}
inline auto format_date_utc(double time) -> JsString {
    auto parts = utc_parts(time);
    if (parts.is_none())
        return JsString::from_utf8("Invalid Date"_str);
    DateText output;
    append_date(output, *parts);
    return output.finish();
}
inline auto format_time_utc(double time) -> JsString {
    auto parts = utc_parts(time);
    if (parts.is_none())
        return JsString::from_utf8("Invalid Date"_str);
    DateText output;
    append_time(output, *parts);
    output.append("+0000 (UTC)");
    return output.finish();
}
inline auto format_utc(double time) -> JsString {
    auto parts = utc_parts(time);
    if (parts.is_none())
        return JsString::from_utf8("Invalid Date"_str);
    DateText output;
    append_date(output, *parts);
    output.append(" ");
    append_time(output, *parts);
    output.append("+0000 (UTC)");
    return output.finish();
}

inline void append_iso_date(DateText &output, const UtcParts &parts) {
    output.iso_year(parts.year);
    output.append("-");
    output.digits(parts.month + 1, 2);
    output.append("-");
    output.digits(parts.day, 2);
}
inline void append_iso_time(DateText &output, unsigned hour, unsigned minute, unsigned second,
                            bool seconds) {
    output.digits(hour, 2);
    output.append(":");
    output.digits(minute, 2);
    if (seconds) {
        output.append(":");
        output.digits(second, 2);
    }
}
inline void append_iso(DateText &output, const UtcParts &parts, bool seconds = true) {
    append_iso_date(output, parts);
    output.append("T");
    append_iso_time(output, parts.hour, parts.minute, parts.second, seconds);
}
inline auto format_iso(double time) -> JsString {
    auto parts = utc_parts(time).unwrap();
    DateText output;
    append_iso(output, parts);
    output.append(".");
    output.digits(parts.millisecond, 3);
    output.append("Z");
    return output.finish();
}

inline auto format_utc_string(double time) -> JsString {
    auto parts = utc_parts(time);
    if (parts.is_none())
        return JsString::from_utf8("Invalid Date"_str);
    DateText output;
    output.append(weekdays[parts->weekday]);
    output.append(", ");
    output.digits(parts->day, 2);
    output.append(" ");
    output.append(months[parts->month]);
    output.append(" ");
    output.human_year(parts->year);
    output.append(" ");
    append_time(output, *parts);
    return output.finish();
}

class StringCursor {
    const JsString *source_;
    usize index_{};

  public:
    explicit StringCursor(const JsString &source) : source_(&source) {}
    auto at_end() const -> bool { return index_ == source_->length(); }
    auto take(char expected) -> bool {
        if (at_end() || source_->at(index_).to_primitive() != unsigned(expected))
            return false;
        ++index_;
        return true;
    }
    auto digits(unsigned count, unsigned &value) -> bool {
        value = 0;
        for (unsigned i = 0; i < count; ++i) {
            if (at_end())
                return false;
            auto digit = rstd::try_from<u8>(source_->at(index_)).ok().and_then([](u8 byte) {
                return digit_value(byte, u8(10));
            });
            if (digit.is_none())
                return false;
            value = value * 10 + digit->to_primitive();
            ++index_;
        }
        return true;
    }
    auto word(const char *text) -> bool {
        while (*text)
            if (!take(*text++))
                return false;
        return true;
    }
};

inline auto parsed_time(rstd::int64_t year, unsigned month, unsigned day, unsigned hour,
                        unsigned minute, unsigned second, unsigned millisecond,
                        rstd::int64_t offset_minutes = 0) -> double {
    return time_clip(
        make_date(make_day(double(year), double(month - 1), double(day)),
                  make_time(double(hour), double(minute), double(second), double(millisecond))) -
        double(offset_minutes) * 60000);
}

inline auto parse_iso(const JsString &input) -> double {
    StringCursor cursor(input);
    bool negative = cursor.take('-');
    bool expanded = negative || cursor.take('+');
    unsigned digits = 0;
    if (!cursor.digits(expanded ? 6 : 4, digits) || (negative && digits == 0))
        return f64::NAN_.to_primitive();
    auto year = rstd::int64_t(negative ? -rstd::int64_t(digits) : rstd::int64_t(digits));
    unsigned month = 1, day = 1, hour = 0, minute = 0, second = 0, millisecond = 0;
    bool short_field = false;
    auto field = [&](unsigned &value) {
        if (!cursor.digits(1, value))
            return false;
        unsigned tail{};
        if (cursor.digits(1, tail))
            value = value * 10 + tail;
        else
            short_field = true;
        return true;
    };
    if (cursor.take('-')) {
        if (!field(month) || month < 1 || month > 12)
            return f64::NAN_.to_primitive();
        if (cursor.take('-')) {
            if (!field(day) || day < 1 || day > 31)
                return f64::NAN_.to_primitive();
        }
    }
    rstd::int64_t offset_minutes = 0;
    const bool legacy = cursor.take(' ');
    if (legacy || cursor.take('T')) {
        if (!field(hour) || !cursor.take(':') || !field(minute) || hour > 24 || minute > 59)
            return f64::NAN_.to_primitive();
        if (cursor.take(':')) {
            if (!field(second) || second > 59)
                return f64::NAN_.to_primitive();
            if (cursor.take('.')) {
                if (!cursor.digits(3, millisecond))
                    return f64::NAN_.to_primitive();
            }
        }
        if (hour == 24 && (minute != 0 || second != 0 || millisecond != 0))
            return f64::NAN_.to_primitive();
        if (!cursor.take('Z')) {
            bool ahead = cursor.take('+');
            bool behind = !ahead && cursor.take('-');
            if (ahead || behind) {
                unsigned offset_hour = 0, offset_minute = 0;
                if (!cursor.digits(2, offset_hour) || offset_hour > 23)
                    return f64::NAN_.to_primitive();
                if (!legacy || !cursor.at_end()) {
                    if ((!cursor.take(':') && !legacy) || !cursor.digits(2, offset_minute) ||
                        offset_minute > 59)
                        return f64::NAN_.to_primitive();
                }
                offset_minutes = rstd::int64_t(offset_hour * 60 + offset_minute) * (ahead ? 1 : -1);
            }
        }
    }
    if (!cursor.at_end() || (short_field && !legacy))
        return f64::NAN_.to_primitive();
    return parsed_time(year, month, day, hour, minute, second, millisecond, offset_minutes);
}

inline auto parse_utc_string(const JsString &input, bool http = false) -> double {
    StringCursor cursor(input);
    unsigned weekday = 0;
    for (; weekday < 7; ++weekday) {
        StringCursor candidate(input);
        if (candidate.word(weekdays[weekday])) {
            cursor = candidate;
            break;
        }
    }
    if (weekday == 7 || (http ? !cursor.word(", ") : !cursor.take(' ')))
        return f64::NAN_.to_primitive();
    unsigned day = 0;
    if (http && (!cursor.digits(2, day) || day < 1 || day > 31 || !cursor.take(' ')))
        return f64::NAN_.to_primitive();
    unsigned month = 0;
    for (; month < 12; ++month) {
        StringCursor candidate = cursor;
        if (candidate.word(months[month])) {
            cursor = candidate;
            break;
        }
    }
    if (month == 12 || !cursor.take(' '))
        return f64::NAN_.to_primitive();
    if (!http && (!cursor.digits(2, day) || day < 1 || day > 31 || !cursor.take(' ')))
        return f64::NAN_.to_primitive();
    unsigned year_digits = 0, hour = 0, minute = 0, second = 0;
    bool negative = cursor.take('-');
    unsigned year_count = 0;
    while (year_count < 6) {
        unsigned digit = 0;
        if (!cursor.digits(1, digit))
            break;
        year_digits = year_digits * 10 + digit;
        ++year_count;
    }
    if (year_count < 4 || !cursor.take(' ') || !cursor.digits(2, hour) || !cursor.take(':') ||
        !cursor.digits(2, minute) || !cursor.take(':') || !cursor.digits(2, second) ||
        !(http ? cursor.word(" GMT") : cursor.word(" GMT+0000 (UTC)")))
        return f64::NAN_.to_primitive();
    if (!cursor.at_end() || hour > 23 || minute > 59 || second > 59)
        return f64::NAN_.to_primitive();
    auto year = rstd::int64_t(negative ? -rstd::int64_t(year_digits) : rstd::int64_t(year_digits));
    auto value = parsed_time(year, month + 1, day, hour, minute, second, 0);
    auto parts = utc_parts(value);
    if (parts.is_none() || parts->weekday != weekday || parts->year != year ||
        parts->month != month || parts->day != day)
        return f64::NAN_.to_primitive();
    return value;
}

inline auto parse_string(const JsString &input) -> double {
    auto value = parse_iso(input);
    if (!f64(value).is_nan())
        return value;
    value = parse_utc_string(input);
    return f64(value).is_nan() ? parse_utc_string(input, true) : value;
}
} // namespace vecjs::date
