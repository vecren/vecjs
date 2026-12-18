export module vecjs:core.temporal_calendar;
export import :core.temporal_duration;
import :core.value.bigint;
import rstd;
using namespace rstd::prelude;

export namespace vecjs::temporal {
inline auto day_ns(Integer n) -> JsBigInt {
    return JsBigInt::from_i64(n).multiply(JsBigInt::from_i64(day));
}

inline auto add_time(PlainDateTime start, const Duration &delta, int direction, bool dated,
                     bool constrain) -> Option<PlainDateTime> {
    auto ns = delta.total(4);
    auto scale = JsBigInt::from_i64(day);
    auto time = start.time.ns + direction * Integer(ns.remainder(scale).unwrap().to_double());
    start.time.ns = date::modulo(time, day);
    if (dated) {
        auto carry =
            date::floor_div(time, day) + direction * Integer(ns.divide(scale).unwrap().to_double());
        auto date = start.date.add(
            direction * (Integer(delta.fields[0]) * 12 + Integer(delta.fields[1])),
            carry + direction * (Integer(delta.fields[2]) * 7 + Integer(delta.fields[3])),
            constrain);
        if (!date)
            return None();
        start.date = *date;
        if (!start.valid())
            return None();
    }
    return Some(start);
}

struct DateSpan {
    PlainDate start;
    PlainDate end;
    Integer remainder{};
    Option<Integer> utc_time{};

    static auto between(PlainDateTime a, PlainDateTime b) -> DateSpan {
        auto rest = b.time.ns - a.time.ns;
        if (a.date.days < b.date.days && rest < 0) {
            --b.date.days;
            rest += day;
        } else if (a.date.days > b.date.days && rest > 0) {
            ++b.date.days;
            rest -= day;
        }
        return DateSpan{a.date, b.date, rest};
    }
    static auto from_duration(RelativeDate origin, const Duration &value) -> Option<DateSpan> {
        auto date = add_date(origin.date, value);
        if (!date)
            return None();
        auto ns = value.total().remainder(JsBigInt::from_i64(day)).unwrap();
        auto rest = Integer(ns.to_double());
        if (origin.utc_time) {
            if (!Instant::from_parts(date->days, *origin.utc_time + rest))
                return None();
        } else if (origin.date.days < -100000000 || (date->days == -100000001 && rest <= 0))
            return None();
        return Some(DateSpan{origin.date, *date, rest, origin.utc_time});
    }
    auto total() const -> JsBigInt {
        return day_ns(end.days - start.days).add(JsBigInt::from_i64(remainder));
    }
    auto sign() const -> int {
        return end.days == start.days ? (remainder < 0 ? -1 : 1) : end.days < start.days ? -1 : 1;
    }
    auto months() const -> Integer {
        auto a = start.parts(), b = end.parts();
        auto count = (b.year - a.year) * 12 + Integer(b.month) - a.month;
        // For a date difference, compare the original day before clamping to month end.
        if (count > 0 && a.day > b.day)
            --count;
        if (count < 0 && a.day < b.day)
            ++count;
        return count;
    }
    struct Window {
        Integer units;
        Integer width;
        JsBigInt elapsed;
    };
    auto window(unsigned unit, Integer prefix, Integer increment) const -> Option<Window> {
        auto anchor = start.add(prefix, 0);
        if (!anchor)
            return None();
        Integer day_step = unit == 2 ? 7 : 1;
        Integer month_step = unit == 0 ? 12 : 1;
        auto n =
            unit >= 2 ? (end.days - anchor->days) / day_step : (months() - prefix) / month_step;
        n = n / increment * increment;
        auto at = [&](Integer count) -> Option<PlainDate> {
            auto date = unit >= 2 ? start.add(prefix, count * day_step)
                                  : start.add(prefix + count * month_step, 0);
            if (date && utc_time && !Instant::from_parts(date->days, *utc_time))
                return None();
            return date;
        };
        auto lower = at(n);
        auto upper = at(n + sign() * increment);
        if (!lower || !upper)
            return None();
        auto elapsed =
            day_ns((end.days - lower->days) * sign()).add(JsBigInt::from_i64(remainder * sign()));
        // An anniversary can be clamped to February 28. A nonzero time can then cross it.
        auto width = (upper->days - lower->days) * sign();
        if (elapsed.compare(day_ns(width)) > 0) {
            n += increment * sign();
            elapsed = elapsed.subtract(day_ns(width));
            auto next = at(n + sign() * increment);
            if (!next)
                return None();
            width = (next->days - upper->days) * sign();
        }
        return Some(Window{n, width, rstd::move(elapsed)});
    }
    auto total_in(unsigned unit) const -> Option<double> {
        if (unit > 3 || (unit == 3 && !utc_time))
            return Some(total_in_units(total(), scales[unit]));
        auto w = window(unit, 0, 1);
        if (!w)
            return None();
        auto numerator =
            day_ns(w->width * w->units).add(sign() < 0 ? w->elapsed.negate() : w->elapsed);
        return Some(total_in_units(numerator, w->width * day));
    }
    auto rounded(unsigned largest, unsigned smallest, Integer increment, Rounding mode) const
        -> Option<Duration> {
        Duration result;
        Integer count = largest < 2 ? months() : 0;
        if (smallest < 3) {
            Integer prefix = smallest == 2                   ? count
                             : smallest == 1 && largest == 0 ? count / 12 * 12
                                                             : 0;
            auto w = window(smallest, prefix, increment);
            if (!w)
                return None();
            auto width = day_ns(w->width);
            auto half = w->elapsed.add(w->elapsed).compare(width);
            auto up = w->elapsed.compare(width) == 0 ||
                      round_up(!w->elapsed.is_zero(), half, mode, (w->units / increment) % 2 != 0);
            auto n = w->units + (up ? increment * sign() : 0);
            if (smallest == 2)
                result.fields[2] = n;
            else {
                count = prefix + (smallest == 0 ? n * 12 : n);
                if (smallest == 1 && largest == 0 && up && n * sign() >= 12)
                    count = prefix + sign() * 12;
            }
        } else {
            auto anchor = start.add(count, 0);
            if (!anchor)
                return None();
            // Zoned rounding needs the adjacent local day even when the elapsed time is zero.
            if (utc_time && largest <= 3 && !(smallest == 9 && increment == 1)) {
                auto next = smallest == 3 ? (end.days - anchor->days) / increment * increment +
                                                sign() * increment + anchor->days
                                          : end.days + sign();
                if (!Instant::from_parts(next, *utc_time))
                    return None();
            }
            auto whole_days = day_ns(end.days - anchor->days);
            auto rest = JsBigInt::from_i64(remainder);
            // In a zone, half-even parity for time units starts after the whole local days.
            bool split = utc_time && largest <= 3 && smallest > 3;
            if (!split)
                rest = whole_days.add(rest);
            auto rounded = rounded_total(rest, smallest == 3 ? day : increment, mode,
                                         smallest == 3 ? increment : 1);
            if (split)
                rounded = whole_days.add(rounded);
            if (largest <= 2) {
                auto days = Integer(rounded.divide(JsBigInt::from_i64(day)).unwrap().to_double());
                if (largest == 2) {
                    result.fields[2] = days / 7;
                    rounded = rounded.subtract(day_ns(days / 7 * 7));
                } else if ((days - (end.days - anchor->days)) * sign() > 0) {
                    // Only a carry into another day can advance the calendar unit.
                    auto next = start.add(count + sign(), 0);
                    if (next && (anchor->days + days - next->days) * sign() >= 0) {
                        count += sign();
                        rounded = JsBigInt{};
                    }
                }
            }
            result.balance(rounded, largest < 3 ? 3 : largest);
        }
        result.balance_months(count, largest);
        return Some(result);
    }
};
} // namespace vecjs::temporal
