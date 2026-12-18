export module vecjs:core.temporal_iso;
export import :core.temporal;
import :core.date;
import :core.value.string;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::temporal {
class IsoReader {
    slice<u16> text_;
    usize pos_{};
    Integer days_{}, time_{}, offset_{};
    int year_{}, month_{}, day_{};
    bool has_offset_{}, subminute_{}, zone_{}, has_time_{};
    Option<TimeZone> zone_id_;
    bool utc_{};
    Option<CalendarId> calendar_{Some(CalendarId::Iso)};
    auto calendar_name(usize start) const -> Option<CalendarId> {
        String name;
        for (; start < pos_; ++start) {
            auto c = at(start);
            if (c > 127)
                return None();
            name.push(char32_t(c));
        }
        return liintl::calendar_id(name.as_str());
    }
    auto at(usize i) const -> unsigned {
        return i < text_.len() ? text_[i].to_primitive() : 0x10000;
    }
    auto peek() const -> unsigned { return at(pos_); }
    auto take(unsigned c) -> bool {
        if (peek() != c)
            return false;
        ++pos_;
        return true;
    }
    static auto digit(unsigned c) -> bool { return c >= '0' && c <= '9'; }
    static auto lower(unsigned c) -> bool { return c >= 'a' && c <= 'z'; }
    static auto alpha(unsigned c) -> bool { return lower(c) || (c >= 'A' && c <= 'Z'); }
    auto number(unsigned n) -> int {
        int result = 0;
        while (n--) {
            if (!digit(peek()))
                return -1;
            result = result * 10 + int(peek() - '0');
            ++pos_;
        }
        return result;
    }
    auto calendar_date() -> bool {
        bool negative = take('-');
        auto y = number(negative || take('+') ? 6 : 4);
        if (y < 0 || (negative && y == 0))
            return false;
        if (negative)
            y = -y;
        bool extended = take('-');
        auto m = number(2);
        if (m < 1 || m > 12 || (extended && !take('-')))
            return false;
        auto d = number(2);
        if (d < 1)
            return false;
        year_ = y;
        month_ = m;
        day_ = d;
        days_ = static_cast<Integer>(date::make_day(y, m - 1, d));
        return days_ < static_cast<Integer>(date::make_day(y, m, 1));
    }
    auto clock(Integer &value, bool offset, bool minutes_only = false) -> bool {
        int h = number(2);
        if (h < 0 || h > 23)
            return false;
        value = h * hour;
        bool extended = take(':');
        if (!extended && !digit(peek()))
            return true;
        int m = number(2);
        if (m < 0 || m > 59)
            return false;
        value += m * minute;
        if (minutes_only || !(extended ? take(':') : digit(peek())))
            return true;
        int s = number(2);
        if (s < 0 || s > (offset ? 59 : 60))
            return false;
        if (offset)
            subminute_ = true;
        value += (s == 60 ? 59 : s) * second;
        if (take('.') || take(',')) {
            if (!digit(peek()))
                return false;
            for (Integer place = second / 10; place && digit(peek()); place /= 10)
                value += number(1) * place;
        }
        return true;
    }
    auto numeric_offset(Integer &out, bool minutes_only) -> bool {
        bool negative = take('-');
        if ((!negative && !take('+')) || !clock(out, true, minutes_only))
            return false;
        if (negative)
            out = -out;
        return true;
    }
    auto zone_name() -> bool {
        if (peek() == '-' || peek() == '+') {
            Integer value{};
            if (!numeric_offset(value, true))
                return false;
            zone_id_ = Some(TimeZone{None(), value});
            return true;
        }
        auto start = pos_;
        do {
            if (!alpha(peek()) && peek() != '_' && peek() != '.')
                return false;
            ++pos_;
            while (alpha(peek()) || digit(peek()) || peek() == '_' || peek() == '.' ||
                   peek() == '-' || peek() == '+')
                ++pos_;
        } while (take('/'));
        auto units =
            slice<u16>::from_raw_parts(text_.as_raw_ptr() + start.to_primitive(), pos_ - start);
        auto id = liintl::TimeZoneId::parse(units);
        if (id)
            zone_id_ = Some(TimeZone{id});
        return true;
    }
    auto annotations() -> bool {
        bool keys = false, calendar = false, critical_calendar = false;
        while (take('[')) {
            bool critical = take('!');
            auto begin = pos_;
            if (lower(peek()) || peek() == '_') {
                ++pos_;
                while (lower(peek()) || digit(peek()) || peek() == '-' || peek() == '_')
                    ++pos_;
            }
            if (pos_ != begin && take('=')) {
                keys = true;
                bool is_calendar = pos_ - begin == usize(5) && at(begin) == 'u' &&
                                   at(begin + usize(1)) == '-' && at(begin + usize(2)) == 'c' &&
                                   at(begin + usize(3)) == 'a';
                bool first_calendar = is_calendar && !calendar;
                auto value = pos_;
                if (is_calendar) {
                    if (calendar && (critical || critical_calendar))
                        return false;
                    calendar = true;
                    critical_calendar = critical;
                } else if (critical) {
                    return false;
                }
                do {
                    if (!alpha(peek()) && !digit(peek()))
                        return false;
                    while (alpha(peek()) || digit(peek()))
                        ++pos_;
                } while (take('-'));
                if (first_calendar)
                    calendar_ = calendar_name(value);
            } else {
                pos_ = begin;
                if (keys || zone_ || !zone_name())
                    return false;
                zone_ = true;
            }
            if (!take(']'))
                return false;
        }
        return pos_ == text_.len();
    }
    auto date_time(bool require_time) -> bool {
        if (!calendar_date())
            return false;
        if (!take('T') && !take('t') && !take(' '))
            return !require_time && annotations();
        if (!clock(time_, false))
            return false;
        has_time_ = true;
        has_offset_ = utc_ = take('Z') || take('z');
        if (!has_offset_ && (peek() == '-' || peek() == '+')) {
            if (!numeric_offset(offset_, false))
                return false;
            has_offset_ = true;
        }
        return annotations();
    }

    auto short_month_day() -> bool {
        if (take('-') && !take('-'))
            return false;
        month_ = number(2);
        take('-');
        day_ = number(2);
        year_ = 1972;
        return month_ >= 1 && month_ <= 12 && day_ >= 1 &&
               unsigned(day_) <= PlainDate::month_length(year_, month_) && annotations();
    }
    auto short_year_month() -> bool {
        bool negative = take('-');
        int y = number(negative || take('+') ? 6 : 4);
        if (y < 0 || (negative && y == 0))
            return false;
        year_ = negative ? -y : y;
        take('-');
        month_ = number(2);
        day_ = 1;
        return month_ >= 1 && month_ <= 12 && annotations();
    }
    auto short_date() -> bool {
        auto md = *this;
        if (md.short_month_day()) {
            *this = md;
            return true;
        }
        return short_year_month();
    }

  public:
    explicit IsoReader(const JsString &text) : text_(text.units()) {}
    auto calendar(bool id_only) -> Option<CalendarId> {
        pos_ = text_.len();
        auto id = calendar_name(usize());
        if (id || id_only)
            return id;
        pos_ = usize();
        auto full = *this;
        if (full.date_time(false))
            return full.calendar_;
        auto time = *this;
        if (time.peek() == 'T' || time.peek() == 't')
            ++time.pos_;
        if (time.clock(time.time_, false) &&
            ((time.peek() != '-' && time.peek() != '+') ||
             time.numeric_offset(time.offset_, false)) &&
            time.annotations())
            return time.calendar_;
        if (!short_date() || !calendar_ || *calendar_ != CalendarId::Iso)
            return None();
        return calendar_;
    }
    auto reference(bool ym) -> Option<ReferenceDate> {
        auto full = *this;
        if (full.date_time(false)) {
            if (full.utc_ || !full.calendar_)
                return None();
            if (*full.calendar_ != CalendarId::Iso) {
                auto input = PlainDate::from_day(full.days_, *full.calendar_);
                if (!input)
                    return None();
                return ReferenceDate::from_date(*input, ym);
            }
            if (ym)
                return ReferenceDate::year_month(full.year_, full.month_, 1);
            return ReferenceDate::month_day(full.year_, full.month_, full.day_, false);
        }
        if (!(ym ? short_year_month() : short_month_day()) || !calendar_ ||
            *calendar_ != CalendarId::Iso)
            return None();
        if (ym)
            return ReferenceDate::year_month(year_, month_, 1);
        return ReferenceDate::month_day(year_, month_, day_, false);
    }
    auto plain_time() -> Option<PlainTime> {
        auto full = *this;
        if (full.date_time(true) && !full.utc_)
            return Some(PlainTime{full.time_});
        if (!take('T') && !take('t')) {
            auto ambiguous = *this;
            if (ambiguous.short_date())
                return None();
        }
        if (!clock(time_, false))
            return None();
        if ((peek() == '-' || peek() == '+') && !numeric_offset(offset_, false))
            return None();
        if (!annotations())
            return None();
        return Some(PlainTime{time_});
    }
    auto plain_date_time() -> Option<PlainDateTime> {
        auto result = plain_date(false);
        if (!result)
            return None();
        return Some(PlainDateTime{result->date, {time_}});
    }
    auto plain_date(bool relative) -> Option<RelativeDate> {
        if (!date_time(false) || !calendar_ || (utc_ && !(relative && zone_)))
            return None();
        auto date = PlainDate::from_day(days_, *calendar_);
        if (!date)
            return None();
        if (!relative || !zone_)
            return Some(RelativeDate{*date, None()});
        auto fields = zoned_fields(*date);
        if (!fields)
            return None();
        auto result = fields->resolve(OffsetMode::Reject);
        if (!result)
            return None();
        return Some(RelativeDate{result->local().date, result});
    }
    auto zoned_fields(PlainDate date) const -> Option<ZonedFields> {
        if (!zone_id_)
            return None();
        ZonedFields result{{date, {time_}}, *zone_id_, None(), utc_, !subminute_, !has_time_};
        if (has_offset_)
            result.offset = Some(Integer(offset_));
        return Some(result);
    }
    auto zoned() -> Option<ZonedFields> {
        if (!date_time(false) || !calendar_ || !zone_)
            return None();
        auto date = PlainDate::from_day(days_, *calendar_);
        if (!date)
            return None();
        return zoned_fields(*date);
    }
    auto offset() -> Option<Integer> {
        if (!numeric_offset(offset_, false) || pos_ != text_.len())
            return None();
        return Some(offset_);
    }
    auto instant() -> Option<Instant> {
        if (!date_time(true) || !has_offset_)
            return None();
        return Instant::from_parts(days_, time_ - offset_);
    }
    auto zone(bool id_only) -> Option<TimeZone> {
        if (zone_name() && pos_ == text_.len())
            return zone_id_;
        pos_ = usize();
        if (id_only)
            return None();
        zone_id_ = None();
        if (!date_time(false))
            return None();
        if (zone_)
            return zone_id_;
        if (!has_offset_ || subminute_)
            return None();
        return Some(utc_ ? TimeZone{} : TimeZone{None(), offset_});
    }
};
} // namespace vecjs::temporal

export namespace vecjs::temporal {
inline auto parse_reference(const JsString &text, bool ym) -> Option<ReferenceDate> {
    return IsoReader(text).reference(ym);
}
inline auto parse_time(const JsString &text) -> Option<PlainTime> {
    return IsoReader(text).plain_time();
}
inline auto parse_date_time(const JsString &text) -> Option<PlainDateTime> {
    return IsoReader(text).plain_date_time();
}
inline auto parse_offset(const JsString &text) -> Option<Integer> {
    return IsoReader(text).offset();
}
inline auto parse_date(const JsString &text, bool relative) -> Option<RelativeDate> {
    return IsoReader(text).plain_date(relative);
}
inline auto parse_calendar(const JsString &text, bool id_only) -> Option<CalendarId> {
    return IsoReader(text).calendar(id_only);
}
inline auto parse_instant(const JsString &text) -> Option<Instant> {
    return IsoReader(text).instant();
}
inline auto parse_zone(const JsString &text, bool id_only = false) -> Option<TimeZone> {
    return IsoReader(text).zone(id_only);
}
inline auto parse_zoned(const JsString &text) -> Option<ZonedFields> {
    return IsoReader(text).zoned();
}
inline void append_offset(date::DateText &output, Integer offset) {
    output.character(offset < 0 ? '-' : '+');
    auto minutes = unsigned((offset < 0 ? -offset : offset) / minute);
    output.digits(minutes / 60, 2);
    output.character(':');
    output.digits(minutes % 60, 2);
    if (offset % minute) {
        output.character(':');
        output.digits(unsigned((offset < 0 ? -offset : offset) % minute / second), 2);
    }
}
inline void append_zone(date::DateText &output, TimeZone zone) {
    if (zone.name) {
        for (auto byte : zone.name->name().as_bytes())
            output.character(char(byte.to_primitive()));
    } else
        append_offset(output, zone.fixed_offset);
}
inline auto format(Instant value, int digits, Option<TimeZone> zone) -> JsString {
    date::DateText output;
    auto offset = zone ? zone->offset_at(value) : 0;
    auto parts = value.local_parts(offset);
    date::append_iso(output, parts, digits != -2);
    append_fraction(output, value.fraction(), digits);
    if (zone) {
        append_offset(output, minute_offset(offset));
    } else {
        output.character('Z');
    }
    return output.finish();
}
} // namespace vecjs::temporal
