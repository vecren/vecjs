module;
#include <rstd/macro.hpp>

export module vecjs:core.value.string;
import rstd;
import :core.unicode.query;
import :core.unicode.normalization;

using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;

export namespace vecjs {

enum class NormalizationForm { NFC, NFD, NFKC, NFKD };

class JsString {
    Rc<Vec<u16>> units_;

    explicit JsString(Vec<u16> units) : units_(make_rc<Vec<u16>>(rstd::move(units))) {}

  public:
    JsString() = default;

    static auto from_units(Vec<u16> units) -> JsString { return JsString(rstd::move(units)); }

    static void append_code_point(Vec<u16> &units, rstd::uint32_t value) {
        rstd_assert(value <= 0x10ffff);
        if (value <= 0xffff) {
            units.push(u16(static_cast<rstd::uint16_t>(value)));
        } else {
            value -= 0x10000;
            units.push(u16(static_cast<rstd::uint16_t>(0xd800 + (value >> 10))));
            units.push(u16(static_cast<rstd::uint16_t>(0xdc00 + (value & 0x3ff))));
        }
    }

    static auto from_utf8(ref<str> text) -> JsString {
        Vec<u16> units;
        for (auto cp : text.chars())
            append_code_point(units, cp.to_primitive());
        return from_units(rstd::move(units));
    }
    static auto from_utf8_lossy(slice<u8> bytes) -> JsString {
        Vec<u16> units;
        usize offset{};
        while (offset < bytes.len()) {
            auto remaining = slice<u8>::from_raw_parts(bytes.as_raw_ptr() + offset.to_primitive(), bytes.len() - offset);
            auto parsed = rstd::str_::from_utf8(remaining);
            auto valid = parsed.is_ok() ? remaining.len() : parsed.unwrap_err().valid_up_to();
            auto prefix = parsed.is_ok() ? parsed.unwrap() : rstd::str_::from_utf8(
                slice<u8>::from_raw_parts(remaining.as_raw_ptr(), valid)).unwrap();
            for (auto cp : prefix.chars())
                append_code_point(units, cp.to_primitive());
            offset += valid;
            if (parsed.is_ok()) break;
            units.push(u16(0xfffd));
            auto length = parsed.unwrap_err().error_len();
            if (length.is_none()) break;
            offset += usize(length->to_primitive());
        }
        return from_units(rstd::move(units));
    }

    auto units() const -> slice<u16> { return units_ ? units_->as_slice() : slice<u16>{}; }

    auto length() const -> usize { return units().len(); }
    auto empty() const -> bool { return length() == usize(); }
    auto at(usize index) const -> u16 { return units()[index]; }

    auto substring(usize start, usize end) const -> JsString {
        rstd_assert(start <= end && end <= length());
        Vec<u16> result;
        result.reserve(end - start);
        for (auto i = start; i < end; ++i)
            result.push(u16(at(i)));
        return from_units(rstd::move(result));
    }
    auto code_point_at(usize index) const -> rstd::uint32_t {
        auto first = at(index).to_primitive();
        if (first >= 0xd800 && first <= 0xdbff && index + usize(1) < length()) {
            auto second = at(index + usize(1)).to_primitive();
            if (second >= 0xdc00 && second <= 0xdfff)
                return 0x10000 + ((first - 0xd800) << 10) + second - 0xdc00;
        }
        return first;
    }
    auto is_well_formed() const -> bool {
        for (usize index{}; index < length(); ++index) {
            auto unit = at(index).to_primitive();
            if (unit >= 0xd800 && unit <= 0xdbff) {
                if (index + usize(1) >= length())
                    return false;
                auto next = at(index + usize(1)).to_primitive();
                if (next < 0xdc00 || next > 0xdfff)
                    return false;
                ++index;
            } else if (unit >= 0xdc00 && unit <= 0xdfff) {
                return false;
            }
        }
        return true;
    }
    auto to_well_formed() const -> JsString {
        if (is_well_formed())
            return *this;
        Vec<u16> result;
        result.reserve(length());
        for (usize index{}; index < length(); ++index) {
            auto unit = at(index).to_primitive();
            if (unit >= 0xd800 && unit <= 0xdbff && index + usize(1) < length()) {
                auto next = at(index + usize(1)).to_primitive();
                if (next >= 0xdc00 && next <= 0xdfff) {
                    result.push(u16(unit));
                    result.push(u16(next));
                    ++index;
                    continue;
                }
            }
            result.push(u16(unit >= 0xd800 && unit <= 0xdfff ? 0xfffd : unit));
        }
        return from_units(rstd::move(result));
    }
    auto case_convert(bool lower) const -> JsString {
        Vec<unsigned> points;
        for (usize index{}; index < length();) {
            auto cp = code_point_at(index);
            points.push(unsigned(cp));
            index += usize(cp > 0xffff ? 2 : 1);
        }
        Vec<u16> output;
        output.reserve(length());
        for (usize index{}; index < points.len(); ++index) {
            auto cp = points[index];
            if (lower && cp == 0x03a3) {
                bool before = false;
                for (auto previous = index; previous > usize();) {
                    auto candidate = points[--previous];
                    if (unicode::case_ignorable(candidate))
                        continue;
                    before = unicode::cased(candidate);
                    break;
                }
                bool after = false;
                for (auto next = index + usize(1); next < points.len(); ++next) {
                    auto candidate = points[next];
                    if (unicode::case_ignorable(candidate))
                        continue;
                    after = unicode::cased(candidate);
                    break;
                }
                if (before && !after) {
                    append_code_point(output, 0x03c2);
                    continue;
                }
            }
            auto mapping = lower ? unicode::lowercase(cp) : unicode::uppercase(cp);
            if (mapping.size > 0)
                append_code_point(output, mapping.first);
            if (mapping.size > 1)
                append_code_point(output, mapping.second);
            if (mapping.size > 2)
                append_code_point(output, mapping.third);
        }
        return from_units(rstd::move(output));
    }
    auto to_lowercase() const -> JsString { return case_convert(true); }
    auto to_uppercase() const -> JsString { return case_convert(false); }
    auto locale_compare(const JsString &other) const -> int {
        auto left = normalize(NormalizationForm::NFD);
        auto right = other.normalize(NormalizationForm::NFD);
        if (left < right)
            return -1;
        if (right < left)
            return 1;
        return 0;
    }
    auto normalize(NormalizationForm form) const -> JsString {
        Vec<unsigned> points;
        for (usize index{}; index < length();) {
            auto cp = code_point_at(index);
            points.push(unsigned(cp));
            index += usize(cp > 0xffff ? 2 : 1);
        }
        bool compatibility = form == NormalizationForm::NFKC || form == NormalizationForm::NFKD;
        bool composed = form == NormalizationForm::NFC || form == NormalizationForm::NFKC;
        auto normalized = normalization::normalize(points.as_slice(), compatibility, composed);
        Vec<u16> output;
        for (auto cp : normalized)
            append_code_point(output, cp);
        return from_units(rstd::move(output));
    }
    auto index_of(const JsString &needle, usize start) const -> Option<usize> {
        if (needle.length() > length() || start > length() - needle.length())
            return None();
        auto last = length() - needle.length();
        for (auto i = start;; ++i) {
            usize j;
            while (j < needle.length() && at(i + j) == needle.at(j))
                ++j;
            if (j == needle.length())
                return Some(usize(i));
            if (i == last)
                return None();
        }
    }
    auto last_index_of(const JsString &needle, usize start) const -> Option<usize> {
        if (needle.length() > length())
            return None();
        auto last = length() - needle.length();
        auto i = start < last ? start : last;
        for (;;) {
            usize j;
            while (j < needle.length() && at(i + j) == needle.at(j))
                ++j;
            if (j == needle.length())
                return Some(usize(i));
            if (i == usize())
                return None();
            --i;
        }
    }

    auto concat(const JsString &other) const -> JsString {
        Vec<u16> result;
        result.reserve(length() + other.length());
        for (auto unit : units())
            result.push(u16(unit));
        for (auto unit : other.units())
            result.push(u16(unit));
        return from_units(rstd::move(result));
    }

    // Host display replaces isolated surrogates; language values retain them.
    auto to_utf8_lossy() const -> String {
        String output;
        auto text = units();
        for (usize i{}; i < text.len(); ++i) {
            rstd::uint32_t cp = text[i].to_primitive();
            if (cp >= 0xd800 && cp <= 0xdbff && i + usize(1) < text.len()) {
                auto next = text[i + usize(1)].to_primitive();
                if (next >= 0xdc00 && next <= 0xdfff) {
                    cp = 0x10000 + ((cp - 0xd800) << 10) + next - 0xdc00;
                    ++i;
                }
            }
            if (cp >= 0xd800 && cp <= 0xdfff)
                cp = 0xfffd;
            output.push(static_cast<char32_t>(cp));
        }
        return output;
    }

    friend auto operator==(const JsString &a, const JsString &b) -> bool {
        if (a.length() != b.length())
            return false;
        for (usize i{}; i < a.length(); ++i)
            if (a.at(i) != b.at(i))
                return false;
        return true;
    }

    friend auto operator<(const JsString &a, const JsString &b) -> bool {
        auto count = a.length() < b.length() ? a.length() : b.length();
        for (usize i{}; i < count; ++i) {
            if (a.at(i) != b.at(i))
                return a.at(i) < b.at(i);
        }
        return a.length() < b.length();
    }
};

} // namespace vecjs
