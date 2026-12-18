export module vecjs:core.temporal_duration;
export import :core.temporal;
import :core.value.bigint;
import :core.value.string;
import :core.date;
import rstd;
using namespace rstd::prelude;

export namespace vecjs::temporal {
constexpr Integer scales[] = {0, 0, 0, day, hour, minute, second, 1000000, 1000, 1};
inline auto rounded_total(JsBigInt total, Integer increment, Rounding mode, Integer multiplier = 1)
    -> JsBigInt {
    if (increment == 1 && multiplier == 1)
        return total;
    bool negative = total.negative();
    if (negative)
        total = total.negate();
    auto scale = JsBigInt::from_i64(increment).multiply(JsBigInt::from_i64(multiplier));
    auto quotient = total.divide(scale).unwrap();
    auto remainder = total.remainder(scale).unwrap();
    if (round_up(!remainder.is_zero(), remainder.add(remainder).compare(scale), mode,
                 (quotient.to_uint64_bits() & 1) != 0))
        quotient = quotient.add(JsBigInt::from_i64(1));
    auto result = quotient.multiply(scale);
    return negative ? result.negate() : result;
}

inline auto total_in_units(JsBigInt ns, Integer scale) -> double {
    // The smallest nonzero result is 1 ns / day. Keep a sticky bit past binary64 precision.
    auto divisor = JsBigInt::from_i64(scale);
    auto scaled = ns.shift_left(JsBigInt::from_i64(112)).unwrap();
    auto quotient = scaled.divide(divisor).unwrap();
    if (!scaled.remainder(divisor).unwrap().is_zero() && !(quotient.to_uint64_bits() & 1))
        quotient = quotient.add(JsBigInt::from_i64(ns.negative() ? -1 : 1));
    return quotient.to_double_scaled(112);
}

struct Duration {
    double fields[10]{};
    auto sign() const -> int {
        for (double field : fields)
            if (field != 0)
                return field < 0 ? -1 : 1;
        return 0;
    }
    void negate() {
        for (double &field : fields)
            if (field != 0)
                field = -field;
    }
    auto largest() const -> unsigned {
        for (unsigned i = 0; i < 9; ++i)
            if (fields[i] != 0)
                return i;
        return 9;
    }
    auto total(unsigned first = 3) const -> JsBigInt {
        JsBigInt result;
        for (unsigned i = first; i < 10; ++i) {
            if (fields[i] == 0)
                continue;
            auto exact = JsBigInt::from_integral_double(fields[i]).unwrap();
            result = result.add(exact.multiply(JsBigInt::from_i64(scales[i])));
        }
        return result;
    }
    auto valid() const -> bool {
        auto direction = sign();
        for (unsigned i = 0; i < 10; ++i) {
            auto number = f64(fields[i]);
            if (!number.is_finite() || number.trunc() != number || fields[i] * direction < 0 ||
                (i < 3 && number.abs() >= f64(4294967296.0)))
                return false;
        }
        auto sum = total();
        if (sum.negative())
            sum = sum.negate();
        return sum.compare(JsBigInt::from_u64(1ULL << 53).multiply(JsBigInt::from_i64(second))) < 0;
    }
    void balance_months(Integer count, unsigned largest) {
        if (largest == 0)
            fields[0] = count / 12;
        if (largest <= 1)
            fields[1] = largest == 0 ? count % 12 : count;
    }
    void balance(JsBigInt ns, unsigned first) {
        for (unsigned i = first; i < 10; ++i) {
            auto scale = JsBigInt::from_i64(scales[i]);
            fields[i] = ns.divide(scale).unwrap().to_double();
            ns = ns.remainder(scale).unwrap();
        }
    }
};

inline auto add_date(PlainDate start, const Duration &duration, int direction = 1,
                     bool constrain = true) -> Option<PlainDate> {
    auto months = Integer(duration.fields[0]) * 12 + Integer(duration.fields[1]);
    auto days = Integer(duration.fields[2]) * 7 +
                Integer(duration.total().divide(JsBigInt::from_i64(day)).unwrap().to_double());
    return start.add(months * direction, days * direction, constrain);
}

inline auto parse_duration(const JsString &text) -> Option<Duration> {
    auto units = text.units();
    usize pos{};
    auto peek = [&]() -> unsigned { return pos < units.len() ? units[pos].to_primitive() : 0; };
    auto digit = [&]() { return peek() >= '0' && peek() <= '9'; };
    bool negative = peek() == '-';
    if (negative || peek() == '+')
        ++pos;
    if ((peek() | 32) != 'p')
        return None();
    ++pos;
    unsigned next = 0;
    bool time = false;
    bool empty = true;
    Duration result;
    while (pos < units.len()) {
        if (!time && (peek() | 32) == 't') {
            ++pos;
            time = true;
            next = 4;
        }
        if (!digit())
            return None();
        Integer whole = 0;
        while (digit()) {
            whole = whole * 10 + peek() - '0';
            if (whole >= 9007199254740992LL)
                return None();
            ++pos;
        }
        bool decimal = peek() == '.' || peek() == ',';
        Integer fraction = 0;
        if (decimal) {
            if (!time)
                return None();
            ++pos;
            if (!digit())
                return None();
            for (Integer factor = 100000000; factor && digit(); factor /= 10) {
                fraction += factor * (peek() - '0');
                ++pos;
            }
        }
        constexpr char suffix[] = "ymwdhms";
        unsigned end = time ? 7 : 4;
        while (next < end && (peek() | 32) != unsigned(suffix[next]))
            ++next;
        if (next == end)
            return None();
        ++pos;
        result.fields[next] = double(whole);
        empty = false;
        if (decimal) {
            if (pos != units.len())
                return None();
            auto ns = fraction * (scales[next] / second);
            for (unsigned i = next + 1; i < 10; ++i) {
                result.fields[i] = double(ns / scales[i]);
                ns %= scales[i];
            }
        }
        ++next;
    }
    if (empty || !result.valid())
        return None();
    if (negative)
        result.negate();
    return Some(result);
}

inline auto format_duration(Duration value, int digits) -> JsString {
    date::DateText out;
    if (value.sign() < 0) {
        out.character('-');
        value.negate();
    }
    out.character('P');
    constexpr char suffix[] = "YMWDHM";
    auto field = [&](Integer n, char unit) {
        unsigned width = 1;
        for (auto tmp = n; tmp >= 10; tmp /= 10)
            ++width;
        if (width > 9) {
            out.digits(unsigned(n / 1000000000), width - 9);
            width = 9;
        }
        out.digits(unsigned(n % 1000000000), width);
        if (unit)
            out.character(unit);
    };
    for (unsigned i = 0; i < 4; ++i)
        if (value.fields[i])
            field(static_cast<Integer>(value.fields[i]), suffix[i]);
    auto ns = value.total(6);
    bool seconds = !ns.is_zero() || value.sign() == 0 || digits >= 0;
    if (value.fields[4] || value.fields[5] || seconds)
        out.character('T');
    for (unsigned i = 4; i < 6; ++i)
        if (value.fields[i])
            field(static_cast<Integer>(value.fields[i]), suffix[i]);
    if (seconds) {
        auto billion = JsBigInt::from_i64(second);
        field(static_cast<Integer>(ns.divide(billion).unwrap().to_uint64_bits()), 0);
        append_fraction(out, unsigned(ns.remainder(billion).unwrap().to_uint64_bits()), digits);
        out.character('S');
    }
    return out.finish();
}
} // namespace vecjs::temporal
