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
            direction * Integer(delta.fields[0]), direction * Integer(delta.fields[1]),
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

inline auto add_zoned(ZonedDateTime start, const Duration &delta, int direction, bool constrain)
    -> Option<ZonedDateTime> {
    if (delta.largest() <= 3) {
        auto local = start.local();
        auto date = local.date.add(
            direction * Integer(delta.fields[0]), direction * Integer(delta.fields[1]),
            direction * (Integer(delta.fields[2]) * 7 + Integer(delta.fields[3])), constrain);
        if (!date)
            return None();
        auto moved = ZonedDateTime::from_local({*date, local.time}, start.zone);
        if (!moved)
            return None();
        start = *moved;
    }
    auto ns = delta.total(4);
    if (!ns.is_zero()) {
        auto result = Instant::from_nanoseconds(
            start.instant.nanoseconds().add(direction < 0 ? ns.negate() : ns));
        if (!result)
            return None();
        start.instant = *result;
    }
    return Some(start);
}

struct DateSpan {
    PlainDate start;
    PlainDate end;
    Integer remainder{};
    Option<ZonedDateTime> origin{};
    Option<Instant> target{};

    static auto at(ZonedDateTime start, PlainDate date) -> Option<ZonedDateTime> {
        auto local = start.local();
        if (date.days == local.date.days)
            return Some(start);
        return ZonedDateTime::from_local({date, local.time}, start.zone);
    }
    static auto between(ZonedDateTime a, ZonedDateTime b) -> Option<DateSpan> {
        auto first = a.local(), last = b.local();
        auto sign = a.instant.compare(b.instant) <= 0 ? 1 : -1;
        if ((last.date.days - first.date.days) * sign <= 0)
            last.date = first.date;
        else if ((last.time.ns - first.time.ns) * sign < 0)
            last.date.days -= sign;
        // A skipped date or time can still move the anniversary beyond the target.
        for (;;) {
            auto anchor = at(a, last.date);
            if (anchor && anchor->instant.compare(b.instant) * sign <= 0) {
                auto remainder = b.instant.nanoseconds().subtract(anchor->instant.nanoseconds());
                return Some(DateSpan{first.date, last.date, Integer(remainder.to_double()), Some(a),
                                     Some(b.instant)});
            }
            if (last.date.days == first.date.days)
                return None();
            last.date.days -= sign;
        }
    }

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
        if (origin.zoned) {
            auto end = add_zoned(*origin.zoned, value, 1, true);
            if (!end)
                return None();
            return between(*origin.zoned, *end);
        }
        auto date = add_date(origin.date, value);
        if (!date)
            return None();
        auto ns = value.total().remainder(JsBigInt::from_i64(day)).unwrap();
        auto rest = Integer(ns.to_double());
        if (origin.date.days < -100000000 || (date->days == -100000001 && rest <= 0))
            return None();
        return Some(DateSpan{origin.date, *date, rest});
    }
    auto total() const -> JsBigInt {
        if (origin)
            return target->nanoseconds().subtract(origin->instant.nanoseconds());
        return day_ns(end.days - start.days).add(JsBigInt::from_i64(remainder));
    }
    auto elapsed(PlainDate date) const -> Option<JsBigInt> {
        if (!origin)
            return Some(day_ns(date.days - start.days));
        auto anchor = at(*origin, date);
        if (!anchor)
            return None();
        return Some(anchor->instant.nanoseconds().subtract(origin->instant.nanoseconds()));
    }
    auto sign() const -> int {
        return end.days == start.days ? (remainder < 0 ? -1 : 1) : end.days < start.days ? -1 : 1;
    }
    auto difference(bool years) const -> Option<liintl::DateDifference> {
        return liintl::date_difference(start.calendar, start.days, end.days, years);
    }
    struct Window {
        Integer units;
        JsBigInt width;
        JsBigInt elapsed;
    };
    auto window(unsigned unit, liintl::DateDifference prefix, Integer increment) const
        -> Option<Window> {
        auto anchor = start.add(prefix.years, prefix.months, 0, true);
        if (!anchor)
            return None();
        Integer day_step = unit == 2 ? 7 : 1;
        Integer n;
        if (unit >= 2) {
            n = (end.days - anchor->days) / day_step;
        } else {
            auto span = difference(unit == 0 || prefix.years != 0);
            if (!span)
                return None();
            n = unit == 0 ? span->years : span->months;
        }
        n = n / increment * increment;
        auto boundary = [&](Integer count) -> Option<JsBigInt> {
            auto date = start.add(prefix.years + (unit == 0 ? count : 0),
                                  prefix.months + (unit == 1 ? count : 0),
                                  unit >= 2 ? count * day_step : 0, true);
            if (!date)
                return None();
            auto ns = elapsed(*date);
            if (ns && sign() < 0)
                *ns = ns->negate();
            return ns;
        };
        auto lower = boundary(n);
        auto upper = boundary(n + sign() * increment);
        if (!lower || !upper)
            return None();
        auto distance = total();
        if (sign() < 0)
            distance = distance.negate();
        // A clamped anniversary or skipped day can move the target into the next window.
        if (distance.compare(*upper) > 0 || upper->compare(*lower) == 0) {
            n += increment * sign();
            lower = rstd::move(upper);
            upper = boundary(n + sign() * increment);
            if (!upper)
                return None();
        }
        return Some(Window{n, upper->subtract(*lower), distance.subtract(*lower)});
    }
    auto total_in(unsigned unit) const -> Option<double> {
        if (unit > 3 || (unit == 3 && !origin))
            return Some(total_in_units(total(), scales[unit]));
        auto w = window(unit, {}, 1);
        if (!w)
            return None();
        auto numerator = w->width.multiply(JsBigInt::from_i64(w->units))
                             .add(sign() < 0 ? w->elapsed.negate() : w->elapsed);
        if (w->width.is_zero())
            return None();
        return Some(total_in_units(numerator, Integer(w->width.to_uint64_bits())));
    }
    auto rounded(unsigned largest, unsigned smallest, Integer increment, Rounding mode) const
        -> Option<Duration> {
        Duration result;
        if (largest >= 4) {
            result.balance(rounded_total(total(), increment, mode), largest);
            return Some(result);
        }
        liintl::DateDifference prefix;
        if (largest < 2 && smallest > largest) {
            auto span = difference(largest == 0);
            if (!span)
                return None();
            prefix.years = span->years;
            if (smallest > 1)
                prefix.months = span->months;
        }
        if (smallest < 3) {
            auto w = window(smallest, prefix, increment);
            if (!w)
                return None();
            auto &width = w->width;
            auto half = w->elapsed.add(w->elapsed).compare(width);
            auto up = w->elapsed.compare(width) == 0 ||
                      round_up(!w->elapsed.is_zero(), half, mode, (w->units / increment) % 2 != 0);
            auto n = w->units + (up ? increment * sign() : 0);
            if (smallest == 2)
                result.fields[2] = n;
            else if (smallest == 0)
                prefix.years = n;
            else {
                prefix.months = n;
                if (largest == 0 && up) {
                    auto next = start.add(prefix.years + sign(), 0, 0, true);
                    auto rounded = start.add(prefix.years, n, 0, true);
                    if (next && rounded && (rounded->days - next->days) * sign() >= 0) {
                        prefix.years += sign();
                        prefix.months = 0;
                    }
                }
            }
        } else {
            auto anchor = start.add(prefix.years, prefix.months, 0, true);
            if (!anchor)
                return None();
            auto days = end.days - anchor->days;
            JsBigInt rounded;
            if (origin) {
                if (smallest == 3) {
                    auto w = window(smallest, prefix, increment);
                    if (!w)
                        return None();
                    auto half = w->elapsed.add(w->elapsed).compare(w->width);
                    bool up = round_up(!w->elapsed.is_zero(), half, mode,
                                       (w->units / increment) % 2 != 0);
                    days = w->units + (up ? increment * sign() : 0);
                } else {
                    rounded = rounded_total(JsBigInt::from_i64(remainder), increment, mode);
                    if (smallest != 9 || increment != 1) {
                        auto from = elapsed(end);
                        auto to = elapsed(PlainDate{end.days + sign(), end.calendar});
                        if (!from || !to)
                            return None();
                        auto width = to->subtract(*from);
                        if (rounded.compare(width) * sign() >= 0) {
                            days += sign();
                            rounded = rounded_total(rounded.subtract(width), increment, mode);
                        }
                    }
                }
            } else {
                auto rest = day_ns(days).add(JsBigInt::from_i64(remainder));
                auto ns = rounded_total(rest, smallest == 3 ? day : increment, mode,
                                        smallest == 3 ? increment : 1);
                days = Integer(ns.divide(JsBigInt::from_i64(day)).unwrap().to_double());
                rounded = ns.subtract(day_ns(days));
            }
            if (largest == 2) {
                result.fields[2] = days / 7;
                days %= 7;
            } else if (largest < 2 && (days - (end.days - anchor->days)) * sign() > 0) {
                auto next = start.add(prefix.years, prefix.months + sign(), 0, true);
                if (next && (anchor->days + days - next->days) * sign() >= 0) {
                    prefix.months += sign();
                    if (largest == 0) {
                        auto year = start.add(prefix.years + sign(), 0, 0, true);
                        if (year && (next->days - year->days) * sign() >= 0) {
                            prefix.years += sign();
                            prefix.months = 0;
                        }
                    }
                    days = 0;
                }
            }
            result.fields[3] = days;
            result.balance(rounded, 4);
        }
        result.fields[0] = prefix.years;
        result.fields[1] = prefix.months;
        return Some(result);
    }
};
} // namespace vecjs::temporal
