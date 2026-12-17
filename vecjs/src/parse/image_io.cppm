module vecjs:parse.image_io;

import :parse.ast;
import rstd;

using namespace rstd::prelude;

namespace vecjs::image_io {
template <class Unit> auto fingerprint(slice<Unit> input) -> rstd::uint64_t {
    rstd::uint64_t hash = 0xcbf29ce484222325ull;
    for (auto unit : input) {
        hash ^= unit.to_primitive();
        hash *= 0x100000001b3ull;
    }
    return hash;
}

auto checked_payload(slice<u8> bytes) -> Option<slice<u8>> {
    if (bytes.len() < usize(8))
        return None<slice<u8>>();
    auto size = bytes.len() - usize(8);
    auto payload = bytes.subslice(usize(), size);
    auto checksum = fingerprint(payload);
    for (unsigned i = 0; i < 8; ++i, checksum >>= 8)
        if (bytes[size + usize(i)].to_primitive() != (checksum & 255))
            return None<slice<u8>>();
    return Some(payload);
}

class Writer {
  protected:
    void byte(unsigned value) { bytes.push(u8(static_cast<rstd::uint8_t>(value))); }
    void integer(unsigned value) {
        while (value >= 128) {
            byte((value & 127) | 128);
            value >>= 7;
        }
        byte(value);
    }
    void index(usize value) {
        if (value > usize(u32::MAX.to_primitive()))
            valid = false;
        integer(static_cast<unsigned>(value.to_primitive()));
    }
    void span(Span value) {
        index(value.begin);
        index(value.end);
    }
    void string(const JsString &value) {
        index(value.length());
        for (auto unit : value.units())
            fixed(unit.to_primitive(), 2);
    }
    void constant(const Value &value) {
        constant(value, [this](const JsString &text) { string(text); });
    }
    void constant(const Value &value, auto emit_string) {
        byte(static_cast<unsigned>(value.tag()));
        switch (value.tag()) {
        case Value::Tag::Undefined:
        case Value::Tag::Null:
            break;
        case Value::Tag::Boolean:
            byte(value.as_Boolean().value);
            break;
        case Value::Tag::Number:
            fixed(f64(value.as_Number().value).to_bits().to_primitive(), 8);
            break;
        case Value::Tag::BigInt: {
            auto data = value.as_BigInt().value.transfer();
            byte(data.negative);
            index(data.magnitude.len());
            for (auto limb : data.magnitude.as_slice())
                fixed(limb, 4);
            break;
        }
        case Value::Tag::String:
            emit_string(value.as_String().value);
            break;
        default:
            valid = false;
        }
    }

  public:
    Vec<u8> bytes;
    bool valid{true};

    void fixed(rstd::uint64_t value, unsigned width) {
        for (unsigned i = 0; i < width; ++i, value >>= 8)
            byte(static_cast<unsigned>(value & 255));
    }
};

class Reader {
    slice<u8> bytes_;
    usize offset_{};

  protected:
    bool valid_{true};

    auto remaining() const -> usize { return bytes_.len() - offset_; }
    auto byte() -> unsigned {
        if (offset_ == bytes_.len()) {
            valid_ = false;
            return 0;
        }
        return bytes_[offset_++].to_primitive();
    }
    auto fixed(unsigned width) -> rstd::uint64_t {
        rstd::uint64_t result{};
        for (unsigned i = 0; i < width; ++i)
            result |= rstd::uint64_t(byte()) << (i * 8);
        return result;
    }
    auto boolean() -> bool {
        const auto value = byte();
        if (value > 1)
            valid_ = false;
        return value == 1;
    }
    auto integer() -> unsigned {
        unsigned value{};
        for (unsigned shift = 0; shift <= 28; shift += 7) {
            const auto next = byte();
            if ((shift == 28 && next > 15) || (shift && next == 0)) {
                valid_ = false;
                return 0;
            }
            value |= (next & 127) << shift;
            if (next < 128)
                break;
        }
        return value;
    }
    auto index() -> usize { return usize(integer()); }
    auto count(unsigned minimum_width) -> usize {
        const auto size = index();
        if (!valid_ || size > remaining() / usize(minimum_width)) {
            valid_ = false;
            return {};
        }
        return size;
    }
    auto span() -> Span { return {index(), index()}; }
    auto string() -> JsString {
        auto size = count(2);
        Vec<u16> units;
        units.reserve(size);
        for (usize i{}; i < size; ++i)
            units.push(u16(static_cast<rstd::uint16_t>(fixed(2))));
        return JsString::from_units(rstd::move(units));
    }
    auto constant() -> Value {
        return constant([this] { return string(); });
    }
    auto constant(auto read_string) -> Value {
        switch (static_cast<Value::Tag>(byte())) {
        case Value::Tag::Undefined:
            return {};
        case Value::Tag::Null:
            return Value::Null();
        case Value::Tag::Boolean:
            return Value::Boolean(boolean());
        case Value::Tag::Number:
            return Value::Number(f64::from_bits(u64(fixed(8))).to_primitive());
        case Value::Tag::BigInt: {
            JsBigInt::Transfer data;
            data.negative = boolean();
            const auto size = count(4);
            for (usize i{}; i < size; ++i)
                data.magnitude.push(static_cast<rstd::uint32_t>(fixed(4)));
            if (size == usize() ? data.negative : data.magnitude[size - usize(1)] == 0) {
                valid_ = false;
                return {};
            }
            return Value::BigInt(JsBigInt::from_transfer(rstd::move(data)));
        }
        case Value::Tag::String:
            return Value::String(read_string());
        default:
            valid_ = false;
            return {};
        }
    }

  public:
    explicit Reader(slice<u8> bytes) : bytes_(bytes) {}
    auto valid() const -> bool { return valid_; }
    auto done() const -> bool { return valid_ && remaining() == usize(); }
};

} // namespace vecjs::image_io
