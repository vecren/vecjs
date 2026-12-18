module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.typed;
import :builtins.common;
import :builtins.array.buffer;
import :builtins.array.core;
import :builtins.array.encoding;
import :core.array.core;
import :core.array.iterator.core;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::typed_array {
using Type = binary_numeric::ElementType;
inline constexpr Type types[] = {Type::Int8,    Type::Uint8,   Type::Uint8Clamped, Type::Int16,
                                 Type::Uint16,  Type::Int32,   Type::Uint32,       Type::Float16,
                                 Type::Float32, Type::Float64, Type::BigInt64,     Type::BigUint64};
inline constexpr NativeFunction constructors[] = {
    NativeFunction::Int8Array,    NativeFunction::Uint8Array,    NativeFunction::Uint8ClampedArray,
    NativeFunction::Int16Array,   NativeFunction::Uint16Array,   NativeFunction::Int32Array,
    NativeFunction::Uint32Array,  NativeFunction::Float16Array,  NativeFunction::Float32Array,
    NativeFunction::Float64Array, NativeFunction::BigInt64Array, NativeFunction::BigUint64Array};

inline auto prototype_intrinsic(Type type) -> PrototypeIntrinsic {
    constexpr PrototypeIntrinsic prototypes[] = {
        PrototypeIntrinsic::Int8Array,         PrototypeIntrinsic::Uint8Array,
        PrototypeIntrinsic::Uint8ClampedArray, PrototypeIntrinsic::Int16Array,
        PrototypeIntrinsic::Uint16Array,       PrototypeIntrinsic::Int32Array,
        PrototypeIntrinsic::Uint32Array,       PrototypeIntrinsic::Float16Array,
        PrototypeIntrinsic::Float32Array,      PrototypeIntrinsic::Float64Array,
        PrototypeIntrinsic::BigInt64Array,     PrototypeIntrinsic::BigUint64Array};
    return prototypes[static_cast<unsigned>(type)];
}
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::TypedArray && function <= NativeFunction::BigUint64Array;
}
inline auto type_of(NativeFunction function) -> Option<Type> {
    for (unsigned i = 0; i < 12; ++i)
        if (constructors[i] == function)
            return Some(Type(types[i]));
    return None<Type>();
}
template <class Context>
auto make(Context &context, Type type, usize length, ObjectId prototype)
    -> Result<Completion, Diagnostic> {
    auto width = binary_numeric::size(type);
    if (length > array_buffer::allocation_limit / usize(width))
        return Ok(context.range_error("TypedArray allocation limit exceeded"_str));
    auto buffer = context.heap()
                      .make_array_buffer(length * usize(width), None<usize>(),
                                         Some(context.intrinsics().array_buffer_prototype))
                      .unwrap();
    auto view = context.heap()
                    .make_typed_array(buffer.value().as_Object().id, type, usize(), Some(length),
                                      Some(prototype))
                    .unwrap();
    return normal(view.value());
}
template <class Context>
auto from_buffer(Context &context, Type type, ObjectId buffer, Value offset_value,
                 Value length_value, ObjectId prototype, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto width = binary_numeric::size(type);
    auto source = heap.buffer_snapshot(buffer).unwrap().unwrap();
    bool fixed = !source.variable_length;
    auto offset_result = rstd_try(coercion::to_index(context, offset_value, span));
    if (offset_result.abrupt())
        return Ok(rstd::move(offset_result));
    auto offset = usize(offset_result.value()->as_Number().value);
    if (offset.to_primitive() % width)
        return Ok(context.range_error("TypedArray offset is misaligned"_str));
    Option<usize> length;
    if (!length_value.is_Undefined()) {
        auto result = rstd_try(coercion::to_index(context, length_value, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        length = Some(usize(result.value()->as_Number().value));
    }
    source = heap.buffer_snapshot(buffer).unwrap().unwrap();
    if (source.detached)
        return Ok(context.type_error("ArrayBuffer is detached"_str));
    if (offset > source.byte_length)
        return Ok(context.range_error("TypedArray offset out of range"_str));
    if (length.is_none() && fixed) {
        if (source.byte_length.to_primitive() % width)
            return Ok(context.range_error("ArrayBuffer length is misaligned"_str));
        length = Some((source.byte_length - offset) / usize(width));
    }
    if (length.is_some() && *length > (source.byte_length - offset) / usize(width))
        return Ok(context.range_error("TypedArray length out of range"_str));
    auto view = heap.make_typed_array(buffer, type, offset, length, Some(prototype)).unwrap();
    return normal(view.value());
}
template <class Context>
auto from_typed_array(Context &context, Type type, ObjectId source, ObjectId prototype, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto original = heap.typed_array_snapshot(source).unwrap().unwrap();
    auto bounds = heap.typed_array_bounds(source).unwrap().unwrap();
    if (bounds.out_of_bounds)
        return Ok(context.type_error("source TypedArray is out of bounds"_str));
    auto made = rstd_try(make(context, type, bounds.length, prototype));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = heap.root(*made.value()).unwrap();
    auto target_view = heap.typed_array_snapshot(target.value().as_Object().id).unwrap().unwrap();
    if (original.type == type) {
        auto bytes = bounds.length * usize(binary_numeric::size(type));
        (void)heap
            .copy_array_buffer(original.buffer, target_view.buffer, original.byte_offset, usize(),
                               bytes)
            .unwrap();
    } else {
        if (binary_numeric::bigint(original.type) != binary_numeric::bigint(type))
            return Ok(context.type_error("TypedArray content types differ"_str));
        for (usize i{}; i < bounds.length; ++i) {
            rstd_try(context.tick(span));
            auto value = heap.read_typed_array_element(source, i).unwrap().unwrap();
            (void)heap.write_typed_array_element(target.value().as_Object().id, i, value).unwrap();
        }
    }
    return normal(target.value());
}
template <class Context>
auto fill(Context &context, Value view, slice<Root> values, Span span)
    -> Result<Completion, Diagnostic> {
    for (usize i{}; i < values.len(); ++i) {
        rstd_try(context.tick(span));
        auto written = rstd_try(context.set_typed_array_element(view, i, values[i].value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    return normal(view);
}
template <class Context>
auto from_object(Context &context, Type type, Value source, ObjectId prototype, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto retained = heap.root(source).unwrap();
    auto method = rstd_try(
        iteration::method(context, source, JsSymbol::well_known(WellKnownSymbol::Iterator), span));
    if (method.abrupt())
        return Ok(rstd::move(method));
    if (!method.value()->is_Undefined()) {
        auto callable = heap.root(*method.value()).unwrap();
        auto acquired = rstd_try(iteration::from_method(context, source, callable.value(), span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto record = rstd::move(acquired.as_Iterator().record);
        Vec<Root> values;
        auto maximum = array_buffer::allocation_limit / usize(binary_numeric::size(type));
        for (;;) {
            rstd_try(context.tick(span));
            auto next = rstd_try(iteration::step_value(context, record, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                break;
            if (values.len() >= maximum)
                return iteration::close(
                    context, record,
                    context.range_error("TypedArray allocation limit exceeded"_str), span);
            values.push(heap.root(*next.value()).unwrap());
        }
        auto made = rstd_try(make(context, type, values.len(), prototype));
        if (made.abrupt())
            return Ok(rstd::move(made));
        auto view = heap.root(*made.value()).unwrap();
        return fill(context, view.value(), values.as_slice(), span);
    }
    auto count_result = rstd_try(coercion::length_of_array_like(context, source, span));
    if (count_result.abrupt())
        return Ok(rstd::move(count_result));
    auto count = count_result.value()->as_Number().value;
    auto maximum = array_buffer::allocation_limit / usize(binary_numeric::size(type));
    if (count > double(maximum.to_primitive()))
        return Ok(context.range_error("TypedArray allocation limit exceeded"_str));
    auto made = rstd_try(make(context, type, usize(count), prototype));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto view = heap.root(*made.value()).unwrap();
    for (usize i{}; i < usize(count); ++i) {
        rstd_try(context.tick(span));
        auto value =
            rstd_try(context.get(source, number::to_string(double(i.to_primitive())), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto item = heap.root(*value.value()).unwrap();
        auto written =
            rstd_try(context.set_typed_array_element(view.value(), i, item.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    return normal(view.value());
}
template <class Context>
auto create_from_constructor(Context &context, Value constructor, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic>;
template <class Context>
auto create_from_constructor(Context &context, Value constructor, usize length, Span span)
    -> Result<Completion, Diagnostic>;
template <class Context>
auto static_map(Context &context, Value mapper, Value this_arg, Value value, usize index, Span span)
    -> Result<Completion, Diagnostic> {
    if (mapper.is_Undefined())
        return normal(value);
    auto retained = context.heap().root(value).unwrap();
    Vec<Value> parameters;
    parameters.push(retained.value());
    parameters.push(Value::Number(double(index.to_primitive())));
    return context.call(mapper, this_arg, parameters.as_slice(), span);
}
template <class Context>
auto static_create(Context &context, NativeFunction function, Value receiver, slice<Value> args,
                   Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto constructor = heap.root(receiver).unwrap();
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(heap.root(value).unwrap());
    if (!context.is_constructor(constructor.value()))
        return Ok(context.type_error("TypedArray receiver is not a constructor"_str));
    if (function == NativeFunction::TypedArrayOf) {
        auto made =
            rstd_try(create_from_constructor(context, constructor.value(), args.len(), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        auto target = heap.root(*made.value()).unwrap();
        for (usize index{}; index < args.len(); ++index) {
            rstd_try(context.tick(span));
            auto written = rstd_try(context.set(target.value(),
                                                number::to_string(double(index.to_primitive())),
                                                arguments[index].value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
        return normal(target.value());
    }
    auto source = heap.root(argument(args, 0)).unwrap();
    auto mapper = heap.root(argument(args, 1)).unwrap();
    auto this_arg = heap.root(argument(args, 2)).unwrap();
    if (!mapper.value().is_Undefined() && !context.is_callable(mapper.value()))
        return Ok(context.type_error("TypedArray.from mapper is not callable"_str));
    auto method = rstd_try(iteration::method(
        context, source.value(), JsSymbol::well_known(WellKnownSymbol::Iterator), span));
    if (method.abrupt())
        return Ok(rstd::move(method));
    if (!method.value()->is_Undefined()) {
        auto callable = heap.root(*method.value()).unwrap();
        auto acquired =
            rstd_try(iteration::from_method(context, source.value(), callable.value(), span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto record = rstd::move(acquired.as_Iterator().record);
        Vec<Root> values;
        for (;;) {
            rstd_try(context.tick(span));
            auto next = rstd_try(iteration::step_value(context, record, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                break;
            values.push(heap.root(*next.value()).unwrap());
        }
        auto made =
            rstd_try(create_from_constructor(context, constructor.value(), values.len(), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        auto target = heap.root(*made.value()).unwrap();
        for (usize index{}; index < values.len(); ++index) {
            rstd_try(context.tick(span));
            auto mapped = rstd_try(static_map(context, mapper.value(), this_arg.value(),
                                              values[index].value(), index, span));
            if (mapped.abrupt())
                return Ok(rstd::move(mapped));
            auto retained = heap.root(*mapped.value()).unwrap();
            auto written = rstd_try(context.set(target.value(),
                                                number::to_string(double(index.to_primitive())),
                                                retained.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
        return normal(target.value());
    }
    auto boxed = rstd_try(context.to_object(source.value(), span));
    if (boxed.abrupt())
        return Ok(rstd::move(boxed));
    auto array_like = heap.root(*boxed.value()).unwrap();
    auto count_result = rstd_try(coercion::length_of_array_like(context, array_like.value(), span));
    if (count_result.abrupt())
        return Ok(rstd::move(count_result));
    auto count = count_result.value()->as_Number().value;
    Vec<Value> parameters;
    parameters.push(Value::Number(count));
    auto made = rstd_try(
        create_from_constructor(context, constructor.value(), parameters.as_slice(), span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = heap.root(*made.value()).unwrap();
    for (double index = 0; index < count; ++index) {
        rstd_try(context.tick(span));
        auto value = rstd_try(context.get(array_like.value(), number::to_string(index), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto mapped = rstd_try(static_map(context, mapper.value(), this_arg.value(), *value.value(),
                                          usize(index), span));
        if (mapped.abrupt())
            return Ok(rstd::move(mapped));
        auto retained = heap.root(*mapped.value()).unwrap();
        auto written =
            rstd_try(context.set(target.value(), number::to_string(index), retained.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    return normal(target.value());
}
template <class Context>
auto fill_elements(Context &context, Value receiver, TypedArrayBounds bounds, slice<Value> args,
                   Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto value = heap.root(argument(args, 0)).unwrap();
    auto start = heap.root(argument(args, 1)).unwrap();
    auto end = heap.root(argument(args, 2)).unwrap();
    auto converted = binary_numeric::bigint(bounds.type)
                         ? rstd_try(coercion::to_bigint(context, value.value(), span))
                         : rstd_try(coercion::to_number(context, value.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto numeric = heap.root(*converted.value()).unwrap();
    auto first = rstd_try(coercion::to_integer(context, start.value(), span));
    if (first.abrupt())
        return Ok(rstd::move(first));
    auto old_length = double(bounds.length.to_primitive());
    auto start_index = array_operations::boundary(first.value()->as_Number().value, old_length);
    double end_index = old_length;
    if (!end.value().is_Undefined()) {
        auto last = rstd_try(coercion::to_integer(context, end.value(), span));
        if (last.abrupt())
            return Ok(rstd::move(last));
        end_index = array_operations::boundary(last.value()->as_Number().value, old_length);
    }
    auto current = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
    if (current.out_of_bounds)
        return Ok(context.type_error("TypedArray is out of bounds"_str));
    auto available = double(current.length.to_primitive());
    if (end_index > available)
        end_index = available;
    for (double index = start_index; index < end_index; ++index) {
        rstd_try(context.tick(span));
        auto written = rstd_try(
            context.set_typed_array_element(receiver, usize(index), numeric.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    return normal(receiver);
}
template <class Context>
auto reverse_elements(Context &context, Value receiver, usize length, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    for (usize lower{}; lower < length / usize(2); ++lower) {
        rstd_try(context.tick(span));
        auto upper = length - lower - usize(1);
        auto lower_key = number::to_string(double(lower.to_primitive()));
        auto upper_key = number::to_string(double(upper.to_primitive()));
        auto left = rstd_try(context.get(receiver, lower_key, span));
        if (left.abrupt())
            return Ok(rstd::move(left));
        auto left_root = heap.root(*left.value()).unwrap();
        auto right = rstd_try(context.get(receiver, upper_key, span));
        if (right.abrupt())
            return Ok(rstd::move(right));
        auto right_root = heap.root(*right.value()).unwrap();
        auto written = rstd_try(context.set(receiver, lower_key, right_root.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
        written = rstd_try(context.set(receiver, upper_key, left_root.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    return normal(receiver);
}
template <class Context>
auto copy_within(Context &context, Value receiver, TypedArrayBounds bounds, slice<Value> args,
                 Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto target = heap.root(argument(args, 0)).unwrap();
    auto start = heap.root(argument(args, 1)).unwrap();
    auto end = heap.root(argument(args, 2)).unwrap();
    auto original_length = double(bounds.length.to_primitive());
    auto target_value = rstd_try(coercion::to_integer(context, target.value(), span));
    if (target_value.abrupt())
        return Ok(rstd::move(target_value));
    auto target_index =
        array_operations::boundary(target_value.value()->as_Number().value, original_length);
    auto start_value = rstd_try(coercion::to_integer(context, start.value(), span));
    if (start_value.abrupt())
        return Ok(rstd::move(start_value));
    auto start_index =
        array_operations::boundary(start_value.value()->as_Number().value, original_length);
    double end_index = original_length;
    if (!end.value().is_Undefined()) {
        auto end_value = rstd_try(coercion::to_integer(context, end.value(), span));
        if (end_value.abrupt())
            return Ok(rstd::move(end_value));
        end_index =
            array_operations::boundary(end_value.value()->as_Number().value, original_length);
    }
    auto count = end_index - start_index;
    if (count > original_length - target_index)
        count = original_length - target_index;
    if (count <= 0)
        return normal(receiver);
    auto current = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
    if (current.out_of_bounds)
        return Ok(context.type_error("TypedArray is out of bounds"_str));
    auto width = usize(binary_numeric::size(bounds.type));
    auto byte_limit = current.byte_offset + current.length * width;
    auto from = bounds.byte_offset + usize(start_index) * width;
    auto to = bounds.byte_offset + usize(target_index) * width;
    auto bytes = usize(count) * width;
    if (from >= byte_limit || to >= byte_limit)
        return normal(receiver);
    if (bytes > byte_limit - from)
        bytes = byte_limit - from;
    if (bytes > byte_limit - to)
        bytes = byte_limit - to;
    (void)heap.copy_array_buffer(current.buffer, current.buffer, from, to, bytes).unwrap();
    return normal(receiver);
}
template <class Context>
auto set_from_typed_array(Context &context, Value receiver, Value source, double offset, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto target = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
    if (target.out_of_bounds)
        return Ok(context.type_error("target TypedArray is out of bounds"_str));
    auto original = heap.typed_array_bounds(source.as_Object().id).unwrap().unwrap();
    if (original.out_of_bounds)
        return Ok(context.type_error("source TypedArray is out of bounds"_str));
    if (offset == number::infinity() || offset > double(target.length.to_primitive()) ||
        double(original.length.to_primitive()) > double(target.length.to_primitive()) - offset)
        return Ok(context.range_error("TypedArray source exceeds target"_str));
    if (binary_numeric::bigint(target.type) != binary_numeric::bigint(original.type))
        return Ok(context.type_error("TypedArray content types differ"_str));
    auto target_index = usize(offset);
    auto source_view = heap.root(source).unwrap();
    auto source_bounds = original;
    if (heap.same_buffer_data(original.buffer, target.buffer).unwrap()) {
        auto bytes = original.length * usize(binary_numeric::size(original.type));
        auto clone = heap.make_array_buffer(bytes, None<usize>(),
                                            Some(context.intrinsics().array_buffer_prototype))
                         .unwrap();
        auto clone_id = clone.value().as_Object().id;
        (void)heap
            .copy_array_buffer(original.buffer, clone_id, original.byte_offset, usize(), bytes)
            .unwrap();
        source_view =
            heap.make_typed_array(
                    clone_id, original.type, usize(), Some(original.length),
                    Some(context.intrinsics()
                             .typed_array_prototypes[static_cast<unsigned>(original.type)]))
                .unwrap();
        source_bounds =
            heap.typed_array_bounds(source_view.value().as_Object().id).unwrap().unwrap();
    }
    if (target.type == original.type) {
        auto width = usize(binary_numeric::size(target.type));
        (void)heap
            .copy_array_buffer(source_bounds.buffer, target.buffer, source_bounds.byte_offset,
                               target.byte_offset + target_index * width, original.length * width)
            .unwrap();
        return normal(Value{});
    }
    for (usize i{}; i < original.length; ++i) {
        rstd_try(context.tick(span));
        auto value = heap.read_typed_array_element(source_view.value().as_Object().id, i).unwrap();
        if (value.is_none())
            return Ok(context.type_error("source TypedArray is out of bounds"_str));
        (void)heap.write_typed_array_element(receiver.as_Object().id, target_index + i, *value)
            .unwrap();
    }
    return normal(Value{});
}
template <class Context>
auto set_from_array_like(Context &context, Value receiver, Value source, double offset, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto target = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
    if (target.out_of_bounds)
        return Ok(context.type_error("target TypedArray is out of bounds"_str));
    auto object = rstd_try(context.to_object(source, span));
    if (object.abrupt())
        return Ok(rstd::move(object));
    auto retained = heap.root(*object.value()).unwrap();
    auto length = rstd_try(coercion::length_of_array_like(context, retained.value(), span));
    if (length.abrupt())
        return Ok(rstd::move(length));
    auto count = length.value()->as_Number().value;
    if (offset == number::infinity() || offset > double(target.length.to_primitive()) ||
        count > double(target.length.to_primitive()) - offset)
        return Ok(context.range_error("TypedArray source exceeds target"_str));
    for (usize i{}; i < usize(count); ++i) {
        rstd_try(context.tick(span));
        auto item = rstd_try(
            context.get(retained.value(), number::to_string(double(i.to_primitive())), span));
        if (item.abrupt())
            return Ok(rstd::move(item));
        auto value = heap.root(*item.value()).unwrap();
        auto written = rstd_try(context.set(
            receiver, number::to_string(offset + double(i.to_primitive())), value.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    return normal(Value{});
}
template <class Context>
auto create_from_constructor(Context &context, Value constructor, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto retained = heap.root(constructor).unwrap();
    auto made = rstd_try(context.construct(retained.value(), args, retained.value(), span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto result = heap.root(*made.value()).unwrap();
    if (!result.value().is_Object() ||
        heap.typed_array_snapshot(result.value().as_Object().id).unwrap().is_none())
        return Ok(context.type_error("constructor did not create a TypedArray"_str));
    auto bounds = heap.typed_array_bounds(result.value().as_Object().id).unwrap().unwrap();
    if (args.len() == usize(1) && heap.is_immutable(bounds.buffer))
        return Ok(context.type_error("constructed TypedArray is immutable"_str));
    if (bounds.out_of_bounds ||
        (args.len() == usize(1) && args[usize()].is_Number() &&
         double(bounds.length.to_primitive()) < args[usize()].as_Number().value))
        return Ok(context.type_error("constructed TypedArray is too short"_str));
    return normal(result.value());
}
template <class Context>
auto create_from_constructor(Context &context, Value constructor, usize length, Span span)
    -> Result<Completion, Diagnostic> {
    Vec<Value> args;
    args.push(Value::Number(double(length.to_primitive())));
    return create_from_constructor(context, constructor, args.as_slice(), span);
}
template <class Context>
auto species_create(Context &context, Value exemplar, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto original = heap.root(exemplar).unwrap();
    auto view = heap.typed_array_snapshot(exemplar.as_Object().id).unwrap().unwrap();
    auto fallback = Value::Object(
        context.intrinsics().typed_array_constructors[static_cast<unsigned>(view.type)]);
    auto selected = rstd_try(species_constructor(context, original.value(), fallback, span));
    if (selected.abrupt())
        return Ok(rstd::move(selected));
    auto result = rstd_try(create_from_constructor(context, *selected.value(), args, span));
    if (result.abrupt())
        return Ok(rstd::move(result));
    auto bounds = heap.typed_array_bounds(result.value()->as_Object().id).unwrap().unwrap();
    if (binary_numeric::bigint(bounds.type) != binary_numeric::bigint(view.type))
        return Ok(context.type_error("species TypedArray content types differ"_str));
    return Ok(rstd::move(result));
}
template <class Context>
auto same_type_create(Context &context, Value exemplar, usize length, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(exemplar).unwrap();
    auto view = heap.typed_array_snapshot(exemplar.as_Object().id).unwrap().unwrap();
    auto constructor = Value::Object(
        context.intrinsics().typed_array_constructors[static_cast<unsigned>(view.type)]);
    return create_from_constructor(context, constructor, length, span);
}
template <class Context>
auto to_reversed(Context &context, Value receiver, usize length, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(receiver).unwrap();
    auto made = rstd_try(same_type_create(context, source.value(), length, span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = heap.root(*made.value()).unwrap();
    for (usize index{}; index < length; ++index) {
        rstd_try(context.tick(span));
        auto from = number::to_string(double((length - index - usize(1)).to_primitive()));
        auto value = rstd_try(context.get(source.value(), from, span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto retained = heap.root(*value.value()).unwrap();
        auto written =
            rstd_try(context.set(target.value(), number::to_string(double(index.to_primitive())),
                                 retained.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    return normal(target.value());
}
template <class Context>
auto sort_numeric(Context &context, const TypedArrayBounds &source, Value target, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    const auto output = heap.typed_array_bounds(target.as_Object().id).unwrap().unwrap();
    const auto width = binary_numeric::size(source.type);
    // Snapshot the original range before sorting, including for growable shared buffers.
    Vec<rstd::uint64_t> items;
    if (items.try_reserve_exact(source.length).is_err())
        return Ok(context.range_error("TypedArray sort allocation failed"_str));
    for (usize i{}; i < source.length; ++i) {
        rstd_try(context.tick(span));
        auto offset = source.byte_offset + i * usize(width);
        items.push(
            heap.read_array_buffer_bits(source.buffer, offset, width, true).unwrap().unwrap());
    }
    if (source.length > usize(1)) {
        Vec<rstd::uint64_t> other;
        if (other.try_reserve_exact(source.length).is_err())
            return Ok(context.range_error("TypedArray sort allocation failed"_str));
        other.resize(source.length, rstd::uint64_t(0));
        for (unsigned pass = 0; pass < width; ++pass) {
            auto digit = [&](rstd::uint64_t bits) {
                return (binary_numeric::sort_key(source.type, bits) >> (8 * pass)) & 255;
            };
            usize positions[256]{};
            for (auto bits : items) {
                rstd_try(context.tick(span));
                ++positions[digit(bits)];
            }
            usize cursor{};
            for (auto &count : positions) {
                auto next = cursor + count;
                count = cursor;
                cursor = next;
            }
            for (auto bits : items) {
                rstd_try(context.tick(span));
                other[positions[digit(bits)]++] = bits;
            }
            auto previous = rstd::move(items);
            items = rstd::move(other);
            other = rstd::move(previous);
        }
    }
    for (usize i{}; i < source.length; ++i) {
        rstd_try(context.tick(span));
        auto offset = output.byte_offset + i * usize(width);
        if (!heap.write_array_buffer_bits(output.buffer, offset, width, true, items[i]).unwrap())
            return Ok(context.type_error("TypedArray is not writable"_str));
    }
    return normal(target);
}
template <class Context>
auto sort_elements(Context &context, Value receiver, TypedArrayBounds bounds, Value comparator,
                   bool copied, Span span) -> Result<Completion, Diagnostic> {
    auto length = bounds.length;
    auto &heap = context.heap();
    auto source = heap.root(receiver).unwrap();
    auto function = heap.root(comparator).unwrap();
    auto target = heap.root(receiver).unwrap();
    if (copied) {
        auto made = rstd_try(same_type_create(context, source.value(), length, span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        target = heap.root(*made.value()).unwrap();
    }
    if (comparator.is_Undefined())
        return sort_numeric(context, bounds, target.value(), span);
    auto sorted = rstd_try(array_sort::indexed_properties(
        context, source.value(), double(length.to_primitive()), function.value(),
        array_sort::Holes::ReadThrough, array_sort::Comparison::TypedArray, span));
    if (sorted.is_Abrupt())
        return Ok(rstd::move(sorted.as_Abrupt().completion));
    usize index{};
    for (const auto &item : sorted.as_Values().items) {
        rstd_try(context.tick(span));
        auto written =
            rstd_try(context.set_typed_array_element(target.value(), index, item.value(), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
        ++index;
    }
    return normal(target.value());
}
template <class Context>
auto with_element(Context &context, Value receiver, TypedArrayBounds bounds, slice<Value> args,
                  Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(receiver).unwrap();
    auto index = heap.root(argument(args, 0)).unwrap();
    auto value = heap.root(argument(args, 1)).unwrap();
    auto converted_index = rstd_try(coercion::to_integer(context, index.value(), span));
    if (converted_index.abrupt())
        return Ok(rstd::move(converted_index));
    auto relative = converted_index.value()->as_Number().value;
    auto length = double(bounds.length.to_primitive());
    auto actual = relative >= 0 ? relative : length + relative;
    auto converted_value = binary_numeric::bigint(bounds.type)
                               ? rstd_try(coercion::to_bigint(context, value.value(), span))
                               : rstd_try(coercion::to_number(context, value.value(), span));
    if (converted_value.abrupt())
        return Ok(rstd::move(converted_value));
    auto numeric = heap.root(*converted_value.value()).unwrap();
    if (heap.typed_array_integer_index(receiver.as_Object().id, actual).unwrap().is_none())
        return Ok(context.range_error("TypedArray index out of range"_str));
    auto made = rstd_try(same_type_create(context, source.value(), bounds.length, span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = heap.root(*made.value()).unwrap();
    for (usize index{}; index < bounds.length; ++index) {
        rstd_try(context.tick(span));
        auto key = number::to_string(double(index.to_primitive()));
        if (double(index.to_primitive()) == actual) {
            auto written = rstd_try(context.set(target.value(), key, numeric.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        } else {
            auto read = rstd_try(context.get(source.value(), key, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            auto retained = heap.root(*read.value()).unwrap();
            auto written = rstd_try(context.set(target.value(), key, retained.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    }
    return normal(target.value());
}
template <class Context>
auto subarray(Context &context, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(receiver).unwrap();
    auto start = heap.root(argument(args, 0)).unwrap();
    auto end = heap.root(argument(args, 1)).unwrap();
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible TypedArray receiver"_str));
    auto view = heap.typed_array_snapshot(receiver.as_Object().id).unwrap();
    if (view.is_none())
        return Ok(context.type_error("incompatible TypedArray receiver"_str));
    auto bounds = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
    auto length = double(bounds.out_of_bounds ? 0 : bounds.length.to_primitive());
    auto converted = rstd_try(coercion::to_integer(context, start.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto first = array_operations::boundary(converted.value()->as_Number().value, length);
    auto offset = view->byte_offset + usize(first) * usize(binary_numeric::size(view->type));
    Vec<Value> arguments;
    arguments.push(Value::Object(view->buffer));
    arguments.push(Value::Number(double(offset.to_primitive())));
    if (view->length.is_some() || !end.value().is_Undefined()) {
        double last = length;
        if (!end.value().is_Undefined()) {
            auto relative = rstd_try(coercion::to_integer(context, end.value(), span));
            if (relative.abrupt())
                return Ok(rstd::move(relative));
            last = array_operations::boundary(relative.value()->as_Number().value, length);
        }
        arguments.push(Value::Number(last > first ? last - first : 0));
    }
    return species_create(context, source.value(), arguments.as_slice(), span);
}
template <class Context>
auto slice_elements(Context &context, Value receiver, TypedArrayBounds bounds, slice<Value> args,
                    Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(receiver).unwrap();
    auto start = heap.root(argument(args, 0)).unwrap();
    auto end = heap.root(argument(args, 1)).unwrap();
    auto original_length = double(bounds.length.to_primitive());
    auto converted = rstd_try(coercion::to_integer(context, start.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto first = array_operations::boundary(converted.value()->as_Number().value, original_length);
    double last = original_length;
    if (!end.value().is_Undefined()) {
        auto relative = rstd_try(coercion::to_integer(context, end.value(), span));
        if (relative.abrupt())
            return Ok(rstd::move(relative));
        last = array_operations::boundary(relative.value()->as_Number().value, original_length);
    }
    auto count = last > first ? last - first : 0;
    Vec<Value> constructor_args;
    constructor_args.push(Value::Number(count));
    auto made =
        rstd_try(species_create(context, source.value(), constructor_args.as_slice(), span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = heap.root(*made.value()).unwrap();
    if (count == 0)
        return normal(target.value());
    auto current = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
    if (current.out_of_bounds)
        return Ok(context.type_error("source TypedArray is out of bounds"_str));
    auto available = double(current.length.to_primitive());
    if (last > available)
        last = available;
    count = last > first ? last - first : 0;
    auto output = heap.typed_array_bounds(target.value().as_Object().id).unwrap().unwrap();
    if (current.type == output.type) {
        auto width = usize(binary_numeric::size(current.type));
        auto from = current.byte_offset + usize(first) * width;
        auto to = output.byte_offset;
        auto bytes = usize(count) * width;
        for (usize i{}; i < bytes; ++i) {
            rstd_try(context.tick(span));
            auto byte = heap.read_array_buffer(current.buffer, from + i).unwrap().unwrap();
            (void)heap.write_array_buffer(output.buffer, to + i, byte).unwrap();
        }
    } else {
        for (double source_index = first, target_index = 0; source_index < last;
             ++source_index, ++target_index) {
            rstd_try(context.tick(span));
            auto value =
                rstd_try(context.get(source.value(), number::to_string(source_index), span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            auto retained = heap.root(*value.value()).unwrap();
            auto written = rstd_try(context.set(target.value(), number::to_string(target_index),
                                                retained.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    }
    return normal(target.value());
}
template <class Context>
auto map_filter(Context &context, NativeFunction function, Value receiver, usize length,
                slice<Value> args, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(receiver).unwrap();
    auto callback = heap.root(argument(args, 0)).unwrap();
    auto this_arg = heap.root(argument(args, 1)).unwrap();
    if (!context.is_callable(callback.value()))
        return Ok(context.type_error("TypedArray callback is not callable"_str));
    bool filtering = function == NativeFunction::TypedArrayFilter;
    Option<Root> target;
    if (!filtering) {
        Vec<Value> constructor_args;
        constructor_args.push(Value::Number(double(length.to_primitive())));
        auto made =
            rstd_try(species_create(context, source.value(), constructor_args.as_slice(), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        target = Some(heap.root(*made.value()).unwrap());
    }
    Vec<Root> kept;
    for (usize index{}; index < length; ++index) {
        rstd_try(context.tick(span));
        auto key = number::to_string(double(index.to_primitive()));
        auto value = rstd_try(context.get(source.value(), key, span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto retained = heap.root(*value.value()).unwrap();
        Vec<Value> parameters;
        parameters.push(retained.value());
        parameters.push(Value::Number(double(index.to_primitive())));
        parameters.push(source.value());
        auto called =
            rstd_try(context.call(callback.value(), this_arg.value(), parameters.as_slice(), span));
        if (called.abrupt())
            return Ok(rstd::move(called));
        if (filtering) {
            if (called.value()->to_boolean())
                kept.push(rstd::move(retained));
        } else {
            auto mapped = heap.root(*called.value()).unwrap();
            auto written = rstd_try(context.set(target->value(), key, mapped.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    }
    if (filtering) {
        Vec<Value> constructor_args;
        constructor_args.push(Value::Number(double(kept.len().to_primitive())));
        auto made =
            rstd_try(species_create(context, source.value(), constructor_args.as_slice(), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        target = Some(heap.root(*made.value()).unwrap());
        for (usize index{}; index < kept.len(); ++index) {
            rstd_try(context.tick(span));
            auto written = rstd_try(context.set(target->value(),
                                                number::to_string(double(index.to_primitive())),
                                                kept[index].value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    }
    return normal(target->value());
}
template <class Context>
auto reduce_elements(Context &context, Value receiver, usize length, slice<Value> args,
                     bool descending, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto source = heap.root(receiver).unwrap();
    auto callback = heap.root(argument(args, 0)).unwrap();
    auto accumulator = heap.root(argument(args, 1)).unwrap();
    if (!context.is_callable(callback.value()))
        return Ok(context.type_error("TypedArray callback is not callable"_str));
    bool initialized = args.len() > usize(1);
    if (length == usize() && !initialized)
        return Ok(context.type_error("reduce requires an element or an initial value"_str));
    double count = double(length.to_primitive());
    double index = descending ? count - 1 : 0;
    double increment = descending ? -1 : 1;
    if (!initialized) {
        rstd_try(context.tick(span));
        auto value = rstd_try(context.get(source.value(), number::to_string(index), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        accumulator = heap.root(*value.value()).unwrap();
        index += increment;
    }
    for (; index >= 0 && index < count; index += increment) {
        rstd_try(context.tick(span));
        auto value = rstd_try(context.get(source.value(), number::to_string(index), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto retained = heap.root(*value.value()).unwrap();
        Vec<Value> parameters;
        parameters.push(accumulator.value());
        parameters.push(retained.value());
        parameters.push(Value::Number(index));
        parameters.push(source.value());
        auto called =
            rstd_try(context.call(callback.value(), Value{}, parameters.as_slice(), span));
        if (called.abrupt())
            return Ok(rstd::move(called));
        accumulator = heap.root(*called.value()).unwrap();
    }
    return normal(accumulator.value());
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (function >= NativeFunction::Uint8ArrayFromBase64 &&
        function <= NativeFunction::Uint8ArrayToHex)
        return uint8_encoding::invoke(context, function, receiver, args, span);
    if (function == NativeFunction::TypedArray)
        return Ok(context.type_error("TypedArray is abstract"_str));
    if (function == NativeFunction::TypedArrayFrom || function == NativeFunction::TypedArrayOf)
        return static_create(context, function, receiver, args, span);
    if (function == NativeFunction::TypedArraySpeciesGet)
        return normal(receiver);
    if (function >= NativeFunction::TypedArrayBufferGet &&
        function <= NativeFunction::TypedArrayTagGet) {
        if (!receiver.is_Object())
            return function == NativeFunction::TypedArrayTagGet
                       ? normal(Value{})
                       : Ok(context.type_error("incompatible TypedArray receiver"_str));
        auto view = heap.typed_array_snapshot(receiver.as_Object().id).unwrap();
        if (view.is_none())
            return function == NativeFunction::TypedArrayTagGet
                       ? normal(Value{})
                       : Ok(context.type_error("incompatible TypedArray receiver"_str));
        if (function == NativeFunction::TypedArrayTagGet)
            return normal(Value::String(text(binary_numeric::name(view->type))));
        if (function == NativeFunction::TypedArrayBufferGet)
            return normal(Value::Object(view->buffer));
        auto bounds = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
        if (bounds.out_of_bounds)
            return normal(Value::Number(0));
        if (function == NativeFunction::TypedArrayLengthGet)
            return normal(Value::Number(double(bounds.length.to_primitive())));
        if (function == NativeFunction::TypedArrayByteOffsetGet)
            return normal(Value::Number(double(bounds.byte_offset.to_primitive())));
        return normal(Value::Number(
            double((bounds.length * usize(binary_numeric::size(bounds.type))).to_primitive())));
    }
    if (function == NativeFunction::TypedArraySet) {
        auto target = heap.root(receiver).unwrap();
        auto source = heap.root(argument(args, 0)).unwrap();
        auto offset_value = heap.root(argument(args, 1)).unwrap();
        if (!receiver.is_Object() ||
            heap.typed_array_snapshot(receiver.as_Object().id).unwrap().is_none())
            return Ok(context.type_error("incompatible TypedArray receiver"_str));
        if (heap.is_immutable(heap.typed_array_snapshot(receiver.as_Object().id).unwrap()->buffer))
            return Ok(context.type_error("immutable TypedArray"_str));
        auto converted = rstd_try(coercion::to_integer(context, offset_value.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto offset = converted.value()->as_Number().value;
        if (offset < 0)
            return Ok(context.range_error("TypedArray offset is negative"_str));
        if (source.value().is_Object() &&
            heap.typed_array_snapshot(source.value().as_Object().id).unwrap().is_some())
            return set_from_typed_array(context, target.value(), source.value(), offset, span);
        return set_from_array_like(context, target.value(), source.value(), offset, span);
    }
    if (function == NativeFunction::TypedArraySubarray)
        return subarray(context, receiver, args, span);
    if (function == NativeFunction::TypedArraySort ||
        function == NativeFunction::TypedArrayToSorted) {
        auto comparator = argument(args, 0);
        if (!comparator.is_Undefined() && !context.is_callable(comparator))
            return Ok(context.type_error("TypedArray comparator is not callable"_str));
    }
    if (function >= NativeFunction::TypedArrayAt &&
        (function <= NativeFunction::TypedArrayCopyWithin ||
         (function >= NativeFunction::TypedArraySlice &&
          function <= NativeFunction::TypedArrayToSorted))) {
        auto object = heap.root(receiver).unwrap();
        if (!receiver.is_Object() ||
            heap.typed_array_snapshot(receiver.as_Object().id).unwrap().is_none())
            return Ok(context.type_error("incompatible TypedArray receiver"_str));
        auto bounds = heap.typed_array_bounds(receiver.as_Object().id).unwrap().unwrap();
        if (bounds.out_of_bounds)
            return Ok(context.type_error("TypedArray is out of bounds"_str));
        if ((function == NativeFunction::TypedArrayFill ||
             function == NativeFunction::TypedArrayReverse ||
             function == NativeFunction::TypedArraySort ||
             function == NativeFunction::TypedArrayCopyWithin) &&
            heap.is_immutable(bounds.buffer))
            return Ok(context.type_error("immutable TypedArray"_str));
        if (function == NativeFunction::TypedArrayKeys ||
            function == NativeFunction::TypedArrayValues ||
            function == NativeFunction::TypedArrayEntries) {
            auto kind = function == NativeFunction::TypedArrayKeys ? NativeIteratorKind::ArrayKeys
                        : function == NativeFunction::TypedArrayEntries
                            ? NativeIteratorKind::ArrayEntries
                            : NativeIteratorKind::ArrayValues;
            return normal(
                heap.make_iterator(kind, receiver, context.intrinsics().array_iterator_prototype)
                    .unwrap()
                    .value());
        }
        auto length = double(bounds.length.to_primitive());
        if (function == NativeFunction::TypedArrayAt) {
            auto converted = rstd_try(coercion::to_integer(context, argument(args, 0), span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            auto relative = converted.value()->as_Number().value;
            auto index = relative >= 0 ? relative : length + relative;
            if (index < 0 || index >= length)
                return normal(Value{});
            return context.get(object.value(), number::to_string(index), span);
        }
        if (function == NativeFunction::TypedArrayFill)
            return fill_elements(context, object.value(), bounds, args, span);
        if (function == NativeFunction::TypedArrayReverse)
            return reverse_elements(context, object.value(), bounds.length, span);
        if (function == NativeFunction::TypedArrayCopyWithin)
            return copy_within(context, object.value(), bounds, args, span);
        if (function == NativeFunction::TypedArraySlice)
            return slice_elements(context, object.value(), bounds, args, span);
        if (function == NativeFunction::TypedArrayMap ||
            function == NativeFunction::TypedArrayFilter)
            return map_filter(context, function, object.value(), bounds.length, args, span);
        if (function >= NativeFunction::TypedArrayFind &&
            function <= NativeFunction::TypedArrayFindLastIndex) {
            bool descending = function == NativeFunction::TypedArrayFindLast ||
                              function == NativeFunction::TypedArrayFindLastIndex;
            bool return_index = function == NativeFunction::TypedArrayFindIndex ||
                                function == NativeFunction::TypedArrayFindLastIndex;
            return array_operations::find_via_predicate(context, object.value(), length,
                                                        argument(args, 0), argument(args, 1),
                                                        descending, return_index, span);
        }
        if (function == NativeFunction::TypedArrayReduce ||
            function == NativeFunction::TypedArrayReduceRight)
            return reduce_elements(context, object.value(), bounds.length, args,
                                   function == NativeFunction::TypedArrayReduceRight, span);
        if (function >= NativeFunction::TypedArrayIncludes &&
            function <= NativeFunction::TypedArrayLastIndexOf) {
            auto kind = function == NativeFunction::TypedArrayIncludes
                            ? array_operations::SearchKind::Includes
                        : function == NativeFunction::TypedArrayLastIndexOf
                            ? array_operations::SearchKind::LastIndexOf
                            : array_operations::SearchKind::IndexOf;
            return array_operations::search_indexed(context, object.value(), length,
                                                    argument(args, 0), argument(args, 1),
                                                    args.len() > usize(1), kind, span);
        }
        if (function == NativeFunction::TypedArrayJoin ||
            function == NativeFunction::TypedArrayToLocaleString)
            return array_string::join_elements(context, object.value(), length, argument(args, 0),
                                               function == NativeFunction::TypedArrayToLocaleString,
                                               span);
        if (function == NativeFunction::TypedArrayToReversed)
            return to_reversed(context, object.value(), bounds.length, span);
        if (function == NativeFunction::TypedArrayWith)
            return with_element(context, object.value(), bounds, args, span);
        if (function == NativeFunction::TypedArraySort ||
            function == NativeFunction::TypedArrayToSorted)
            return sort_elements(context, object.value(), bounds, argument(args, 0),
                                 function == NativeFunction::TypedArrayToSorted, span);
        auto callback = heap.root(argument(args, 0)).unwrap();
        auto this_arg = heap.root(argument(args, 1)).unwrap();
        if (!context.is_callable(callback.value()))
            return Ok(context.type_error("TypedArray callback is not callable"_str));
        for (usize i{}; i < bounds.length; ++i) {
            rstd_try(context.tick(span));
            auto value = rstd_try(
                context.get(object.value(), number::to_string(double(i.to_primitive())), span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            auto retained = heap.root(*value.value()).unwrap();
            Vec<Value> parameters;
            parameters.push(retained.value());
            parameters.push(Value::Number(double(i.to_primitive())));
            parameters.push(object.value());
            auto called = rstd_try(
                context.call(callback.value(), this_arg.value(), parameters.as_slice(), span));
            if (called.abrupt())
                return Ok(rstd::move(called));
            if (function == NativeFunction::TypedArrayEvery && !called.value()->to_boolean())
                return normal(Value::Boolean(false));
            if (function == NativeFunction::TypedArraySome && called.value()->to_boolean())
                return normal(Value::Boolean(true));
        }
        return normal(function == NativeFunction::TypedArrayForEach
                          ? Value{}
                          : Value::Boolean(function == NativeFunction::TypedArrayEvery));
    }
    auto type = type_of(function).unwrap();
    if (new_target.is_Undefined())
        return Ok(context.type_error("TypedArray constructor requires new"_str));
    auto target = heap.root(new_target).unwrap();
    auto first = argument(args, 0);
    auto first_root = heap.root(first).unwrap();
    Option<usize> length;
    if (!first.is_Object() && !args.is_empty()) {
        auto converted = rstd_try(coercion::to_index(context, first, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        length = Some(usize(converted.value()->as_Number().value));
    } else if (args.is_empty()) {
        length = Some(usize());
    }
    auto fallback = prototype_intrinsic(type);
    auto parent = rstd_try(prototype_from_constructor(context, target.value(), fallback, span));
    if (parent.abrupt())
        return Ok(rstd::move(parent));
    auto prototype = parent.value()->as_Object().id;
    if (length.is_some())
        return make(context, type, *length, prototype);
    auto id = first.as_Object().id;
    if (heap.typed_array_snapshot(id).unwrap().is_some())
        return from_typed_array(context, type, id, prototype, span);
    if (heap.buffer_snapshot(id).unwrap().is_some()) {
        auto offset = heap.root(argument(args, 1)).unwrap();
        auto count = heap.root(argument(args, 2)).unwrap();
        return from_buffer(context, type, id, offset.value(), count.value(), prototype, span);
    }
    return from_object(context, type, first, prototype, span);
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto base = context.make_function(NativeFunction::TypedArray, "TypedArray"_str, 0);
    auto base_id = base.value().as_Object().id;
    (void)heap
        .define_data_property(base_id, {text("prototype"_str),
                                        Value::Object(intrinsics.typed_array_prototype), false,
                                        false, false})
        .unwrap();
    data(heap, intrinsics.typed_array_prototype, "constructor"_str, base.value());
    method(context, base_id, NativeFunction::TypedArrayFrom, "from"_str, 1);
    method(context, base_id, NativeFunction::TypedArrayOf, "of"_str, 0);
    auto species =
        context.make_function(NativeFunction::TypedArraySpeciesGet, "get [Symbol.species]"_str, 0);
    (void)heap
        .define_accessor_property(base_id, {JsSymbol::well_known(WellKnownSymbol::Species),
                                            species.value(), Value{}, false, true})
        .unwrap();
    auto accessor = [&](PropertyKey key, NativeFunction function, ref<str> name) {
        auto getter = context.make_function(function, name, 0);
        (void)heap
            .define_accessor_property(intrinsics.typed_array_prototype,
                                      {rstd::move(key), getter.value(), Value{}, false, true})
            .unwrap();
    };
    accessor(text("buffer"_str), NativeFunction::TypedArrayBufferGet, "get buffer"_str);
    accessor(text("byteLength"_str), NativeFunction::TypedArrayByteLengthGet, "get byteLength"_str);
    accessor(text("byteOffset"_str), NativeFunction::TypedArrayByteOffsetGet, "get byteOffset"_str);
    accessor(text("length"_str), NativeFunction::TypedArrayLengthGet, "get length"_str);
    accessor(JsSymbol::well_known(WellKnownSymbol::ToStringTag), NativeFunction::TypedArrayTagGet,
             "get [Symbol.toStringTag]"_str);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayAt, "at"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayKeys, "keys"_str,
           0);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayEntries,
           "entries"_str, 0);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayForEach,
           "forEach"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayEvery, "every"_str,
           1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArraySome, "some"_str,
           1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayFill, "fill"_str,
           1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayReverse,
           "reverse"_str, 0);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayCopyWithin,
           "copyWithin"_str, 2);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArraySet, "set"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArraySubarray,
           "subarray"_str, 2);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArraySlice, "slice"_str,
           2);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayMap, "map"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayFilter,
           "filter"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayFind, "find"_str,
           1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayFindIndex,
           "findIndex"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayFindLast,
           "findLast"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayFindLastIndex,
           "findLastIndex"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayReduce,
           "reduce"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayReduceRight,
           "reduceRight"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayIncludes,
           "includes"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayIndexOf,
           "indexOf"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayLastIndexOf,
           "lastIndexOf"_str, 1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayJoin, "join"_str,
           1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayToLocaleString,
           "toLocaleString"_str, 0);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayToReversed,
           "toReversed"_str, 0);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayWith, "with"_str,
           2);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArraySort, "sort"_str,
           1);
    method(context, intrinsics.typed_array_prototype, NativeFunction::TypedArrayToSorted,
           "toSorted"_str, 1);
    auto values = context.make_function(NativeFunction::TypedArrayValues, "values"_str, 0);
    data(heap, intrinsics.typed_array_prototype, "values"_str, values.value());
    (void)heap
        .define_data_property(
            intrinsics.typed_array_prototype,
            {JsSymbol::well_known(WellKnownSymbol::Iterator), values.value(), true, false, true})
        .unwrap();
    for (unsigned i = 0; i < 12; ++i) {
        auto type = types[i];
        auto name = binary_numeric::name(type);
        auto prototype = intrinsics.typed_array_prototypes[i];
        auto constructor =
            heap.root(Value::Object(intrinsics.typed_array_constructors[i])).unwrap();
        auto id = constructor.value().as_Object().id;
        (void)heap.set_prototype(id, Some(base_id)).unwrap();
        (void)heap
            .define_data_property(
                id, {text("prototype"_str), Value::Object(prototype), false, false, false})
            .unwrap();
        (void)heap
            .define_data_property(id,
                                  {text("BYTES_PER_ELEMENT"_str),
                                   Value::Number(binary_numeric::size(type)), false, false, false})
            .unwrap();
        (void)heap
            .define_data_property(prototype,
                                  {text("BYTES_PER_ELEMENT"_str),
                                   Value::Number(binary_numeric::size(type)), false, false, false})
            .unwrap();
        if (type == Type::Uint8)
            uint8_encoding::initialize(context, id, prototype);
        data(heap, prototype, "constructor"_str, constructor.value());
        data(heap, global, name, constructor.value());
    }
}
} // namespace vecjs::builtins::typed_array
