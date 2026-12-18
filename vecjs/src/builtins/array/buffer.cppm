module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.buffer;
import :builtins.common;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::array_buffer {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArrayBuffer &&
           function <= NativeFunction::ArrayBufferTransferToFixedLength;
}
inline constexpr usize allocation_limit = usize(256 * 1024 * 1024);

template <class Context>
auto index(Context &context, Value value, Span span) -> Result<Completion, Diagnostic> {
    return coercion::to_index(context, value, span);
}
template <class Context>
auto maximum_option(Context &context, Value options, Span span) -> Result<Completion, Diagnostic> {
    if (!options.is_Object())
        return normal(Value{});
    auto retained = context.heap().root(options).unwrap();
    auto value = rstd_try(context.get(retained.value(), text("maxByteLength"_str), span));
    if (value.abrupt() || value.value()->is_Undefined())
        return Ok(rstd::move(value));
    return index(context, *value.value(), span);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    if (function == NativeFunction::ArrayBufferSpeciesGet)
        return normal(receiver);
    if (function == NativeFunction::ArrayBufferIsView)
        return normal(
            Value::Boolean(context.heap().is_array_buffer_view(argument(args, 0)).unwrap()));
    if (function == NativeFunction::ArrayBuffer) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("ArrayBuffer requires new"_str));
        auto target = heap.root(new_target).unwrap();
        auto length = rstd_try(index(context, argument(args, 0), span));
        if (length.abrupt())
            return Ok(rstd::move(length));
        auto requested = usize(length.value()->as_Number().value);
        Option<usize> maximum;
        auto max = rstd_try(maximum_option(context, argument(args, 1), span));
        if (max.abrupt())
            return Ok(rstd::move(max));
        if (!max.value()->is_Undefined()) {
            maximum = Some(usize(max.value()->as_Number().value));
            if (requested > *maximum)
                return Ok(context.range_error("ArrayBuffer length exceeds maximum"_str));
        }
        auto parent = rstd_try(prototype_from_constructor(context, target.value(),
                                                          PrototypeIntrinsic::ArrayBuffer, span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        if (requested > allocation_limit)
            return Ok(context.range_error("ArrayBuffer allocation limit exceeded"_str));
        if (maximum.is_some() && *maximum > allocation_limit)
            return Ok(context.range_error("ArrayBuffer allocation limit exceeded"_str));
        auto object = heap.make_array_buffer(requested, maximum,
                                             Some(ObjectId(parent.value()->as_Object().id)))
                          .unwrap();
        return normal(object.value());
    }
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible ArrayBuffer receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    auto id = receiver.as_Object().id;
    auto snapshot = heap.array_buffer_snapshot(id).unwrap();
    if (snapshot.is_none())
        return Ok(context.type_error("incompatible ArrayBuffer receiver"_str));
    switch (function) {
    case NativeFunction::ArrayBufferImmutableGet:
        return normal(Value::Boolean(heap.is_immutable(id)));
    case NativeFunction::ArrayBufferByteLengthGet:
        return normal(Value::Number(double(snapshot->byte_length.to_primitive())));
    case NativeFunction::ArrayBufferDetachedGet:
        return normal(Value::Boolean(snapshot->detached));
    case NativeFunction::ArrayBufferMaxByteLengthGet:
        return normal(Value::Number(double(snapshot->max_byte_length.to_primitive())));
    case NativeFunction::ArrayBufferResizableGet:
        return normal(Value::Boolean(snapshot->resizable));
    case NativeFunction::ArrayBufferResize: {
        if (!snapshot->resizable)
            return Ok(context.type_error("ArrayBuffer is not resizable"_str));
        auto length = rstd_try(index(context, argument(args, 0), span));
        if (length.abrupt())
            return Ok(rstd::move(length));
        auto requested = usize(length.value()->as_Number().value);
        snapshot = heap.array_buffer_snapshot(id).unwrap();
        if (snapshot->detached)
            return Ok(context.type_error("ArrayBuffer is detached"_str));
        if (requested > snapshot->max_byte_length)
            return Ok(context.range_error("ArrayBuffer length exceeds maximum"_str));
        if (requested > allocation_limit)
            return Ok(context.range_error("ArrayBuffer allocation limit exceeded"_str));
        (void)heap.resize_array_buffer(id, requested).unwrap();
        return normal(Value{});
    }
    case NativeFunction::ArrayBufferTransferToImmutable:
    case NativeFunction::ArrayBufferTransfer:
    case NativeFunction::ArrayBufferTransferToFixedLength: {
        auto requested = snapshot->byte_length;
        if (!argument(args, 0).is_Undefined()) {
            auto length = rstd_try(index(context, argument(args, 0), span));
            if (length.abrupt())
                return Ok(rstd::move(length));
            requested = usize(length.value()->as_Number().value);
        }
        snapshot = heap.array_buffer_snapshot(id).unwrap();
        if (snapshot->detached)
            return Ok(context.type_error("ArrayBuffer is detached"_str));
        Option<usize> maximum;
        if (heap.is_immutable(id))
            return Ok(context.type_error("immutable ArrayBuffer"_str));
        if (function == NativeFunction::ArrayBufferTransfer && snapshot->resizable) {
            maximum = Some(snapshot->max_byte_length);
            if (requested > *maximum)
                return Ok(context.range_error("ArrayBuffer length exceeds maximum"_str));
        }
        if (requested > allocation_limit)
            return Ok(context.range_error("ArrayBuffer allocation limit exceeded"_str));
        auto output =
            heap.make_array_buffer(requested, maximum, Some(intrinsics.array_buffer_prototype))
                .unwrap();
        auto count = requested < snapshot->byte_length ? requested : snapshot->byte_length;
        (void)heap.copy_array_buffer(id, output.value().as_Object().id, usize(), usize(), count)
            .unwrap();
        if (function == NativeFunction::ArrayBufferTransferToImmutable)
            (void)heap.make_immutable(output.value().as_Object().id).unwrap();
        (void)heap.detach_array_buffer(id).unwrap();
        return normal(output.value());
    }
    case NativeFunction::ArrayBufferSliceToImmutable:
    case NativeFunction::ArrayBufferSlice: {
        if (snapshot->detached)
            return Ok(context.type_error("ArrayBuffer is detached"_str));
        auto original_length = double(snapshot->byte_length.to_primitive());
        auto first_value = rstd_try(coercion::to_integer(context, argument(args, 0), span));
        if (first_value.abrupt())
            return Ok(rstd::move(first_value));
        auto relative = first_value.value()->as_Number().value;
        auto first =
            usize(relative < 0 ? (relative + original_length < 0 ? 0 : relative + original_length)
                               : (relative > original_length ? original_length : relative));
        auto end = argument(args, 1);
        double last = original_length;
        if (!end.is_Undefined()) {
            auto converted = rstd_try(coercion::to_integer(context, end, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            auto position = converted.value()->as_Number().value;
            last = position < 0 ? (position + original_length < 0 ? 0 : position + original_length)
                                : (position > original_length ? original_length : position);
        }
        auto count = last > double(first.to_primitive())
                         ? usize(last - double(first.to_primitive()))
                         : usize();
        if (function == NativeFunction::ArrayBufferSliceToImmutable) {
            snapshot = heap.array_buffer_snapshot(id).unwrap();
            if (snapshot->detached)
                return Ok(context.type_error("ArrayBuffer is detached"_str));
            if (snapshot->byte_length < usize(last))
                return Ok(context.range_error("ArrayBuffer shrank during slice"_str));
            auto result =
                heap.make_array_buffer(count, None(), Some(intrinsics.array_buffer_prototype))
                    .unwrap();
            auto target = result.value().as_Object().id;
            if (count > usize())
                (void)heap.copy_array_buffer(id, target, first, usize(), count).unwrap();
            (void)heap.make_immutable(target).unwrap();
            return normal(result.value());
        }
        auto constructor = rstd_try(species_constructor(
            context, retained.value(), Value::Object(intrinsics.array_buffer_constructor), span));
        if (constructor.abrupt())
            return Ok(rstd::move(constructor));
        auto constructor_root = heap.root(*constructor.value()).unwrap();
        Vec<Value> values;
        values.push(Value::Number(double(count.to_primitive())));
        auto made = rstd_try(context.construct(constructor_root.value(), values.as_slice(),
                                               constructor_root.value(), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        if (!made.value()->is_Object())
            return Ok(context.type_error("ArrayBuffer species returned an invalid value"_str));
        auto result = heap.root(*made.value()).unwrap();
        auto target = heap.array_buffer_snapshot(result.value().as_Object().id).unwrap();
        if (target.is_none() || target->detached ||
            heap.is_immutable(result.value().as_Object().id) ||
            same_value(result.value(), retained.value()) || target->byte_length < count)
            return Ok(context.type_error("ArrayBuffer species returned an invalid buffer"_str));
        snapshot = heap.array_buffer_snapshot(id).unwrap();
        if (snapshot->detached)
            return Ok(context.type_error("ArrayBuffer is detached"_str));
        if (first < snapshot->byte_length) {
            auto available = snapshot->byte_length - first;
            auto copied = count < available ? count : available;
            (void)heap.copy_array_buffer(id, result.value().as_Object().id, first, usize(), copied)
                .unwrap();
        }
        return normal(result.value());
    }
    default:
        rstd::panic("invalid ArrayBuffer method");
    }
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto constructor = intrinsics.array_buffer_constructor;
    auto prototype = intrinsics.array_buffer_prototype;
    (void)heap
        .define_data_property(
            constructor, {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    data(heap, prototype, "constructor"_str, Value::Object(constructor));
    data(heap, global, "ArrayBuffer"_str, Value::Object(constructor));
    method(context, constructor, NativeFunction::ArrayBufferIsView, "isView"_str, 1);
    method(context, prototype, NativeFunction::ArrayBufferSliceToImmutable, "sliceToImmutable"_str,
           2);
    method(context, prototype, NativeFunction::ArrayBufferTransferToImmutable,
           "transferToImmutable"_str, 0);
    method(context, prototype, NativeFunction::ArrayBufferResize, "resize"_str, 1);
    method(context, prototype, NativeFunction::ArrayBufferSlice, "slice"_str, 2);
    method(context, prototype, NativeFunction::ArrayBufferTransfer, "transfer"_str, 0);
    method(context, prototype, NativeFunction::ArrayBufferTransferToFixedLength,
           "transferToFixedLength"_str, 0);
    auto accessor = [&](ObjectId owner, PropertyKey key, NativeFunction function, ref<str> name) {
        auto getter = context.make_function(function, name, 0);
        (void)heap
            .define_accessor_property(owner,
                                      {rstd::move(key), getter.value(), Value{}, false, true})
            .unwrap();
    };
    accessor(constructor, context.symbols().well_known(WellKnownSymbol::Species),
             NativeFunction::ArrayBufferSpeciesGet, "get [Symbol.species]"_str);
    accessor(prototype, text("byteLength"_str), NativeFunction::ArrayBufferByteLengthGet,
             "get byteLength"_str);
    accessor(prototype, text("immutable"_str), NativeFunction::ArrayBufferImmutableGet,
             "get immutable"_str);
    accessor(prototype, text("detached"_str), NativeFunction::ArrayBufferDetachedGet,
             "get detached"_str);
    accessor(prototype, text("maxByteLength"_str), NativeFunction::ArrayBufferMaxByteLengthGet,
             "get maxByteLength"_str);
    accessor(prototype, text("resizable"_str), NativeFunction::ArrayBufferResizableGet,
             "get resizable"_str);
    (void)heap
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("ArrayBuffer"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::array_buffer
