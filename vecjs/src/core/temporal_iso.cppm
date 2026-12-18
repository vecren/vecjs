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
    bool has_offset_{}, subminute_{}, zone_{};
    Option<Integer> zone_offset_;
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
            zone_offset_ = Some(value);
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
            zone_offset_ = Some(Integer(0));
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

    auto short_date() -> bool {
        bool prefix = peek() == '-' && at(pos_ + usize(1)) == '-';
        if (prefix)
            pos_ += usize(2);
        int month = number(2);
        take('-');
        int d = number(2);
        if (month >= 1 && month <= 12 && d >= 1 &&
            unsigned(d) <= PlainDate::month_length(1972, month) &&
            (peek() == '[' || pos_ == text_.len()))
            return annotations();
        if (prefix)
            return false;
        pos_ = usize();
        bool negative = take('-');
        int y = number(negative || take('+') ? 6 : 4);
        if (y < 0 || (negative && y == 0))
            return false;
        take('-');
        month = number(2);
        return month >= 1 && month <= 12 && annotations();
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
        if (!zone_offset_)
            return None();
        Option<Integer> offset;
        if (has_offset_)
            offset = Some(offset_);
        return RelativeDate::fixed(*date, time_, *zone_offset_, offset, utc_);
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
    auto zone() -> Option<Integer> {
        if (zone_name() && pos_ == text_.len())
            return zone_offset_;
        pos_ = usize();
        zone_offset_ = None();
        if (!date_time(false))
            return None();
        if (zone_)
            return zone_offset_;
        if (!has_offset_ || subminute_)
            return None();
        return Some(offset_);
    }
};
} // namespace vecjs::temporal

export namespace vecjs::temporal {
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
inline auto parse_fixed_zone(const JsString &text) -> Option<Integer> {
    return IsoReader(text).zone();
}
inline auto format(Instant value, int digits, Option<Integer> offset) -> JsString {
    date::DateText output;
    auto parts = value.local_parts(offset ? *offset : 0);
    date::append_iso(output, parts, digits != -2);
    append_fraction(output, value.fraction(), digits);
    if (offset) {
        output.character(*offset < 0 ? '-' : '+');
        auto minutes = unsigned((*offset < 0 ? -*offset : *offset) / minute);
        output.digits(minutes / 60, 2);
        output.character(':');
        output.digits(minutes % 60, 2);
    } else {
        output.character('Z');
    }
    return output.finish();
}
} // namespace vecjs::temporal
