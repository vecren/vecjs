module;
#include <rstd/macro.hpp>

export module vecjs:builtins.array.core;
import :builtins.common;
import :core.array.core;
import :core.array.iterator.core;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::array_factory {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArrayFrom && function <= NativeFunction::ArraySpeciesGet;
}
template <class Context>
auto create(Context &context, Value constructor, Option<double> length, Span span)
    -> Result<Completion, Diagnostic> {
    if (context.is_constructor(constructor)) {
        Vec<Value> args;
        if (length.is_some())
            args.push(Value::Number(*length));
        return context.construct(constructor, args.as_slice(), constructor, span);
    }
    auto count = length.is_some() ? *length : 0;
    if (count > 4294967295.0)
        return Ok(context.range_error("invalid array length"_str));
    auto array = context.heap()
                     .make_array(static_cast<rstd::uint32_t>(count),
                                 Some(context.intrinsics().array_prototype))
                     .unwrap();
    return normal(array.value());
}
template <class Context>
auto species_create(Context &context, Value original, double length, Span span)
    -> Result<Completion, Diagnostic> {
    auto source = context.heap().root(original).unwrap();
    auto array = rstd_try(context.is_array(original, span));
    if (array.abrupt())
        return Ok(rstd::move(array));
    if (!array.value()->as_Boolean().value)
        return create(context, Value{}, Some(length), span);
    auto read = rstd_try(context.get(original, text("constructor"_str), span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    auto constructor = context.heap().root(*read.value()).unwrap();
    if (context.is_constructor(constructor.value())) {
        auto foreign = rstd_try(context.is_foreign_intrinsic_array(constructor.value(), span));
        if (foreign.abrupt())
            return Ok(rstd::move(foreign));
        if (foreign.value()->as_Boolean().value)
            constructor = context.heap().root(Value{}).unwrap();
    }
    if (constructor.value().is_Object()) {
        auto species = rstd_try(
            context.get(constructor.value(), JsSymbol::well_known(WellKnownSymbol::Species), span));
        if (species.abrupt())
            return Ok(rstd::move(species));
        constructor =
            context.heap().root(species.value()->is_Null() ? Value{} : *species.value()).unwrap();
    }
    if (!constructor.value().is_Undefined() && !context.is_constructor(constructor.value()))
        return Ok(context.type_error("array species is not a constructor"_str));
    return create(context, constructor.value(), Some(length), span);
}
template <class Context>
auto element(Context &context, Value target, double index, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    if (context.heap().try_store_array_element(target.as_Object().id, index, value,
                                               ~rstd::uint64_t(0)))
        return normal(target);
    auto retained = context.heap().root(value).unwrap();
    PropertyDescriptor desc;
    desc.value = Some(retained.value());
    desc.writable = Some(true);
    desc.enumerable = Some(true);
    desc.configurable = Some(true);
    return define(context, target.as_Object().id, number::to_string(index), desc, span);
}
template <class Context>
auto finish(Context &context, Value target, double length, Span span)
    -> Result<Completion, Diagnostic> {
    auto written = rstd_try(context.set(target, text("length"_str), Value::Number(length), span));
    if (written.abrupt())
        return Ok(rstd::move(written));
    return normal(target);
}
template <class Context>
auto map(Context &context, Value mapper, Value receiver, Value value, double index, Span span)
    -> Result<Completion, Diagnostic> {
    if (mapper.is_Undefined())
        return normal(value);
    auto retained = context.heap().root(value).unwrap();
    Vec<Value> args;
    args.push(Value(value));
    args.push(Value::Number(index));
    return context.call(mapper, receiver, args.as_slice(), span);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::ArraySpeciesGet)
        return normal(receiver);
    auto constructor = context.heap().root(receiver).unwrap();
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(context.heap().root(value).unwrap());
    if (function == NativeFunction::ArrayOf) {
        auto count = static_cast<double>(args.len().to_primitive());
        auto made = rstd_try(create(context, constructor.value(), Some(count), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        auto target = context.heap().root(*made.value()).unwrap();
        double index = 0;
        for (const auto &value : args) {
            rstd_try(context.tick(span));
            auto defined = rstd_try(element(context, target.value(), index++, value, span));
            if (defined.abrupt())
                return Ok(rstd::move(defined));
        }
        return finish(context, target.value(), count, span);
    }
    auto source = argument(args, 0), mapper = argument(args, 1), this_arg = argument(args, 2);
    if (!mapper.is_Undefined() && !context.is_callable(mapper))
        return Ok(context.type_error("Array.from mapper is not callable"_str));
    auto method = rstd_try(
        iteration::method(context, source, JsSymbol::well_known(WellKnownSymbol::Iterator), span));
    if (method.abrupt())
        return Ok(rstd::move(method));
    if (!method.value()->is_Undefined()) {
        auto callable = context.heap().root(*method.value()).unwrap();
        auto made = rstd_try(create(context, constructor.value(), None(), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        auto target = context.heap().root(*made.value()).unwrap();
        auto acquired = rstd_try(iteration::from_method(context, source, callable.value(), span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto record = rstd::move(acquired.as_Iterator().record);
        for (double index = 0;; ++index) {
            rstd_try(context.tick(span));
            if (index >= 9007199254740991.0)
                return iteration::close(
                    context, record,
                    context.type_error("Array.from exceeds maximum safe integer"_str), span);
            auto next = rstd_try(iteration::step_value(context, record, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                return finish(context, target.value(), index, span);
            auto mapped = rstd_try(map(context, mapper, this_arg, *next.value(), index, span));
            if (mapped.abrupt())
                return iteration::close(context, record, rstd::move(mapped), span);
            auto defined = rstd_try(element(context, target.value(), index, *mapped.value(), span));
            if (defined.abrupt())
                return iteration::close(context, record, rstd::move(defined), span);
        }
    }
    auto boxed = rstd_try(context.to_object(source, span));
    if (boxed.abrupt())
        return Ok(rstd::move(boxed));
    auto array_like = context.heap().root(*boxed.value()).unwrap();
    auto length = rstd_try(coercion::length_of_array_like(context, array_like.value(), span));
    if (length.abrupt())
        return Ok(rstd::move(length));
    auto count = length.value()->as_Number().value;
    auto made = rstd_try(create(context, constructor.value(), Some(count), span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = context.heap().root(*made.value()).unwrap();
    for (double index = 0; index < count; ++index) {
        rstd_try(context.tick(span));
        auto value = rstd_try(context.get(array_like.value(), number::to_string(index), span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto mapped = rstd_try(map(context, mapper, this_arg, *value.value(), index, span));
        if (mapped.abrupt())
            return Ok(rstd::move(mapped));
        auto defined = rstd_try(element(context, target.value(), index, *mapped.value(), span));
        if (defined.abrupt())
            return Ok(rstd::move(defined));
    }
    return finish(context, target.value(), count, span);
}
template <class Context> void initialize(Context &context, ObjectId constructor) {
    method(context, constructor, NativeFunction::ArrayFrom, "from"_str, 1);
    method(context, constructor, NativeFunction::ArrayFromAsync, "fromAsync"_str, 1);
    method(context, constructor, NativeFunction::ArrayOf, "of"_str, 0);
    auto getter =
        context.make_function(NativeFunction::ArraySpeciesGet, "get [Symbol.species]"_str, 0);
    (void)context.heap()
        .define_accessor_property(constructor, {JsSymbol::well_known(WellKnownSymbol::Species),
                                                getter.value(), Value{}, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::array_factory

export namespace vecjs::builtins::array_transform {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArrayMap && function <= NativeFunction::ArraySplice;
}
template <class Context>
auto copy_present(Context &context, Value source, Value target, double from, double to, Span span)
    -> Result<Completion, Diagnostic> {
    auto key = number::to_string(from);
    auto present = rstd_try(context.has(source, key, span));
    if (present.abrupt() || !present.value()->as_Boolean().value)
        return Ok(rstd::move(present));
    auto value = rstd_try(context.get(source, key, span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    return array_factory::element(context, target, to, *value.value(), span);
}
template <class Context>
auto map_filter(Context &context, NativeFunction function, Value object, double length,
                slice<Value> args, Span span) -> Result<Completion, Diagnostic> {
    auto callback = argument(args, 0), receiver = argument(args, 1);
    if (!context.is_callable(callback))
        return Ok(context.type_error("array callback is not callable"_str));
    bool filtering = function == NativeFunction::ArrayFilter;
    auto made =
        rstd_try(array_factory::species_create(context, object, filtering ? 0 : length, span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = context.heap().root(*made.value()).unwrap();
    double to = 0;
    for (double index = 0; index < length; ++index) {
        rstd_try(context.tick(span));
        auto key = number::to_string(index);
        auto present = rstd_try(context.has(object, key, span));
        if (present.abrupt())
            return Ok(rstd::move(present));
        if (!present.value()->as_Boolean().value)
            continue;
        auto value = rstd_try(context.get(object, key, span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto retained = context.heap().root(*value.value()).unwrap();
        Vec<Value> parameters;
        parameters.push(retained.value());
        parameters.push(Value::Number(index));
        parameters.push(Value(object));
        auto called = rstd_try(context.call(callback, receiver, parameters.as_slice(), span));
        if (called.abrupt())
            return Ok(rstd::move(called));
        if (!filtering || called.value()->to_boolean()) {
            auto defined = rstd_try(
                array_factory::element(context, target.value(), filtering ? to++ : index,
                                       filtering ? retained.value() : *called.value(), span));
            if (defined.abrupt())
                return Ok(rstd::move(defined));
        }
    }
    return normal(target.value());
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto input = context.heap().root(receiver).unwrap();
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(context.heap().root(value).unwrap());
    auto converted = rstd_try(context.to_object(receiver, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto source = context.heap().root(*converted.value()).unwrap();
    auto object = source.value();
    auto count = rstd_try(coercion::length_of_array_like(context, object, span));
    if (count.abrupt())
        return Ok(rstd::move(count));
    auto length = count.value()->as_Number().value;
    if (function == NativeFunction::ArrayMap || function == NativeFunction::ArrayFilter)
        return map_filter(context, function, object, length, args, span);
    auto start = rstd_try(coercion::to_integer(context, argument(args, 0), span));
    if (start.abrupt())
        return Ok(rstd::move(start));
    auto first = array_operations::boundary(start.value()->as_Number().value, length);
    if (function == NativeFunction::ArraySlice) {
        double last = length;
        if (!argument(args, 1).is_Undefined()) {
            auto end = rstd_try(coercion::to_integer(context, argument(args, 1), span));
            if (end.abrupt())
                return Ok(rstd::move(end));
            last = array_operations::boundary(end.value()->as_Number().value, length);
        }
        auto size = last > first ? last - first : 0;
        auto made = rstd_try(array_factory::species_create(context, object, size, span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        auto target = context.heap().root(*made.value()).unwrap();
        double index = 0;
        for (double from = first; from < last; ++from, ++index) {
            rstd_try(context.tick(span));
            auto copied =
                rstd_try(copy_present(context, object, target.value(), from, index, span));
            if (copied.abrupt())
                return Ok(rstd::move(copied));
        }
        return array_factory::finish(context, target.value(), index, span);
    }
    auto inserted = args.len() > usize(2) ? args.len() - usize(2) : usize(0);
    auto item_count = static_cast<double>(inserted.to_primitive());
    double deleted = 0;
    if (args.len() == usize(1))
        deleted = length - first;
    else if (args.len() > usize(1)) {
        auto converted_count = rstd_try(coercion::to_integer(context, argument(args, 1), span));
        if (converted_count.abrupt())
            return Ok(rstd::move(converted_count));
        auto value = converted_count.value()->as_Number().value;
        deleted = value <= 0 ? 0 : value < length - first ? value : length - first;
    }
    auto remaining = length - deleted;
    if (item_count > 9007199254740991.0 - remaining)
        return Ok(context.type_error("array-like length exceeds maximum safe integer"_str));
    auto made = rstd_try(array_factory::species_create(context, object, deleted, span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = context.heap().root(*made.value()).unwrap();
    for (double index = 0; index < deleted; ++index) {
        rstd_try(context.tick(span));
        auto copied =
            rstd_try(copy_present(context, object, target.value(), first + index, index, span));
        if (copied.abrupt())
            return Ok(rstd::move(copied));
    }
    auto finished = rstd_try(array_factory::finish(context, target.value(), deleted, span));
    if (finished.abrupt())
        return Ok(rstd::move(finished));
    auto move_index = [&](double from, double to) -> Result<Completion, Diagnostic> {
        rstd_try(context.tick(span));
        const auto id = object.as_Object().id;
        if constexpr (requires { context.try_move_array_element(id, from, to); }) {
            if (context.try_move_array_element(id, from, to))
                return Ok(Completion::normal());
        }
        return array_operations::move_element(context, object, from, to, span);
    };
    if (item_count < deleted) {
        for (double index = first; index < remaining; ++index) {
            auto moved = rstd_try(move_index(index + deleted, index + item_count));
            if (moved.abrupt())
                return Ok(rstd::move(moved));
        }
        for (double index = length; index > remaining + item_count; --index) {
            rstd_try(context.tick(span));
            auto removed = rstd_try(context.remove(object, number::to_string(index - 1), span));
            if (removed.abrupt())
                return Ok(rstd::move(removed));
        }
    } else if (item_count > deleted) {
        for (double index = remaining; index > first; --index) {
            auto moved = rstd_try(move_index(index + deleted - 1, index + item_count - 1));
            if (moved.abrupt())
                return Ok(rstd::move(moved));
        }
    }
    for (usize index{}; index < inserted; ++index) {
        rstd_try(context.tick(span));
        auto written = rstd_try(context.set(
            object, number::to_string(first + static_cast<double>(index.to_primitive())),
            args[index + usize(2)], span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    auto written = rstd_try(array_factory::finish(context, object, remaining + item_count, span));
    if (written.abrupt())
        return Ok(rstd::move(written));
    return normal(target.value());
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::ArrayMap, "map"_str, 1);
    method(context, prototype, NativeFunction::ArrayFilter, "filter"_str, 1);
    method(context, prototype, NativeFunction::ArraySlice, "slice"_str, 2);
    method(context, prototype, NativeFunction::ArraySplice, "splice"_str, 2);
}
} // namespace vecjs::builtins::array_transform

export namespace vecjs::builtins::array_flatten {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArrayConcat && function <= NativeFunction::ArrayFlatMap;
}
template <class Context>
auto is_concat_spreadable(Context &context, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    if (!value.is_Object())
        return normal(Value::Boolean(false));
    auto retained = context.heap().root(value).unwrap();
    auto read = rstd_try(
        context.get(value, JsSymbol::well_known(WellKnownSymbol::IsConcatSpreadable), span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    if (read.value()->is_Undefined())
        return context.is_array(value, span);
    return normal(Value::Boolean(read.value()->to_boolean()));
}
template <class Context>
auto concat(Context &context, Value object, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto made = rstd_try(array_factory::species_create(context, object, 0, span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = context.heap().root(*made.value()).unwrap();
    double index = 0;
    for (usize item{}; item <= args.len(); ++item) {
        rstd_try(context.tick(span));
        auto source = item == usize(0) ? object : args[item - usize(1)];
        auto spread = rstd_try(is_concat_spreadable(context, source, span));
        if (spread.abrupt())
            return Ok(rstd::move(spread));
        if (spread.value()->as_Boolean().value) {
            auto length = rstd_try(coercion::length_of_array_like(context, source, span));
            if (length.abrupt())
                return Ok(rstd::move(length));
            auto count = length.value()->as_Number().value;
            if (count > 9007199254740991.0 - index)
                return Ok(context.type_error("concat exceeds maximum safe integer"_str));
            for (double from = 0; from < count; ++from, ++index) {
                rstd_try(context.tick(span));
                auto key = number::to_string(from);
                auto present = rstd_try(context.has(source, key, span));
                if (present.abrupt())
                    return Ok(rstd::move(present));
                if (!present.value()->as_Boolean().value)
                    continue;
                auto value = rstd_try(context.get(source, key, span));
                if (value.abrupt())
                    return Ok(rstd::move(value));
                auto defined = rstd_try(
                    array_factory::element(context, target.value(), index, *value.value(), span));
                if (defined.abrupt())
                    return Ok(rstd::move(defined));
            }
        } else {
            if (index >= 9007199254740991.0)
                return Ok(context.type_error("concat exceeds maximum safe integer"_str));
            auto defined =
                rstd_try(array_factory::element(context, target.value(), index++, source, span));
            if (defined.abrupt())
                return Ok(rstd::move(defined));
        }
    }
    return array_factory::finish(context, target.value(), index, span);
}
struct Frame {
    Root source;
    double length;
    double index;
    double depth;
    bool mapping;
};
template <class Context>
auto flatten_into_array(Context &context, Value target, Value source, double source_length,
                        double start, double depth, Value mapper, Value this_arg, Span span)
    -> Result<Completion, Diagnostic> {
    auto destination = context.heap().root(target).unwrap();
    auto callback = context.heap().root(mapper).unwrap();
    auto receiver = context.heap().root(this_arg).unwrap();
    Vec<Frame> frames;
    frames.push(Frame{context.heap().root(source).unwrap(), source_length, 0, depth,
                      !mapper.is_Undefined()});
    auto index = start;
    while (!frames.is_empty()) {
        rstd_try(context.tick(span));
        auto &frame = frames[frames.len() - usize(1)];
        if (frame.index >= frame.length) {
            (void)frames.pop();
            continue;
        }
        auto source_index = frame.index++;
        auto key = number::to_string(source_index);
        auto present = rstd_try(context.has(frame.source.value(), key, span));
        if (present.abrupt())
            return Ok(rstd::move(present));
        if (!present.value()->as_Boolean().value)
            continue;
        auto read = rstd_try(context.get(frame.source.value(), key, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        auto value = context.heap().root(*read.value()).unwrap();
        if (frame.mapping) {
            Vec<Value> parameters;
            parameters.push(value.value());
            parameters.push(Value::Number(source_index));
            parameters.push(frame.source.value());
            auto mapped = rstd_try(
                context.call(callback.value(), receiver.value(), parameters.as_slice(), span));
            if (mapped.abrupt())
                return Ok(rstd::move(mapped));
            value = context.heap().root(*mapped.value()).unwrap();
        }
        bool flatten = false;
        if (frame.depth > 0) {
            auto array = rstd_try(context.is_array(value.value(), span));
            if (array.abrupt())
                return Ok(rstd::move(array));
            flatten = array.value()->as_Boolean().value;
        }
        if (flatten) {
            auto length = rstd_try(coercion::length_of_array_like(context, value.value(), span));
            if (length.abrupt())
                return Ok(rstd::move(length));
            auto next_depth = frame.depth - 1;
            frames.push(
                Frame{rstd::move(value), length.value()->as_Number().value, 0, next_depth, false});
        } else {
            if (index >= 9007199254740991.0)
                return Ok(context.type_error("flattened array exceeds maximum safe integer"_str));
            auto defined =
                rstd_try(array_factory::element(context, target, index++, value.value(), span));
            if (defined.abrupt())
                return Ok(rstd::move(defined));
        }
    }
    return normal(Value::Number(index));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto input = context.heap().root(receiver).unwrap();
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(context.heap().root(value).unwrap());
    auto converted = rstd_try(context.to_object(receiver, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto source = context.heap().root(*converted.value()).unwrap();
    if (function == NativeFunction::ArrayConcat)
        return concat(context, source.value(), args, span);
    auto length = rstd_try(coercion::length_of_array_like(context, source.value(), span));
    if (length.abrupt())
        return Ok(rstd::move(length));
    double depth = 1;
    Value mapper;
    if (function == NativeFunction::ArrayFlatMap) {
        mapper = argument(args, 0);
        if (!context.is_callable(mapper))
            return Ok(context.type_error("flatMap mapper is not callable"_str));
    } else if (!argument(args, 0).is_Undefined()) {
        auto converted_depth = rstd_try(coercion::to_integer(context, argument(args, 0), span));
        if (converted_depth.abrupt())
            return Ok(rstd::move(converted_depth));
        depth = converted_depth.value()->as_Number().value;
        if (depth < 0)
            depth = 0;
    }
    auto made = rstd_try(array_factory::species_create(context, source.value(), 0, span));
    if (made.abrupt())
        return Ok(rstd::move(made));
    auto target = context.heap().root(*made.value()).unwrap();
    auto flattened = rstd_try(flatten_into_array(context, target.value(), source.value(),
                                                 length.value()->as_Number().value, 0, depth,
                                                 mapper, argument(args, 1), span));
    if (flattened.abrupt())
        return Ok(rstd::move(flattened));
    return normal(target.value());
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::ArrayConcat, "concat"_str, 1);
    method(context, prototype, NativeFunction::ArrayFlat, "flat"_str, 0);
    method(context, prototype, NativeFunction::ArrayFlatMap, "flatMap"_str, 1);
}
} // namespace vecjs::builtins::array_flatten

export namespace vecjs::builtins::array_mutation {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArrayAt && function <= NativeFunction::ArrayUnshift;
}
template <class Context>
auto reverse(Context &context, Value object, double length, Span span)
    -> Result<Completion, Diagnostic> {
    auto middle = number::to_integer(length / 2);
    for (double lower = 0; lower < middle; ++lower) {
        rstd_try(context.tick(span));
        auto lower_key = number::to_string(lower),
             upper_key = number::to_string(length - lower - 1);
        auto lower_exists = rstd_try(context.has(object, lower_key, span));
        if (lower_exists.abrupt())
            return Ok(rstd::move(lower_exists));
        auto lower_value = context.heap().root(Value{}).unwrap();
        if (lower_exists.value()->as_Boolean().value) {
            auto read = rstd_try(context.get(object, lower_key, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            lower_value = context.heap().root(*read.value()).unwrap();
        }
        auto upper_exists = rstd_try(context.has(object, upper_key, span));
        if (upper_exists.abrupt())
            return Ok(rstd::move(upper_exists));
        auto upper_value = context.heap().root(Value{}).unwrap();
        if (upper_exists.value()->as_Boolean().value) {
            auto read = rstd_try(context.get(object, upper_key, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            upper_value = context.heap().root(*read.value()).unwrap();
        }
        bool has_lower = lower_exists.value()->as_Boolean().value;
        bool has_upper = upper_exists.value()->as_Boolean().value;
        if (has_upper) {
            auto written = rstd_try(context.set(object, lower_key, upper_value.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
            auto finished =
                has_lower ? rstd_try(context.set(object, upper_key, lower_value.value(), span))
                          : rstd_try(context.remove(object, upper_key, span));
            if (finished.abrupt())
                return Ok(rstd::move(finished));
        } else if (has_lower) {
            auto removed = rstd_try(context.remove(object, lower_key, span));
            if (removed.abrupt())
                return Ok(rstd::move(removed));
            auto written = rstd_try(context.set(object, upper_key, lower_value.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    }
    return normal(object);
}
template <class Context>
auto shift(Context &context, Value object, double length, Span span)
    -> Result<Completion, Diagnostic> {
    auto first = context.heap().root(Value{}).unwrap();
    if (length > 0) {
        auto read = rstd_try(context.get(object, text("0"_str), span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        first = context.heap().root(*read.value()).unwrap();
        for (double index = 1; index < length; ++index) {
            rstd_try(context.tick(span));
            auto moved =
                rstd_try(array_operations::move_element(context, object, index, index - 1, span));
            if (moved.abrupt())
                return Ok(rstd::move(moved));
        }
        auto removed = rstd_try(context.remove(object, number::to_string(--length), span));
        if (removed.abrupt())
            return Ok(rstd::move(removed));
    }
    auto written = rstd_try(context.set(object, text("length"_str), Value::Number(length), span));
    if (written.abrupt())
        return Ok(rstd::move(written));
    return normal(first.value());
}
template <class Context>
auto unshift(Context &context, Value object, double length, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto count = static_cast<double>(args.len().to_primitive());
    if (count > 0) {
        if (count > 9007199254740991.0 - length)
            return Ok(context.type_error("array-like length exceeds maximum safe integer"_str));
        for (double index = length; index > 0; --index) {
            rstd_try(context.tick(span));
            auto moved = rstd_try(array_operations::move_element(context, object, index - 1,
                                                                 index + count - 1, span));
            if (moved.abrupt())
                return Ok(rstd::move(moved));
        }
        double index = 0;
        for (const auto &value : args) {
            rstd_try(context.tick(span));
            auto written = rstd_try(context.set(object, number::to_string(index++), value, span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    }
    auto written =
        rstd_try(context.set(object, text("length"_str), Value::Number(length + count), span));
    if (written.abrupt())
        return Ok(rstd::move(written));
    return normal(Value::Number(length + count));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto input = context.heap().root(receiver).unwrap();
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(context.heap().root(value).unwrap());
    auto converted = rstd_try(context.to_object(receiver, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto source = context.heap().root(*converted.value()).unwrap();
    auto object = source.value();
    auto count = rstd_try(coercion::length_of_array_like(context, object, span));
    if (count.abrupt())
        return Ok(rstd::move(count));
    auto length = count.value()->as_Number().value;
    if (function == NativeFunction::ArrayReverse)
        return reverse(context, object, length, span);
    if (function == NativeFunction::ArrayShift)
        return shift(context, object, length, span);
    if (function == NativeFunction::ArrayUnshift)
        return unshift(context, object, length, args, span);
    auto start = rstd_try(coercion::to_integer(
        context, argument(args, function == NativeFunction::ArrayFill ? 1 : 0), span));
    if (start.abrupt())
        return Ok(rstd::move(start));
    auto relative = start.value()->as_Number().value;
    if (function == NativeFunction::ArrayAt) {
        auto index = relative >= 0 ? relative : length + relative;
        if (index < 0 || index >= length)
            return normal(Value{});
        return context.get(object, number::to_string(index), span);
    }
    auto to = array_operations::boundary(relative, length);
    double from = 0;
    if (function == NativeFunction::ArrayCopyWithin) {
        auto read = rstd_try(coercion::to_integer(context, argument(args, 1), span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        from = array_operations::boundary(read.value()->as_Number().value, length);
    }
    double end = length;
    if (!argument(args, 2).is_Undefined()) {
        auto read = rstd_try(coercion::to_integer(context, argument(args, 2), span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        end = array_operations::boundary(read.value()->as_Number().value, length);
    }
    if (function == NativeFunction::ArrayFill) {
        for (; to < end; ++to) {
            rstd_try(context.tick(span));
            auto written =
                rstd_try(context.set(object, number::to_string(to), argument(args, 0), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    } else {
        auto remaining = end - from < length - to ? end - from : length - to;
        double direction = 1;
        if (from < to && to < from + remaining) {
            direction = -1;
            from += remaining - 1;
            to += remaining - 1;
        }
        for (; remaining > 0; --remaining, from += direction, to += direction) {
            rstd_try(context.tick(span));
            auto moved = rstd_try(array_operations::move_element(context, object, from, to, span));
            if (moved.abrupt())
                return Ok(rstd::move(moved));
        }
    }
    return normal(object);
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::ArrayAt, "at"_str, 1);
    method(context, prototype, NativeFunction::ArrayFill, "fill"_str, 1);
    method(context, prototype, NativeFunction::ArrayCopyWithin, "copyWithin"_str, 2);
    method(context, prototype, NativeFunction::ArrayReverse, "reverse"_str, 0);
    method(context, prototype, NativeFunction::ArrayShift, "shift"_str, 0);
    method(context, prototype, NativeFunction::ArrayUnshift, "unshift"_str, 1);
}
} // namespace vecjs::builtins::array_mutation

export namespace vecjs::builtins::array_copy {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArraySort && function <= NativeFunction::ArrayWith;
}
template <class Context>
auto copy_element(Context &context, Value source, Value target, double from, double to, Span span)
    -> Result<Completion, Diagnostic> {
    auto value = rstd_try(context.get(source, number::to_string(from), span));
    if (value.abrupt())
        return Ok(rstd::move(value));
    return array_factory::element(context, target, to, *value.value(), span);
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto input = context.heap().root(receiver).unwrap();
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(context.heap().root(value).unwrap());
    bool sorting =
        function == NativeFunction::ArraySort || function == NativeFunction::ArrayToSorted;
    auto comparator = argument(args, 0);
    if (sorting && !comparator.is_Undefined() && !context.is_callable(comparator))
        return Ok(context.type_error("array comparator is not callable"_str));
    auto converted = rstd_try(context.to_object(receiver, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto source = context.heap().root(*converted.value()).unwrap();
    auto object = source.value();
    auto count = rstd_try(coercion::length_of_array_like(context, object, span));
    if (count.abrupt())
        return Ok(rstd::move(count));
    auto length = count.value()->as_Number().value;
    double first = 0, skipped = 0, new_length = length;
    auto inserted = args.len() > usize(2) ? args.len() - usize(2) : usize(0);
    if (function == NativeFunction::ArrayToSpliced || function == NativeFunction::ArrayWith) {
        auto start = rstd_try(coercion::to_integer(context, argument(args, 0), span));
        if (start.abrupt())
            return Ok(rstd::move(start));
        auto relative = start.value()->as_Number().value;
        if (function == NativeFunction::ArrayWith) {
            first = relative >= 0 ? relative : length + relative;
            if (first < 0 || first >= length)
                return Ok(context.range_error("array replacement index is out of range"_str));
        } else {
            first = array_operations::boundary(relative, length);
            if (args.len() == usize(1))
                skipped = length - first;
            else if (args.len() > usize(1)) {
                auto read = rstd_try(coercion::to_integer(context, argument(args, 1), span));
                if (read.abrupt())
                    return Ok(rstd::move(read));
                auto skip = read.value()->as_Number().value;
                skipped = skip <= 0 ? 0 : skip < length - first ? skip : length - first;
            }
            auto added = static_cast<double>(inserted.to_primitive());
            auto remaining = length - skipped;
            if (added > 9007199254740991.0 - remaining)
                return Ok(context.type_error("array-like length exceeds maximum safe integer"_str));
            new_length = remaining + added;
        }
    }
    auto target = context.heap().root(object).unwrap();
    if (function != NativeFunction::ArraySort) {
        auto made = rstd_try(array_factory::create(context, Value{}, Some(new_length), span));
        if (made.abrupt())
            return Ok(rstd::move(made));
        target = context.heap().root(*made.value()).unwrap();
    }
    if (sorting) {
        auto sorted = rstd_try(array_sort::indexed_properties(context, object, length, comparator,
                                                              function == NativeFunction::ArraySort
                                                                  ? array_sort::Holes::Skip
                                                                  : array_sort::Holes::ReadThrough,
                                                              array_sort::Comparison::Array, span));
        if (sorted.is_Abrupt())
            return Ok(rstd::move(sorted.as_Abrupt().completion));
        double index = 0;
        for (const auto &value : sorted.as_Values().items) {
            rstd_try(context.tick(span));
            auto written =
                function == NativeFunction::ArraySort
                    ? rstd_try(context.set(object, number::to_string(index), value.value(), span))
                    : rstd_try(array_factory::element(context, target.value(), index, value.value(),
                                                      span));
            if (written.abrupt())
                return Ok(rstd::move(written));
            ++index;
        }
        if (function == NativeFunction::ArraySort) {
            for (; index < length; ++index) {
                rstd_try(context.tick(span));
                auto removed = rstd_try(context.remove(object, number::to_string(index), span));
                if (removed.abrupt())
                    return Ok(rstd::move(removed));
            }
        }
    } else if (function == NativeFunction::ArrayToSpliced) {
        double index = 0;
        for (; index < first; ++index) {
            rstd_try(context.tick(span));
            auto copied =
                rstd_try(copy_element(context, object, target.value(), index, index, span));
            if (copied.abrupt())
                return Ok(rstd::move(copied));
        }
        for (usize arg{}; arg < inserted; ++arg, ++index) {
            rstd_try(context.tick(span));
            auto defined = rstd_try(
                array_factory::element(context, target.value(), index, args[arg + usize(2)], span));
            if (defined.abrupt())
                return Ok(rstd::move(defined));
        }
        for (auto from = first + skipped; index < new_length; ++from, ++index) {
            rstd_try(context.tick(span));
            auto copied =
                rstd_try(copy_element(context, object, target.value(), from, index, span));
            if (copied.abrupt())
                return Ok(rstd::move(copied));
        }
    } else {
        for (double index = 0; index < length; ++index) {
            rstd_try(context.tick(span));
            auto copied =
                function == NativeFunction::ArrayWith && index == first
                    ? rstd_try(array_factory::element(context, target.value(), index,
                                                      argument(args, 1), span))
                    : rstd_try(copy_element(
                          context, object, target.value(),
                          function == NativeFunction::ArrayToReversed ? length - index - 1 : index,
                          index, span));
            if (copied.abrupt())
                return Ok(rstd::move(copied));
        }
    }
    return normal(target.value());
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::ArraySort, "sort"_str, 1);
    method(context, prototype, NativeFunction::ArrayToSorted, "toSorted"_str, 1);
    method(context, prototype, NativeFunction::ArrayToReversed, "toReversed"_str, 0);
    method(context, prototype, NativeFunction::ArrayToSpliced, "toSpliced"_str, 2);
    method(context, prototype, NativeFunction::ArrayWith, "with"_str, 2);
}
} // namespace vecjs::builtins::array_copy

export namespace vecjs::builtins::array_string {
inline auto handles(NativeFunction function) -> bool {
    return function == NativeFunction::ArrayJoin || function == NativeFunction::ArrayToLocaleString;
}
template <class Context>
auto join_elements(Context &context, Value receiver, double count, slice<Value> args, bool locale,
                   Span span) -> Result<Completion, Diagnostic> {
    auto source = context.heap().root(receiver).unwrap();
    auto separator_root = context.heap().root(argument(args, 0)).unwrap();
    auto options = context.heap().root(argument(args, 1)).unwrap();
    const Value locale_args[] = {separator_root.value(), options.value()};
    JsString separator = text(","_str);
    if (!locale && !separator_root.value().is_Undefined()) {
        auto read = rstd_try(coercion::to_string(context, separator_root.value(), span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        separator = read.value()->as_String().value;
    }
    JsString result;
    for (double i = 0; i < count; ++i) {
        rstd_try(context.tick(span));
        if (i > 0)
            result = result.concat(separator);
        auto read = rstd_try(context.get(source.value(), number::to_string(i), span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        if (read.value()->is_Undefined() || read.value()->is_Null())
            continue;
        auto element = context.heap().root(*read.value()).unwrap();
        if (locale) {
            auto method = rstd_try(context.get(element.value(), text("toLocaleString"_str), span));
            if (method.abrupt())
                return Ok(rstd::move(method));
            auto callable = context.heap().root(*method.value()).unwrap();
            auto called = rstd_try(context.call(callable.value(), element.value(),
                                                slice<Value>::from_array(locale_args), span));
            if (called.abrupt())
                return Ok(rstd::move(called));
            element = context.heap().root(*called.value()).unwrap();
        }
        auto string = rstd_try(coercion::to_string(context, element.value(), span));
        if (string.abrupt())
            return Ok(rstd::move(string));
        result = result.concat(string.value()->as_String().value);
    }
    return normal(Value::String(rstd::move(result)));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto input = context.heap().root(receiver).unwrap();
    Vec<Root> arguments;
    for (const auto &value : args)
        arguments.push(context.heap().root(value).unwrap());
    auto converted = rstd_try(context.to_object(receiver, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto source = context.heap().root(*converted.value()).unwrap();
    auto length = rstd_try(coercion::length_of_array_like(context, source.value(), span));
    if (length.abrupt())
        return Ok(rstd::move(length));
    return join_elements(context, source.value(), length.value()->as_Number().value, args,
                         function == NativeFunction::ArrayToLocaleString, span);
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::ArrayJoin, "join"_str, 1);
    method(context, prototype, NativeFunction::ArrayToLocaleString, "toLocaleString"_str, 0);
}
} // namespace vecjs::builtins::array_string

export namespace vecjs::builtins::array {
struct Mutation {
    Value value;
    rstd::uint64_t steps{};
};
inline auto try_dense_mutation(Heap &heap, NativeFunction function, const Value &receiver,
                               slice<Value> args, rstd::uint64_t available) -> Mutation {
    if (!receiver.is_Object() || available < 3)
        return {};
    const auto id = receiver.as_Object().id;
    // Both methods read and set length. Push also ticks before each indexed Set.
    if (function == NativeFunction::ArrayPush) {
        const auto count = args.len().to_primitive();
        if (count > available - 2)
            return {};
        const auto appended = heap.try_append_array(id, args, available - 2 - count);
        if (appended.lookups)
            return {Value::Number(appended.length), 2 + count + appended.lookups};
    } else if (function == NativeFunction::ArrayPop) {
        if (auto value = heap.try_pop_array(id); value.is_some())
            return {rstd::move(*value), 3};
    }
    return {};
}

inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::ArrayPush && function <= NativeFunction::ArrayReduceRight;
}
template <class Context>
auto iterate(Context &context, NativeFunction function, Value object, double count,
             slice<Value> args, Span span) -> Result<Completion, Diagnostic> {
    auto callback = argument(args, 0);
    if (!context.is_callable(callback))
        return Ok(context.type_error("array callback is not callable"_str));
    bool reducing =
        function == NativeFunction::ArrayReduce || function == NativeFunction::ArrayReduceRight;
    bool reverse = function == NativeFunction::ArrayReduceRight;
    bool initialized = args.len() > usize(1);
    auto accumulator = argument(args, 1);
    auto receiver = reducing ? Value{} : argument(args, 1);
    for (double index = reverse ? count - 1 : 0; index >= 0 && index < count;
         index += reverse ? -1 : 1) {
        rstd_try(context.tick(span));
        auto key = number::to_string(index);
        auto present = rstd_try(context.has(object, key, span));
        if (present.abrupt())
            return Ok(rstd::move(present));
        if (!present.value()->as_Boolean().value)
            continue;
        auto read = rstd_try(context.get(object, key, span));
        if (read.abrupt())
            return Ok(rstd::move(read));
        auto value = *read.value();
        if (reducing && !initialized) {
            accumulator = value;
            initialized = true;
            continue;
        }
        Vec<Value> parameters;
        if (reducing)
            parameters.push(Value(accumulator));
        parameters.push(Value(value));
        parameters.push(Value::Number(index));
        parameters.push(Value(object));
        auto result = rstd_try(context.call(callback, receiver, parameters.as_slice(), span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        if (reducing) {
            accumulator = *result.value();
        } else {
            auto selected = result.value()->to_boolean();
            if (function == NativeFunction::ArrayEvery && !selected)
                return normal(Value::Boolean(false));
            if (function == NativeFunction::ArraySome && selected)
                return normal(Value::Boolean(true));
        }
    }
    if (reducing) {
        if (!initialized)
            return Ok(context.type_error("reduce requires an element or an initial value"_str));
        return normal(accumulator);
    }
    if (function == NativeFunction::ArrayEvery || function == NativeFunction::ArraySome)
        return normal(Value::Boolean(function == NativeFunction::ArrayEvery));
    return normal(Value{});
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto callback = context.heap().root(argument(args, 0)).unwrap();
    auto this_arg = context.heap().root(argument(args, 1)).unwrap();
    auto converted = rstd_try(context.to_object(receiver, span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    auto source = context.heap().root(*converted.value()).unwrap();
    auto object = source.value();
    auto length = rstd_try(coercion::length_of_array_like(context, object, span));
    if (length.abrupt())
        return Ok(rstd::move(length));
    auto count = length.value()->as_Number().value;
    if (function >= NativeFunction::ArrayFind && function <= NativeFunction::ArrayFindLastIndex) {
        bool descending = function == NativeFunction::ArrayFindLast ||
                          function == NativeFunction::ArrayFindLastIndex;
        bool return_index = function == NativeFunction::ArrayFindIndex ||
                            function == NativeFunction::ArrayFindLastIndex;
        return array_operations::find_via_predicate(context, object, count, callback.value(),
                                                    this_arg.value(), descending, return_index,
                                                    span);
    }
    if (function >= NativeFunction::ArrayForEach)
        return iterate(context, function, object, count, args, span);
    if (function == NativeFunction::ArrayPush) {
        if (static_cast<double>(args.len().to_primitive()) > 9007199254740991.0 - count)
            return Ok(context.type_error("array-like length exceeds maximum safe integer"_str));
        for (const auto &value : args) {
            rstd_try(context.tick(span));
            auto written = rstd_try(context.set(object, number::to_string(count), value, span));
            if (written.abrupt())
                return Ok(rstd::move(written));
            ++count;
        }
        auto written =
            rstd_try(context.set(object, text("length"_str), Value::Number(count), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
        return normal(Value::Number(count));
    }
    if (function == NativeFunction::ArrayPop) {
        Value result;
        if (count > 0) {
            --count;
            auto key = number::to_string(count);
            auto read = rstd_try(context.get(object, key, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            result = *read.value();
            auto removed = rstd_try(context.remove(object, key, span));
            if (removed.abrupt())
                return Ok(rstd::move(removed));
        }
        auto written =
            rstd_try(context.set(object, text("length"_str), Value::Number(count), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
        return normal(result);
    }
    auto kind = function == NativeFunction::ArrayIncludes ? array_operations::SearchKind::Includes
                : function == NativeFunction::ArrayLastIndexOf
                    ? array_operations::SearchKind::LastIndexOf
                    : array_operations::SearchKind::IndexOf;
    return array_operations::search_indexed(context, object, count, callback.value(),
                                            this_arg.value(), args.len() > usize(1), kind, span);
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    auto unscopables = context.heap().make_object().unwrap();
    const ref<str> names[] = {
        "at"_str,         "copyWithin"_str, "entries"_str,   "fill"_str,
        "find"_str,       "findIndex"_str,  "findLast"_str,  "findLastIndex"_str,
        "flat"_str,       "flatMap"_str,    "includes"_str,  "keys"_str,
        "toReversed"_str, "toSorted"_str,   "toSpliced"_str, "values"_str};
    for (auto name : names)
        data(context.heap(), unscopables.value().as_Object().id, name, Value::Boolean(true), true);
    (void)context.heap()
        .define_data_property(prototype, {JsSymbol::well_known(WellKnownSymbol::Unscopables),
                                          unscopables.value(), false, false, true})
        .unwrap();
    method(context, prototype, NativeFunction::ArrayPush, "push"_str, 1);
    method(context, prototype, NativeFunction::ArrayPop, "pop"_str, 0);
    method(context, prototype, NativeFunction::ArrayIndexOf, "indexOf"_str, 1);
    method(context, prototype, NativeFunction::ArrayLastIndexOf, "lastIndexOf"_str, 1);
    method(context, prototype, NativeFunction::ArrayIncludes, "includes"_str, 1);
    method(context, prototype, NativeFunction::ArrayForEach, "forEach"_str, 1);
    method(context, prototype, NativeFunction::ArrayEvery, "every"_str, 1);
    method(context, prototype, NativeFunction::ArraySome, "some"_str, 1);
    method(context, prototype, NativeFunction::ArrayFind, "find"_str, 1);
    method(context, prototype, NativeFunction::ArrayFindIndex, "findIndex"_str, 1);
    method(context, prototype, NativeFunction::ArrayFindLast, "findLast"_str, 1);
    method(context, prototype, NativeFunction::ArrayFindLastIndex, "findLastIndex"_str, 1);
    method(context, prototype, NativeFunction::ArrayReduce, "reduce"_str, 1);
    method(context, prototype, NativeFunction::ArrayReduceRight, "reduceRight"_str, 1);
}
} // namespace vecjs::builtins::array
