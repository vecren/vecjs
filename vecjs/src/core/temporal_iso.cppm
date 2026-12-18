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
    bool has_offset_{}, subminute_{}, zone_{};
    Option<FixedZone> zone_id_;
    bool utc_{}, iso_{true};
    auto iso_name(usize start) const -> bool {
        constexpr char name[] = "iso8601";
        if (pos_ - start != usize(7))
            return false;
        for (unsigned i = 0; i < 7; ++i)
            if ((at(start + usize(i)) | 32) != unsigned(name[i]))
                return false;
        return true;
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
            zone_id_ = Some(FixedZone{value, false});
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
        if (pos_ - start == usize(3) && (at(start) | 32) == 'u' &&
            (at(start + usize(1)) | 32) == 't' && (at(start + usize(2)) | 32) == 'c')
            zone_id_ = Some(FixedZone{});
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
                    iso_ = iso_name(value);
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
    auto calendar(bool id_only) -> bool {
        pos_ = text_.len();
        if (iso_name(usize()))
            return true;
        if (id_only)
            return false;
        pos_ = usize();
        if (date_time(false))
            return iso_;
        pos_ = usize();
        if (peek() == 'T' || peek() == 't')
            ++pos_;
        if (clock(time_, false)) {
            if (peek() == '-' || peek() == '+') {
                if (numeric_offset(offset_, false) && annotations())
                    return iso_;
            } else if (annotations())
                return iso_;
        }
        pos_ = usize();
        return short_date() && iso_;
    }
    auto reference(bool ym) -> Option<ReferenceDate> {
        auto full = *this;
        if (full.date_time(false)) {
            if (full.utc_ || !full.iso_)
                return None();
            if (ym)
                return ReferenceDate::year_month(full.year_, full.month_, 1);
            return ReferenceDate::month_day(full.year_, full.month_, full.day_, false);
        }
        if (!(ym ? short_year_month() : short_month_day()) || !iso_)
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
        if (!date_time(false) || !iso_ || (utc_ && !(relative && zone_)))
            return None();
        auto date = PlainDate::from_day(days_);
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
        return Some(result->relative());
    }
    auto zoned_fields(PlainDate date) const -> Option<ZonedFields> {
        if (!zone_id_)
            return None();
        ZonedFields result{{date, {time_}}, *zone_id_, None(), utc_};
        if (has_offset_)
            result.offset = Some(Integer(offset_));
        return Some(result);
    }
    auto zoned() -> Option<ZonedFields> {
        if (!date_time(false) || !iso_ || !zone_)
            return None();
        auto date = PlainDate::from_day(days_);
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
    auto zone(bool id_only) -> Option<FixedZone> {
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
        return Some(FixedZone{offset_, utc_});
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
inline auto iso_calendar(const JsString &text, bool id_only) -> bool {
    return IsoReader(text).calendar(id_only);
}
inline auto parse_instant(const JsString &text) -> Option<Instant> {
    return IsoReader(text).instant();
}
inline auto parse_zone(const JsString &text, bool id_only = false) -> Option<FixedZone> {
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
}
inline void append_zone(date::DateText &output, FixedZone zone) {
    if (zone.utc)
        output.append("UTC");
    else
        append_offset(output, zone.offset);
}
inline auto format(Instant value, int digits, Option<Integer> offset) -> JsString {
    date::DateText output;
    auto parts = value.local_parts(offset ? *offset : 0);
    date::append_iso(output, parts, digits != -2);
    append_fraction(output, value.fraction(), digits);
    if (offset) {
        append_offset(output, *offset);
    } else {
        output.character('Z');
    }
    return output.finish();
}
} // namespace vecjs::temporal
