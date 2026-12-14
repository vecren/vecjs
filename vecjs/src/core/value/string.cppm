module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:core.value.string;
import rstd;
import :core.unicode.query;
import liunicode;
import :core.unicode.normalization;

using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;

export namespace vecjs {

enum class NormalizationForm { NFC, NFD, NFKC, NFKD };

class JsString {
    class ShortUnits {
        friend class JsString;
        static constexpr rstd::size_t capacity =
            (sizeof(Vec<u16>) - sizeof(unsigned)) / sizeof(u16);
        unsigned length;
        u16 data[capacity];

        [[gnu::always_inline]] static void copy(u16 *to, slice<u16> source) {
            const auto size = source.len();
            if (size == usize(1)) {
                *to = *source.as_raw_ptr();
            } else if (size == usize(2)) {
                to[0] = source.as_raw_ptr()[0];
                to[1] = source.as_raw_ptr()[1];
            } else if (!source.is_empty()) {
                rstd::slice_::copy_from_slice(rstd::mut_ref<u16[]>::from_raw_parts(to, size),
                                              source);
            }
        }

      public:
        ShortUnits() : length(0) {}

        auto view() const -> slice<u16> { return slice<u16>::from_raw_parts(data, usize(length)); }
        void push(u16 unit) {
            rstd_assert(length < capacity);
            data[length++] = unit;
        }
        [[gnu::always_inline]] void assign(slice<u16> prefix, slice<u16> suffix) {
            const auto total = prefix.len() + suffix.len();
            rstd_assert(total <= usize(capacity));
            copy(data, prefix);
            copy(data + prefix.len().to_primitive(), suffix);
            length = static_cast<unsigned>(total.to_primitive());
        }
        [[gnu::always_inline]] void extend_from_slice(slice<u16> source) {
            rstd_assert(source.len() <= usize(capacity - length));
            copy(data + length, source);
            length += static_cast<unsigned>(source.len().to_primitive());
        }
    };
    class Storage {
        RSTD_ENUM_DEFAULT(Storage, (Short), (Short, (ShortUnits units;)),
                          (Buffer, (Vec<u16> units;)))

        Storage(slice<u16> prefix, slice<u16> suffix) : Storage() {
            as_Short().units.assign(prefix, suffix);
        }
    };
    template <class T> struct ShortAllocator {
        static constexpr unsigned capacity = 8;
        static inline thread_local bool closed{};
        struct Pool {
            T *blocks[capacity];
            unsigned count{};
            ~Pool() {
                // Other thread-local strings may outlive the pool.
                closed = true;
                while (count)
                    ::alloc::dealloc(blocks[--count], rstd::alloc::Layout::make<T>());
            }
        };
        static auto pool() -> Pool * {
            if (closed)
                return nullptr;
            static thread_local Pool cache;
            return &cache;
        }
        template <class U> auto rebind() const -> ShortAllocator<U> { return {}; }
        auto allocate(rstd::size_t count) const -> T * {
            rstd_assert(count == 1);
            if (auto *cache = pool(); cache && cache->count)
                return cache->blocks[--cache->count];
            constexpr auto layout = rstd::alloc::Layout::make<T>();
            auto *block = ::alloc::alloc(layout);
            if (!block)
                ::alloc::handle_alloc_error(layout);
            return static_cast<T *>(block);
        }
        void deallocate(T *block, rstd::size_t count) const noexcept {
            rstd_assert(count == 1);
            if (auto *cache = pool(); cache && cache->count < capacity)
                cache->blocks[cache->count++] = block;
            else
                ::alloc::dealloc(block, rstd::alloc::Layout::make<T>());
        }
    };
    Rc<Storage> units_;

    static auto join_buffer(slice<u16> prefix, slice<u16> suffix) -> Vec<u16> {
        Vec<u16> result;
        result.reserve(prefix.len() + suffix.len());
        result.extend_from_slice(prefix);
        result.extend_from_slice(suffix);
        return result;
    }
    static auto from_buffer(Vec<u16> units) -> JsString {
        JsString result;
        result.units_ =
            make_rc<Storage, rstd::rc::StoragePolicy::Embed>(Storage::Buffer(rstd::move(units)));
        return result;
    }
    static auto concat_units(slice<u16> prefix, slice<u16> suffix) -> JsString {
        if (prefix.len() + suffix.len() > usize(ShortUnits::capacity))
            return from_buffer(join_buffer(prefix, suffix));
        JsString result;
        result.units_ = rstd::rc::allocate_make_rc<Storage, rstd::rc::StoragePolicy::Embed>(
            ShortAllocator<Storage>{}, prefix, suffix);
        return result;
    }

  public:
    JsString() = default;

    static auto from_units(Vec<u16> units) -> JsString {
        if (units.len() <= usize(ShortUnits::capacity))
            return from_slice(units.as_slice());
        return from_buffer(rstd::move(units));
    }
    static auto from_slice(slice<u16> units) -> JsString {
        return units.is_empty() ? JsString{} : concat_units(units, {});
    }

    static auto from_code_unit(u16 unit) -> JsString {
        static constexpr unsigned capacity = 128;
        static thread_local JsString cache[capacity];
        auto &entry = cache[unit.to_primitive() % capacity];
        if (auto *storage = entry.units_.get()) {
            auto &current = storage->as_Short().units.data[0];
            if (current == unit)
                return entry;
            // Reuse only when no previously returned string shares the code unit.
            if (entry.units_.is_unique()) {
                current = unit;
                return entry;
            }
        }
        entry = from_slice(slice<u16>::from_raw_parts(&unit, usize(1)));
        return entry;
    }

    template <class Error, class Fill>
    static auto from_bounded_units(usize upper_bound, Fill fill) -> Result<JsString, Error> {
        if (upper_bound <= usize(ShortUnits::capacity)) {
            ShortUnits units;
            rstd_try(fill(units));
            if (units.length == 1)
                return Ok(from_code_unit(units.data[0]));
            return Ok(from_slice(units.view()));
        }
        Vec<u16> units;
        rstd_try(fill(units));
        return Ok(from_units(rstd::move(units)));
    }

    static void append_code_point(auto &units, rstd::uint32_t value) {
        rstd_assert(value <= 0x10ffff);
        if (value <= 0xffff) {
            units.push(u16(static_cast<rstd::uint16_t>(value)));
        } else {
            value -= 0x10000;
            units.push(u16(static_cast<rstd::uint16_t>(0xd800 + (value >> 10))));
            units.push(u16(static_cast<rstd::uint16_t>(0xdc00 + (value & 0x3ff))));
        }
    }

    auto equals_ascii(ref<str> text) const -> bool {
        const auto input = units();
        if (input.len() != text.len())
            return false;
        usize i{};
        for (auto byte : text.bytes()) {
            if (byte.to_primitive() >= 0x80 || input[i++].to_primitive() != byte.to_primitive())
                return false;
        }
        return true;
    }

    static auto from_utf8(ref<str> text) -> JsString {
        // A UTF-8 byte count bounds the number of decoded UTF-16 code units.
        if (text.len() <= usize(ShortUnits::capacity)) {
            ShortUnits units;
            for (auto cp : text.chars())
                append_code_point(units, cp.to_primitive());
            return from_slice(units.view());
        }
        Vec<u16> units;
        for (auto cp : text.chars())
            append_code_point(units, cp.to_primitive());
        return from_units(rstd::move(units));
    }
    static auto from_utf8_lossy(slice<u8> bytes) -> JsString {
        Vec<u16> units;
        usize offset{};
        while (offset < bytes.len()) {
            auto remaining = slice<u8>::from_raw_parts(bytes.as_raw_ptr() + offset.to_primitive(),
                                                       bytes.len() - offset);
            auto parsed = rstd::str_::from_utf8(remaining);
            auto valid = parsed.is_ok() ? remaining.len() : parsed.unwrap_err().valid_up_to();
            auto prefix = parsed.is_ok() ? parsed.unwrap()
                                         : rstd::str_::from_utf8(slice<u8>::from_raw_parts(
                                                                     remaining.as_raw_ptr(), valid))
                                               .unwrap();
            for (auto cp : prefix.chars())
                append_code_point(units, cp.to_primitive());
            offset += valid;
            if (parsed.is_ok())
                break;
            units.push(u16(0xfffd));
            auto length = parsed.unwrap_err().error_len();
            if (length.is_none())
                break;
            offset += usize(length->to_primitive());
        }
        return from_units(rstd::move(units));
    }

    inline auto units() const -> slice<u16> {
        if (!units_)
            return {};
        return units_->is_Short() ? units_->as_Short().units.view()
                                  : units_->as_Buffer().units.as_slice();
    }
    auto storage_identity() const -> const void * { return units_.get(); }

    auto length() const -> usize { return units().len(); }
    auto empty() const -> bool { return length() == usize(); }
    auto at(usize index) const -> u16 { return units()[index]; }

    auto substring(usize start, usize end) const -> JsString {
        auto input = units();
        rstd_assert(start <= end && end <= input.len());
        if (start == end)
            return {};
        if (start == usize() && end == input.len())
            return *this;
        if (end - start == usize(1))
            return from_code_unit(input[start]);
        return from_slice(input.subslice(start, end - start));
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
        auto mapped = liunicode::convert_case(points.as_slice(), lower ? liunicode::Case::Lower
                                                                       : liunicode::Case::Upper)
                          .unwrap();
        Vec<u16> output;
        output.reserve(length());
        for (auto cp : mapped)
            append_code_point(output, cp);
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
        auto prefix = units();
        auto suffix = other.units();
        if (prefix.is_empty())
            return other;
        if (suffix.is_empty())
            return *this;
        return concat_units(prefix, suffix);
    }

    [[gnu::always_inline]] void append(const JsString &other) {
        append_slice(other, other.units());
    }
    [[gnu::always_inline]] void append_substring(const JsString &other, usize start, usize end) {
        const auto input = other.units();
        rstd_assert(start <= end && end <= input.len());
        append_slice(other, input.subslice(start, end - start));
    }

  private:
    void append_slice(const JsString &other, slice<u16> suffix) {
        if (suffix.is_empty())
            return;
        auto *storage = units_.get();
        if (!storage) {
            *this = suffix.len() == other.length() ? other : from_slice(suffix);
        } else if (this == &other || !units_.is_unique()) {
            *this = concat_units(units(), suffix);
        } else if (storage->is_Short()) {
            auto &prefix = storage->as_Short().units;
            if (suffix.len() <= usize(ShortUnits::capacity - prefix.length))
                prefix.extend_from_slice(suffix);
            else
                *storage = Storage::Buffer(join_buffer(prefix.view(), suffix));
        } else {
            storage->as_Buffer().units.extend_from_slice(suffix);
        }
    }

  public:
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
        if (a.units_.get() == b.units_.get())
            return true;
        auto left = a.units();
        auto right = b.units();
        if (left.len() != right.len())
            return false;
        for (rstd::size_t i = 0; i < left.len().to_primitive(); ++i)
            if (left.as_raw_ptr()[i] != right.as_raw_ptr()[i])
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
