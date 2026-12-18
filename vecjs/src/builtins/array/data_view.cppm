module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.data_view;
import :builtins.common;
import :core.array.numeric;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::data_view {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::DataView && function <= NativeFunction::DataViewSetBigUint64;
}
struct MethodSpec {
    binary_numeric::ElementType type;
    bool write;
};
inline auto method_spec(NativeFunction function) -> MethodSpec {
    using Type = binary_numeric::ElementType;
    switch (function) {
    case NativeFunction::DataViewGetInt8:
        return {Type::Int8, false};
    case NativeFunction::DataViewGetUint8:
        return {Type::Uint8, false};
    case NativeFunction::DataViewGetInt16:
        return {Type::Int16, false};
    case NativeFunction::DataViewGetUint16:
        return {Type::Uint16, false};
    case NativeFunction::DataViewGetInt32:
        return {Type::Int32, false};
    case NativeFunction::DataViewGetUint32:
        return {Type::Uint32, false};
    case NativeFunction::DataViewGetFloat16:
        return {Type::Float16, false};
    case NativeFunction::DataViewGetFloat32:
        return {Type::Float32, false};
    case NativeFunction::DataViewGetFloat64:
        return {Type::Float64, false};
    case NativeFunction::DataViewGetBigInt64:
        return {Type::BigInt64, false};
    case NativeFunction::DataViewGetBigUint64:
        return {Type::BigUint64, false};
    case NativeFunction::DataViewSetInt8:
        return {Type::Int8, true};
    case NativeFunction::DataViewSetUint8:
        return {Type::Uint8, true};
    case NativeFunction::DataViewSetInt16:
        return {Type::Int16, true};
    case NativeFunction::DataViewSetUint16:
        return {Type::Uint16, true};
    case NativeFunction::DataViewSetInt32:
        return {Type::Int32, true};
    case NativeFunction::DataViewSetUint32:
        return {Type::Uint32, true};
    case NativeFunction::DataViewSetFloat16:
        return {Type::Float16, true};
    case NativeFunction::DataViewSetFloat32:
        return {Type::Float32, true};
    case NativeFunction::DataViewSetFloat64:
        return {Type::Float64, true};
    case NativeFunction::DataViewSetBigInt64:
        return {Type::BigInt64, true};
    case NativeFunction::DataViewSetBigUint64:
        return {Type::BigUint64, true};
    default:
        rstd::panic("invalid DataView method");
    }
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (function == NativeFunction::DataView) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("DataView requires new"_str));
        auto buffer = argument(args, 0);
        if (!buffer.is_Object())
            return Ok(context.type_error("DataView requires an ArrayBuffer"_str));
        auto source = heap.buffer_snapshot(buffer.as_Object().id).unwrap();
        if (source.is_none())
            return Ok(context.type_error("DataView requires an ArrayBuffer"_str));
        auto source_root = heap.root(buffer).unwrap();
        auto target_root = heap.root(new_target).unwrap();
        auto converted = rstd_try(coercion::to_index(context, argument(args, 1), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto offset = usize(converted.value()->as_Number().value);
        source = heap.buffer_snapshot(buffer.as_Object().id).unwrap();
        if (source->detached)
            return Ok(context.type_error("ArrayBuffer is detached"_str));
        if (offset > source->byte_length)
            return Ok(context.range_error("DataView offset out of range"_str));
        auto buffer_byte_length = source->byte_length;
        Option<usize> length;
        if (argument(args, 2).is_Undefined()) {
            if (!source->variable_length)
                length = Some(buffer_byte_length - offset);
        } else {
            auto converted_length = rstd_try(coercion::to_index(context, argument(args, 2), span));
            if (converted_length.abrupt())
                return Ok(rstd::move(converted_length));
            length = Some(usize(converted_length.value()->as_Number().value));
            if (*length > buffer_byte_length - offset)
                return Ok(context.range_error("DataView length out of range"_str));
        }
        auto parent = rstd_try(prototype_from_constructor(context, target_root.value(),
                                                          PrototypeIntrinsic::DataView, span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        source = heap.buffer_snapshot(buffer.as_Object().id).unwrap();
        if (source->detached)
            return Ok(context.type_error("ArrayBuffer is detached"_str));
        if (offset > source->byte_length ||
            (length.is_some() && *length > source->byte_length - offset))
            return Ok(context.range_error("DataView length out of range"_str));
        auto view = heap.make_data_view(buffer.as_Object().id, offset, length,
                                        Some(ObjectId(parent.value()->as_Object().id)))
                        .unwrap();
        return normal(view.value());
    }
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible DataView receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    auto view = heap.data_view_snapshot(receiver.as_Object().id).unwrap();
    if (view.is_none())
        return Ok(context.type_error("incompatible DataView receiver"_str));
    if (function == NativeFunction::DataViewBufferGet)
        return normal(Value::Object(view->buffer));
    if (function == NativeFunction::DataViewByteLengthGet ||
        function == NativeFunction::DataViewByteOffsetGet) {
        auto current = heap.data_view_bounds(receiver.as_Object().id).unwrap().unwrap();
        if (current.out_of_bounds)
            return normal(Value::Number(0));
        auto value = function == NativeFunction::DataViewByteLengthGet ? current.byte_length
                                                                       : current.byte_offset;
        return normal(Value::Number(double(value.to_primitive())));
    }
    auto spec = method_spec(function);
    if (spec.write && heap.is_immutable(view->buffer))
        return Ok(context.type_error("immutable DataView buffer"_str));
    auto position = rstd_try(coercion::to_index(context, argument(args, 0), span));
    if (position.abrupt())
        return Ok(rstd::move(position));
    auto index = usize(position.value()->as_Number().value);
    Value numeric;
    if (spec.write) {
        auto converted = binary_numeric::bigint(spec.type)
                             ? rstd_try(coercion::to_bigint(context, argument(args, 1), span))
                             : rstd_try(coercion::to_number(context, argument(args, 1), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        numeric = *converted.value();
    }
    auto little = argument(args, spec.write ? 2 : 1).to_boolean();
    auto current = heap.data_view_bounds(receiver.as_Object().id).unwrap().unwrap();
    if (current.out_of_bounds)
        return Ok(context.type_error("DataView is out of bounds"_str));
    auto width = binary_numeric::size(spec.type);
    if (index > current.byte_length || usize(width) > current.byte_length - index)
        return Ok(context.range_error("DataView index out of range"_str));
    auto absolute = current.byte_offset + index;
    if (spec.write) {
        auto bits = binary_numeric::encode(spec.type, numeric);
        (void)heap.write_array_buffer_bits(current.buffer, absolute, width, little, bits).unwrap();
        return normal(Value{});
    }
    auto bits = heap.read_array_buffer_bits(current.buffer, absolute, width, little).unwrap();
    return normal(binary_numeric::decode(spec.type, bits.unwrap()));
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto prototype = context.intrinsics().data_view_prototype;
    auto constructor = context.make_function(NativeFunction::DataView, "DataView"_str, 1);
    auto id = constructor.value().as_Object().id;
    (void)heap
        .define_data_property(
            id, {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    data(heap, prototype, "constructor"_str, constructor.value());
    data(heap, global, "DataView"_str, constructor.value());
    auto accessor = [&](ref<str> key, NativeFunction function, ref<str> name) {
        auto getter = context.make_function(function, name, 0);
        (void)heap
            .define_accessor_property(prototype, {text(key), getter.value(), Value{}, false, true})
            .unwrap();
    };
    accessor("buffer"_str, NativeFunction::DataViewBufferGet, "get buffer"_str);
    accessor("byteLength"_str, NativeFunction::DataViewByteLengthGet, "get byteLength"_str);
    accessor("byteOffset"_str, NativeFunction::DataViewByteOffsetGet, "get byteOffset"_str);
    struct Entry {
        ref<str> name;
        NativeFunction function;
        unsigned length;
    };
    const Entry methods[] = {
        {"getInt8"_str, NativeFunction::DataViewGetInt8, 1},
        {"getUint8"_str, NativeFunction::DataViewGetUint8, 1},
        {"getInt16"_str, NativeFunction::DataViewGetInt16, 1},
        {"getUint16"_str, NativeFunction::DataViewGetUint16, 1},
        {"getInt32"_str, NativeFunction::DataViewGetInt32, 1},
        {"getUint32"_str, NativeFunction::DataViewGetUint32, 1},
        {"getFloat16"_str, NativeFunction::DataViewGetFloat16, 1},
        {"getFloat32"_str, NativeFunction::DataViewGetFloat32, 1},
        {"getFloat64"_str, NativeFunction::DataViewGetFloat64, 1},
        {"getBigInt64"_str, NativeFunction::DataViewGetBigInt64, 1},
        {"getBigUint64"_str, NativeFunction::DataViewGetBigUint64, 1},
        {"setInt8"_str, NativeFunction::DataViewSetInt8, 2},
        {"setUint8"_str, NativeFunction::DataViewSetUint8, 2},
        {"setInt16"_str, NativeFunction::DataViewSetInt16, 2},
        {"setUint16"_str, NativeFunction::DataViewSetUint16, 2},
        {"setInt32"_str, NativeFunction::DataViewSetInt32, 2},
        {"setUint32"_str, NativeFunction::DataViewSetUint32, 2},
        {"setFloat16"_str, NativeFunction::DataViewSetFloat16, 2},
        {"setFloat32"_str, NativeFunction::DataViewSetFloat32, 2},
        {"setFloat64"_str, NativeFunction::DataViewSetFloat64, 2},
        {"setBigInt64"_str, NativeFunction::DataViewSetBigInt64, 2},
        {"setBigUint64"_str, NativeFunction::DataViewSetBigUint64, 2},
    };
    for (const auto &entry : methods)
        method(context, prototype, entry.function, entry.name, entry.length);
    (void)heap
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("DataView"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::data_view
