export module vecjs:core.array.encoding;
import :core.value.string;
import rstd;
using namespace rstd::prelude;

export namespace vecjs::binary_encoding {
enum class LastChunk { Loose, Strict, Stop };
struct Options {
    bool url{};
    bool omit_padding{};
    LastChunk last{};
};

struct Progress {
    usize read{};
    usize written{};
    bool invalid{};
};

template <class Write> auto from_hex(slice<u16> input, usize limit, Write write) -> Progress {
    if (input.len().to_primitive() % 2)
        return {{}, {}, true};
    Progress result;
    while (result.read < input.len() && result.written < limit) {
        auto first = input[result.read].to_primitive();
        auto second = input[result.read + usize(1)].to_primitive();
        if ((first | second) >= 128)
            return {result.read, result.written, true};
        auto hi = rstd::ascii::digit_value(u8(first), u8(16));
        auto lo = rstd::ascii::digit_value(u8(second), u8(16));
        if (!hi || !lo)
            return {result.read, result.written, true};
        write(result.written, u8((hi->to_primitive() << 4) | lo->to_primitive()));
        ++result.written;
        result.read += usize(2);
    }
    return result;
}

inline auto base64_digit(unsigned c, bool url) -> unsigned {
    if (c >= 'A' && c <= 'Z')
        return c - 'A';
    if (c >= 'a' && c <= 'z')
        return c - 'a' + 26;
    if (c >= '0' && c <= '9')
        return c - '0' + 52;
    if (c == (url ? '-' : '+'))
        return 62;
    if (c == (url ? '_' : '/'))
        return 63;
    return 64;
}

inline auto whitespace(unsigned c) -> bool {
    return c == ' ' || c == '\t' || c == '\r' || c == '\n' || c == '\f';
}

template <class Write>
auto from_base64(slice<u16> input, usize limit, Options options, Write write) -> Progress {
    Progress result;
    auto invalid = [&] { return Progress{result.read, result.written, true}; };
    usize pos{};
    auto skip = [&] {
        while (pos < input.len() && whitespace(input[pos].to_primitive()))
            ++pos;
    };
    while (result.written < limit) {
        unsigned chunk = 0;
        unsigned digits = 0;
        while (digits < 4) {
            skip();
            if (pos == input.len()) {
                if (digits == 0)
                    return {pos, result.written};
                if (options.last == LastChunk::Stop)
                    return result;
                if (options.last == LastChunk::Strict || digits == 1)
                    return invalid();
                break;
            }
            auto c = input[pos].to_primitive();
            ++pos;
            if (c == '=') {
                if (digits < 2)
                    return invalid();
                skip();
                if (digits == 2) {
                    if (pos == input.len() && options.last == LastChunk::Stop)
                        return result;
                    if (pos == input.len() || input[pos] != u16('='))
                        return invalid();
                    ++pos;
                    skip();
                }
                if (pos != input.len())
                    return invalid();
                if (options.last == LastChunk::Strict && (chunk & (digits == 2 ? 15 : 3)))
                    return invalid();
                break;
            }
            if (digits >= 2 && limit - result.written == usize(digits - 1))
                return result;
            auto digit = base64_digit(c, options.url);
            if (digit == 64)
                return invalid();
            chunk = (chunk << 6) | digit;
            ++digits;
        }
        // Commit only after validating the entire chunk, including final padding.
        chunk <<= (4 - digits) * 6;
        for (unsigned i = 0; i < digits - 1; ++i) {
            write(result.written, u8((chunk >> (16 - 8 * i)) & 255));
            ++result.written;
        }
        result.read = pos;
    }
    return result;
}

template <class Read> auto encode(usize length, bool hex, Options options, Read read) -> JsString {
    Vec<u16> output;
    if (hex) {
        constexpr char digits[] = "0123456789abcdef";
        output.reserve(length * usize(2));
        for (usize i{}; i < length; ++i) {
            auto byte = read(i);
            output.push(u16(digits[byte >> 4]));
            output.push(u16(digits[byte & 15]));
        }
    } else {
        auto alphabet = options.url
                            ? "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_"
                            : "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        output.reserve((length + usize(2)) / usize(3) * usize(4));
        for (usize i{}; i < length;) {
            unsigned chunk = 0;
            unsigned count = 0;
            while (count < 3 && i < length) {
                chunk |= unsigned(read(i)) << (16 - 8 * count);
                ++i;
                ++count;
            }
            for (unsigned j = 0; j <= count; ++j)
                output.push(u16(alphabet[(chunk >> (18 - j * 6)) & 63]));
            if (!options.omit_padding)
                while (count++ < 3)
                    output.push(u16('='));
        }
    }
    return JsString::from_units(rstd::move(output));
}
} // namespace vecjs::binary_encoding
