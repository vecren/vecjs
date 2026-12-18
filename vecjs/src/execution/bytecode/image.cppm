module;
#include <rstd/macro.hpp>

export module vecjs:execution.bytecode.image;
import :execution.bytecode.compiler;
import :core.object;
import :parse.image_io;
import rstd;

using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::bytecode {

namespace image {

constexpr unsigned magic = 0x43424a56; // VJBC
constexpr unsigned format = 1;
constexpr unsigned indexed_format = 2;
// Bump when opcode semantics, AST numbering or compiler layout rules change.
constexpr unsigned compiler_abi = 2;

auto modes(const Script &script, bool optimize) -> unsigned {
    return unsigned(optimize) | (unsigned(script.is_module()) << 1) |
           (unsigned(script.strict()) << 2) | (unsigned(script.has_top_level_await()) << 3);
}

using image_io::fingerprint;

auto function_at(usize index) -> Option<FunctionId> {
    if (index == usize())
        return None();
    return Some(FunctionId{index - usize(1)});
}

class Writer : public image_io::Writer {
  public:
    void header(const Script &script, bool optimize, unsigned version = format) {
        fixed(magic, 4);
        integer(version);
        integer(compiler_abi);
        byte(modes(script, optimize));
        index(script.source().text().length());
        fixed(fingerprint(script.source().text().units()), 8);
        index(script.function_count());
    }
    void length(usize size) { index(size); }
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

class Reader : public image_io::Reader {
  public:
    using image_io::Reader::Reader;
    using image_io::Reader::remaining;
    bool indexed{};
    auto header(const Script &script, bool optimize) -> bool {
        if (fixed(4) != magic)
            return false;
        auto version = integer();
        indexed = version == indexed_format;
        if ((!indexed && version != format) || integer() != compiler_abi ||
            byte() != modes(script, optimize) || index() != script.source().text().length() ||
            fixed(8) != fingerprint(script.source().text().units()) ||
            index() != script.function_count() || !valid_)
            return false;
        return remaining() > script.function_count();
    }
    auto directory(const Script &script, usize size) -> Result<Vec<usize>, Diagnostic> {
        auto fail = [&] { return invalid(script.source(), {}, "invalid bytecode index"_str); };
        auto offsets = Vec<usize>::with_capacity(script.function_count() + usize(2));
        usize total{};
        for (usize i{}; i <= script.function_count(); ++i) {
            auto length = index();
            if (!valid_ || length == usize() || length > size - total)
                return Err(fail());
            offsets.push(usize(total));
            total += length;
        }
        if (total != remaining())
            return Err(fail());
        offsets.push(usize(total));
        for (usize i{}; i < offsets.len(); ++i)
            offsets[i] += size - total;
        return Ok(rstd::move(offsets));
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

struct Indexed {
    Rc<Vec<u8>> bytes;
    Vec<usize> offsets;

    static auto open(const Script &script, Rc<Vec<u8>> bytes) -> Result<Indexed, Diagnostic> {
        auto payload = image_io::checked_payload(bytes->as_slice());
        if (!payload)
            return Err(invalid(script.source(), {}, "bytecode checksum mismatch"_str));
        Reader reader(*payload);
        if (!reader.header(script, true) || !reader.indexed)
            return Err(invalid(script.source(), {}, "incompatible bytecode image"_str));
        auto offsets = rstd_try(reader.directory(script, payload->len()));
        return Ok(Indexed{rstd::move(bytes), rstd::move(offsets)});
    }
    auto restore(const Script &script, Option<FunctionId> function) const
        -> Result<Option<Rc<Code>>, Diagnostic> {
        auto i = function.is_some() ? function->index + usize(1) : usize();
        auto start = offsets[i];
        Reader reader(bytes->as_slice().subslice(start, offsets[i + usize(1)] - start));
        auto body = reader.body();
        if (!reader.done())
            return Err(invalid(script.source(), {}, "invalid bytecode body"_str));
        return BodyCompiler::assemble(script, function, true, rstd::move(body));
    }
};

auto load(const Script &script, slice<u8> bytes, bool optimize, bool trusted)
    -> Result<Bodies, Diagnostic> {
    if (bytes.len() < usize(8))
        return Err(invalid(script.source(), {}, "truncated bytecode image"_str));
    auto payload = image_io::checked_payload(bytes);
    if (!payload)
        return Err(invalid(script.source(), {}, "bytecode checksum mismatch"_str));
    Reader reader(*payload);
    if (!reader.header(script, optimize))
        return Err(invalid(script.source(), {}, "incompatible bytecode image"_str));
    Vec<usize> offsets;
    if (reader.indexed)
        offsets = rstd_try(reader.directory(script, payload->len()));
    Bodies bodies;
    for (usize i{}; i <= script.function_count(); ++i) {
        const auto function = function_at(i);
        auto body = trusted ? reader.body() : BodyCompiler::lower(script, function, optimize);
        if (!reader.valid() || (!trusted && !reader.matches(body)) ||
            (reader.indexed && payload->len() - reader.remaining() != offsets[i + usize(1)]))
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

auto serialize_indexed(const Script &script) -> Result<Vec<u8>, Diagnostic> {
    image::Writer output;
    output.header(script, true, image::indexed_format);
    image::Writer bodies;
    for (usize i{}; i <= script.function_count(); ++i) {
        auto start = bodies.bytes.len();
        bodies.body(BodyCompiler::lower(script, image::function_at(i), true));
        output.length(bodies.bytes.len() - start);
        if (!output.valid || !bodies.valid)
            return Err(invalid(script.source(), {}, "bytecode body cannot be serialized"_str));
    }
    output.bytes.extend_from_slice(bodies.bytes.as_slice());
    output.fixed(image::fingerprint(output.bytes.as_slice()), 8);
    return Ok(rstd::move(output.bytes));
}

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
