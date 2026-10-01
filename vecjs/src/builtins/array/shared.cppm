module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.shared;
import :builtins.common;
import :builtins.array.buffer;
import :core.array.core;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::shared_array_buffer {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::SharedArrayBuffer &&
           function <= NativeFunction::SharedArrayBufferSlice;
}

template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    if (function == NativeFunction::SharedArrayBufferSpeciesGet)
        return normal(receiver);
    if (function == NativeFunction::SharedArrayBuffer) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("SharedArrayBuffer requires new"_str));
        auto target = heap.root(new_target).unwrap();
        auto length = rstd_try(coercion::to_index(context, argument(args, 0), span));
        if (length.abrupt())
            return Ok(rstd::move(length));
        auto requested = usize(length.value()->as_Number().value);
        auto max = rstd_try(array_buffer::maximum_option(context, argument(args, 1), span));
        if (max.abrupt())
            return Ok(rstd::move(max));
        Option<usize> maximum;
        if (!max.value()->is_Undefined()) {
            maximum = Some(usize(max.value()->as_Number().value));
            if (requested > *maximum)
                return Ok(context.range_error("SharedArrayBuffer length exceeds maximum"_str));
        }
        auto parent = rstd_try(prototype_from_constructor(
            context, target.value(), PrototypeIntrinsic::SharedArrayBuffer, span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        if (requested > array_buffer::allocation_limit ||
            (maximum.is_some() && *maximum > array_buffer::allocation_limit))
            return Ok(context.range_error("SharedArrayBuffer allocation limit exceeded"_str));
        auto object = heap.make_shared_array_buffer(requested, maximum,
                                                    Some(ObjectId(parent.value()->as_Object().id)))
                          .unwrap();
        return normal(object.value());
    }
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible SharedArrayBuffer receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    auto id = receiver.as_Object().id;
    auto snapshot = heap.shared_array_buffer_snapshot(id).unwrap();
    if (snapshot.is_none())
        return Ok(context.type_error("incompatible SharedArrayBuffer receiver"_str));
    switch (function) {
    case NativeFunction::SharedArrayBufferByteLengthGet:
        return normal(Value::Number(double(snapshot->byte_length.to_primitive())));
    case NativeFunction::SharedArrayBufferMaxByteLengthGet:
        return normal(Value::Number(double(snapshot->max_byte_length.to_primitive())));
    case NativeFunction::SharedArrayBufferGrowableGet:
        return normal(Value::Boolean(snapshot->growable));
    case NativeFunction::SharedArrayBufferGrow: {
        if (!snapshot->growable)
            return Ok(context.type_error("SharedArrayBuffer is not growable"_str));
        auto length = rstd_try(coercion::to_index(context, argument(args, 0), span));
        if (length.abrupt())
            return Ok(rstd::move(length));
        if (!heap.grow_shared_array_buffer(id, usize(length.value()->as_Number().value)).unwrap())
            return Ok(context.range_error("SharedArrayBuffer growth out of range"_str));
        return normal(Value{});
    }
    case NativeFunction::SharedArrayBufferSlice: {
        auto original_length = double(snapshot->byte_length.to_primitive());
        auto start = rstd_try(coercion::to_integer(context, argument(args, 0), span));
        if (start.abrupt())
            return Ok(rstd::move(start));
        auto first = array_operations::boundary(start.value()->as_Number().value, original_length);
        auto last = original_length;
        if (!argument(args, 1).is_Undefined()) {
            auto end = rstd_try(coercion::to_integer(context, argument(args, 1), span));
            if (end.abrupt())
                return Ok(rstd::move(end));
            last = array_operations::boundary(end.value()->as_Number().value, original_length);
        }
        auto count = last > first ? usize(last - first) : usize();
        auto constructor = rstd_try(
            species_constructor(context, retained.value(),
                                Value::Object(intrinsics.shared_array_buffer_constructor), span));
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
            return Ok(
                context.type_error("SharedArrayBuffer species returned an invalid value"_str));
        auto result = heap.root(*made.value()).unwrap();
        auto target_id = result.value().as_Object().id;
        auto target = heap.shared_array_buffer_snapshot(target_id).unwrap();
        if (target.is_none() || heap.same_buffer_data(id, target_id).unwrap() ||
            target->byte_length < count)
            return Ok(
                context.type_error("SharedArrayBuffer species returned an invalid buffer"_str));
        (void)heap.copy_array_buffer(id, target_id, usize(first), usize(), count).unwrap();
        return normal(result.value());
    }
    default:
        rstd::panic("invalid SharedArrayBuffer method");
    }
}

template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto constructor = intrinsics.shared_array_buffer_constructor;
    auto prototype = intrinsics.shared_array_buffer_prototype;
    (void)heap
        .define_data_property(
            constructor, {text("prototype"_str), Value::Object(prototype), false, false, false})
        .unwrap();
    data(heap, prototype, "constructor"_str, Value::Object(constructor));
    data(heap, global, "SharedArrayBuffer"_str, Value::Object(constructor));
    method(context, prototype, NativeFunction::SharedArrayBufferGrow, "grow"_str, 1);
    method(context, prototype, NativeFunction::SharedArrayBufferSlice, "slice"_str, 2);
    auto accessor = [&](ObjectId owner, PropertyKey key, NativeFunction function, ref<str> name) {
        auto getter = context.make_function(function, name, 0);
        (void)heap
            .define_accessor_property(owner,
                                      {rstd::move(key), getter.value(), Value{}, false, true})
            .unwrap();
    };
    accessor(constructor, context.symbols().well_known(WellKnownSymbol::Species),
             NativeFunction::SharedArrayBufferSpeciesGet, "get [Symbol.species]"_str);
    accessor(prototype, text("byteLength"_str), NativeFunction::SharedArrayBufferByteLengthGet,
             "get byteLength"_str);
    accessor(prototype, text("maxByteLength"_str),
             NativeFunction::SharedArrayBufferMaxByteLengthGet, "get maxByteLength"_str);
    accessor(prototype, text("growable"_str), NativeFunction::SharedArrayBufferGrowableGet,
             "get growable"_str);
    (void)heap
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("SharedArrayBuffer"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::shared_array_buffer
