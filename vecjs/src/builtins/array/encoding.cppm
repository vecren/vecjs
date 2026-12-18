module;
#include <rstd/macro.hpp>
export module vecjs:builtins.array.encoding;
import :builtins.common;
import :core.array.encoding;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::uint8_encoding {
using binary_encoding::LastChunk;
using binary_encoding::Options;
inline constexpr auto type = binary_numeric::ElementType::Uint8;

template <class Context>
auto read_options(Context &context, Value source, bool encode, Options &options, Span span)
    -> Result<Completion, Diagnostic> {
    if (source.is_Undefined())
        return normal(Value{});
    if (!source.is_Object())
        return Ok(context.type_error("expected base64 options object"_str));
    auto retained = context.heap().root(source).unwrap();
    auto alphabet = rstd_try(context.get(source, text("alphabet"_str), span));
    if (alphabet.abrupt())
        return Ok(rstd::move(alphabet));
    if (!alphabet.value()->is_Undefined()) {
        if (!alphabet.value()->is_String())
            return Ok(context.type_error("expected base64 alphabet string"_str));
        const auto &name = alphabet.value()->as_String().value;
        options.url = name == text("base64url"_str);
        if (!options.url && name != text("base64"_str))
            return Ok(context.type_error("invalid base64 alphabet"_str));
    }
    auto other = rstd_try(
        context.get(source, text(encode ? "omitPadding"_str : "lastChunkHandling"_str), span));
    if (other.abrupt())
        return Ok(rstd::move(other));
    if (encode)
        options.omit_padding = other.value()->to_boolean();
    else if (!other.value()->is_Undefined()) {
        if (!other.value()->is_String())
            return Ok(context.type_error("expected lastChunkHandling string"_str));
        const auto &mode = other.value()->as_String().value;
        if (mode == text("strict"_str))
            options.last = LastChunk::Strict;
        else if (mode == text("stop-before-partial"_str))
            options.last = LastChunk::Stop;
        else if (mode != text("loose"_str))
            return Ok(context.type_error("invalid lastChunkHandling"_str));
    }
    return normal(Value{});
}

template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    bool create = function == NativeFunction::Uint8ArrayFromBase64 ||
                  function == NativeFunction::Uint8ArrayFromHex;
    bool encode = function == NativeFunction::Uint8ArrayToBase64 ||
                  function == NativeFunction::Uint8ArrayToHex;
    bool hex = function == NativeFunction::Uint8ArrayFromHex ||
               function == NativeFunction::Uint8ArraySetFromHex ||
               function == NativeFunction::Uint8ArrayToHex;
    auto retained = heap.root(receiver).unwrap();
    Option<TypedArrayBounds> view;
    if (!create) {
        if (!receiver.is_Object())
            return Ok(context.type_error("expected Uint8Array"_str));
        view = heap.typed_array_bounds(receiver.as_Object().id).unwrap();
        if (!view || view->type != type || (!encode && heap.is_immutable(view->buffer)))
            return Ok(context.type_error("incompatible Uint8Array"_str));
    }
    auto source = argument(args, 0);
    if (!encode && !source.is_String())
        return Ok(context.type_error("expected encoded string"_str));
    Options options;
    if (!hex) {
        auto read =
            rstd_try(read_options(context, argument(args, encode ? 0 : 1), encode, options, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (view)
            view = heap.typed_array_bounds(receiver.as_Object().id).unwrap();
    }
    if (view && view->out_of_bounds)
        return Ok(context.type_error("Uint8Array is out of bounds"_str));
    if (encode) {
        auto read = [&](usize index) {
            return heap.read_array_buffer(view->buffer, view->byte_offset + index)
                .unwrap()
                .unwrap()
                .to_primitive();
        };
        return normal(Value::String(binary_encoding::encode(view->length, hex, options, read)));
    }
    auto input = source.as_String().value.units();
    Vec<u8> bytes;
    auto write = [&](usize index, u8 byte) {
        if (create)
            bytes.push(rstd::move(byte));
        else
            (void)heap.write_array_buffer(view->buffer, view->byte_offset + index, byte).unwrap();
    };
    auto limit = view ? view->length : input.len();
    auto result = hex ? binary_encoding::from_hex(input, limit, write)
                      : binary_encoding::from_base64(input, limit, options, write);
    if (result.invalid)
        return Ok(
            context.syntax_error(hex ? "invalid hex string"_str : "invalid base64 string"_str));
    auto intrinsics = context.intrinsics();
    if (create) {
        auto buffer = heap.make_array_buffer(ArrayBufferData(rstd::move(bytes)),
                                             Some(intrinsics.array_buffer_prototype))
                          .unwrap();
        auto prototype = intrinsics.typed_array_prototypes[static_cast<unsigned>(type)];
        auto array = heap.make_typed_array(buffer.value().as_Object().id, type, usize(),
                                           Some(result.written), Some(prototype))
                         .unwrap();
        return normal(array.value());
    }
    auto object = heap.make_object(Some(intrinsics.object_prototype)).unwrap();
    auto id = object.value().as_Object().id;
    data(heap, id, "read"_str, Value::Number(double(result.read.to_primitive())), true);
    data(heap, id, "written"_str, Value::Number(double(result.written.to_primitive())), true);
    return normal(object.value());
}

template <class Context>
void initialize(Context &context, ObjectId constructor, ObjectId prototype) {
    method(context, constructor, NativeFunction::Uint8ArrayFromBase64, "fromBase64"_str, 1);
    method(context, constructor, NativeFunction::Uint8ArrayFromHex, "fromHex"_str, 1);
    method(context, prototype, NativeFunction::Uint8ArraySetFromBase64, "setFromBase64"_str, 1);
    method(context, prototype, NativeFunction::Uint8ArraySetFromHex, "setFromHex"_str, 1);
    method(context, prototype, NativeFunction::Uint8ArrayToBase64, "toBase64"_str, 0);
    method(context, prototype, NativeFunction::Uint8ArrayToHex, "toHex"_str, 0);
}
} // namespace vecjs::builtins::uint8_encoding
