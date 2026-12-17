module;
#include <rstd/macro.hpp>

export module vecjs:execution.bytecode.image;
import :execution.bytecode.compiler;
import :core.object;
import rstd;

using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::bytecode {

namespace image {

constexpr unsigned magic = 0x43424a56; // VJBC
constexpr unsigned format = 1;
// Bump when opcode semantics, AST numbering or compiler layout rules change.
constexpr unsigned compiler_abi = 1;

auto modes(const Script &script, bool optimize) -> unsigned {
    return unsigned(optimize) | (unsigned(script.is_module()) << 1) |
           (unsigned(script.strict()) << 2) | (unsigned(script.has_top_level_await()) << 3);
}

template <class Unit> auto fingerprint(slice<Unit> input) -> rstd::uint64_t {
    rstd::uint64_t hash = 0xcbf29ce484222325ull;
    for (auto unit : input) {
        hash ^= unit.to_primitive();
        hash *= 0x100000001b3ull;
    }
    return hash;
}

auto function_at(usize index) -> Option<FunctionId> {
    if (index == usize())
        return None();
    return Some(FunctionId{index - usize(1)});
}

class Writer {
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
            string(value.as_String().value);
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
    void header(const Script &script, bool optimize) {
        fixed(magic, 4);
        integer(format);
        integer(compiler_abi);
        byte(modes(script, optimize));
        index(script.source().text().length());
        fixed(fingerprint(script.source().text().units()), 8);
        index(script.function_count());
    }
    void body(const Option<Assembly> &body) {
        if (body.is_none()) {
            byte(0);
            return;
        }
        byte(1 | (unsigned(body->managed_scopes) << 1) | (unsigned(body->retains_script) << 2) |
             (unsigned(body->generator_parameters) << 3));
        index(body->iterator_slots);
        index(body->instructions.len());
        for (const auto &instruction : body->instructions) {
            byte(static_cast<unsigned>(instruction.op));
            index(instruction.operand);
            span(instruction.span);
            integer(instruction.flags);
            integer(instruction.scope_depth);
        }
        index(body->constants.len());
        for (const auto &item : body->constants)
            constant(item);
        index(body->slots.len());
        for (const auto &slot : body->slots) {
            string(slot.name);
            byte(static_cast<unsigned>(slot.kind));
            byte(slot.completion);
        }
        index(body->handlers.len());
        for (const auto &handler : body->handlers) {
            index(handler.begin);
            index(handler.end);
            index(handler.target);
            index(handler.finally_end);
        }
        index(body->named_properties.len());
        for (const auto &property : body->named_properties) {
            if (!property.key.is_string()) {
                valid = false;
                return;
            }
            string(property.key.string());
            span(property.access_span);
        }
        index(body->binding_names.len());
        for (const auto &name : body->binding_names)
            string(name);
    }
};

class Reader {
    slice<u8> bytes_;
    usize offset_{};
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
            return Value::String(string());
        default:
            valid_ = false;
            return {};
        }
    }

  public:
    explicit Reader(slice<u8> bytes) : bytes_(bytes) {}
    auto header(const Script &script, bool optimize) -> bool {
        if (fixed(4) != magic || integer() != format || integer() != compiler_abi ||
            byte() != modes(script, optimize) || index() != script.source().text().length() ||
            fixed(8) != fingerprint(script.source().text().units()) ||
            index() != script.function_count() || !valid_)
            return false;
        return remaining() > script.function_count();
    }
    auto matches(const Option<Assembly> &body) -> bool {
        Writer candidate;
        candidate.body(body);
        if (!candidate.valid || candidate.bytes.len() > remaining())
            return false;
        for (const auto expected : candidate.bytes.as_slice())
            if (byte() != expected.to_primitive())
                return false;
        return true;
    }
    auto valid() const -> bool { return valid_; }
    auto done() const -> bool { return valid_ && remaining() == usize(); }
    auto body() -> Option<Assembly> {
        const auto flags = byte();
        if (flags == 0)
            return None();
        if (!(flags & 1) || flags > 15) {
            valid_ = false;
            return None();
        }
        Assembly out;
        out.managed_scopes = flags & 2;
        out.retains_script = flags & 4;
        out.generator_parameters = flags & 8;
        out.iterator_slots = index();
        for (auto n = count(6); valid_ && n != usize(); --n) {
            const auto op = byte();
            if (op > static_cast<unsigned>(Op::LoadOuterBindingForCall)) {
                valid_ = false;
                return None();
            }
            out.instructions.push(
                Instruction{static_cast<Op>(op), index(), span(), integer(), integer()});
        }
        for (auto n = count(1); valid_ && n != usize(); --n)
            out.constants.push(constant());
        for (auto n = count(3); valid_ && n != usize(); --n) {
            auto name = string();
            const auto kind = byte();
            if (kind > static_cast<unsigned>(SlotKind::Const)) {
                valid_ = false;
                return None();
            }
            out.slots.push(Slot{rstd::move(name), static_cast<SlotKind>(kind), boolean()});
        }
        for (auto n = count(4); valid_ && n != usize(); --n)
            out.handlers.push(ExceptionHandler{index(), index(), index(), index()});
        for (auto n = count(3); valid_ && n != usize(); --n)
            out.named_properties.push(NamedProperty{string(), span()});
        for (auto n = count(1); valid_ && n != usize(); --n)
            out.binding_names.push(string());
        return Some(rstd::move(out));
    }
};

using Bodies = Vec<Option<Rc<Code>>>;

auto load(const Script &script, slice<u8> bytes, bool optimize, bool trusted)
    -> Result<Bodies, Diagnostic> {
    if (bytes.len() < usize(8))
        return Err(invalid(script.source(), {}, "truncated bytecode image"_str));
    const auto size = bytes.len() - usize(8);
    auto payload = slice<u8>::from_raw_parts(bytes.as_raw_ptr(), size);
    auto checksum = fingerprint(payload);
    for (unsigned i = 0; i < 8; ++i, checksum >>= 8)
        if (bytes[size + usize(i)].to_primitive() != (checksum & 255))
            return Err(invalid(script.source(), {}, "bytecode checksum mismatch"_str));
    Reader reader(payload);
    if (!reader.header(script, optimize))
        return Err(invalid(script.source(), {}, "incompatible bytecode image"_str));
    Bodies bodies;
    for (usize i{}; i <= script.function_count(); ++i) {
        const auto function = function_at(i);
        auto body = trusted ? reader.body() : BodyCompiler::lower(script, function, optimize);
        if (!reader.valid() || (!trusted && !reader.matches(body)))
            return Err(invalid(script.source(), {}, "invalid bytecode body"_str));
        auto compiled =
            rstd_try(BodyCompiler::assemble(script, function, optimize, rstd::move(body)));
        bodies.push(rstd::move(compiled));
    }
    if (!reader.done())
        return Err(invalid(script.source(), {}, "trailing bytecode data"_str));
    return Ok(rstd::move(bodies));
}

} // namespace image
} // namespace vecjs::bytecode

export namespace vecjs::bytecode {

auto serialize(const Script &script, bool optimize = true) -> Result<Vec<u8>, Diagnostic> {
    image::Writer output;
    output.header(script, optimize);
    for (usize i{}; i <= script.function_count(); ++i) {
        output.body(BodyCompiler::lower(script, image::function_at(i), optimize));
        if (!output.valid)
            return Err(invalid(script.source(), {}, "bytecode body cannot be serialized"_str));
    }
    output.fixed(image::fingerprint(output.bytes.as_slice()), 8);
    return Ok(rstd::move(output.bytes));
}

} // namespace vecjs::bytecode
