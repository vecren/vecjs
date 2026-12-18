module;
#include <rstd/macro.hpp>

export module vecjs:builtins.collection.map;
import :builtins.common;
import :builtins.collection.upsert;
import :execution.object.list;
import :core.array.iterator.core;
import :core.collection.grouping;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::map {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::Map && function <= NativeFunction::MapIteratorNext;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto first = argument(args, 0);
    if (function == NativeFunction::MapSpecies)
        return normal(receiver);
    if (function == NativeFunction::Map) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("Map requires new"_str));
        auto iterable = heap.root(first).unwrap();
        auto parent = rstd_try(
            prototype_from_constructor(context, new_target, PrototypeIntrinsic::Map, span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        auto map = heap.make_map(Some(ObjectId(parent.value()->as_Object().id))).unwrap();
        if (first.is_Null() || first.is_Undefined())
            return normal(map.value());
        auto adder = rstd_try(context.get(map.value(), text("set"_str), span));
        if (adder.abrupt())
            return Ok(rstd::move(adder));
        if (!context.is_callable(*adder.value()))
            return Ok(context.type_error("Map adder is not callable"_str));
        auto callable = heap.root(*adder.value()).unwrap();
        return iteration::add_entries_from_iterable(
            context, map.value(), iterable.value(),
            [&](Value target, Value key, Value value) -> Result<Completion, Diagnostic> {
                Vec<Value> arguments;
                arguments.push(rstd::move(key));
                arguments.push(rstd::move(value));
                return context.call(callable.value(), target, arguments.as_slice(), span);
            },
            span);
    }
    if (function == NativeFunction::MapGroupBy) {
        auto grouped = rstd_try(grouping::group_by(context, first, argument(args, 1),
                                                   grouping::KeyCoercion::Collection, span));
        if (grouped.is_Abrupt())
            return Ok(rstd::move(grouped.as_Abrupt().completion));
        auto result = heap.make_map(Some(intrinsics.map_prototype)).unwrap();
        for (const auto &group : grouped.as_Groups().values) {
            Vec<Value> values;
            for (const auto &element : group.elements)
                values.push(element.value());
            auto array = rstd_try(array_from_list(context, values.as_slice(), span));
            heap.map_set(result.value().as_Object().id, group.key.value(), array.value()).unwrap();
        }
        return normal(result.value());
    }
    if (function == NativeFunction::MapIteratorNext) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible Map iterator receiver"_str));
        auto resumed = heap.map_iterator_next(receiver.as_Object().id);
        if (resumed.is_err())
            return Ok(context.type_error("incompatible Map iterator receiver"_str));
        auto result = resumed.unwrap();
        if (result.entry.is_none())
            return Ok(iteration::result(heap, intrinsics.object_prototype, Value{}, true));
        auto key = heap.root(result.entry->key).unwrap();
        auto value = heap.root(result.entry->value).unwrap();
        if (result.kind == MapIterationKind::Entries) {
            Vec<Value> values;
            values.push(key.value());
            values.push(value.value());
            auto array = rstd_try(array_from_list(context, values.as_slice(), span));
            return Ok(iteration::result(heap, intrinsics.object_prototype, array.value(), false));
        }
        return Ok(iteration::result(
            heap, intrinsics.object_prototype,
            result.kind == MapIterationKind::Keys ? key.value() : value.value(), false));
    }
    if (!heap.is_map(receiver).unwrap())
        return Ok(context.type_error("incompatible Map receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    auto id = receiver.as_Object().id;
    switch (function) {
    case NativeFunction::MapClear:
        heap.map_clear(id).unwrap();
        return normal(Value{});
    case NativeFunction::MapDelete:
        return normal(Value::Boolean(heap.map_delete(id, first).unwrap()));
    case NativeFunction::MapGet: {
        auto value = heap.map_get(id, first).unwrap();
        return normal(value.is_some() ? *value : Value{});
    }
    case NativeFunction::MapGetOrInsert:
    case NativeFunction::MapGetOrInsertComputed:
        return get_or_insert(context, function, receiver, first, argument(args, 1), span);
    case NativeFunction::MapHas:
        return normal(Value::Boolean(heap.map_get(id, first).unwrap().is_some()));
    case NativeFunction::MapSet:
        heap.map_set(id, first, argument(args, 1)).unwrap();
        return normal(receiver);
    case NativeFunction::MapSize:
        return normal(
            Value::Number(static_cast<double>(heap.map_size(id).unwrap().to_primitive())));
    case NativeFunction::MapKeys:
    case NativeFunction::MapValues:
    case NativeFunction::MapEntries:
        return normal(heap.make_map_iterator(
                              id,
                              function == NativeFunction::MapKeys     ? MapIterationKind::Keys
                              : function == NativeFunction::MapValues ? MapIterationKind::Values
                                                                      : MapIterationKind::Entries,
                              intrinsics.map_iterator_prototype)
                          .unwrap()
                          .value());
    case NativeFunction::MapForEach: {
        if (!context.is_callable(first))
            return Ok(context.type_error("Map callback is not callable"_str));
        auto callable = heap.root(first).unwrap();
        auto this_arg = heap.root(argument(args, 1)).unwrap();
        usize position;
        for (;;) {
            rstd_try(context.tick(span));
            auto entry = heap.map_next(id, position).unwrap();
            if (entry.is_none())
                return normal(Value{});
            auto key = heap.root(entry->key).unwrap();
            auto value = heap.root(entry->value).unwrap();
            Vec<Value> arguments;
            arguments.push(value.value());
            arguments.push(key.value());
            arguments.push(Value(receiver));
            auto called = rstd_try(
                context.call(callable.value(), this_arg.value(), arguments.as_slice(), span));
            if (called.abrupt())
                return Ok(rstd::move(called));
        }
    }
    default:
        rstd::panic("unhandled Map function");
    }
}
template <class Context> void initialize(Context &context, ObjectId constructor) {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto prototype = intrinsics.map_prototype;
    method(context, prototype, NativeFunction::MapClear, "clear"_str, 0);
    method(context, prototype, NativeFunction::MapDelete, "delete"_str, 1);
    method(context, prototype, NativeFunction::MapGet, "get"_str, 1);
    method(context, prototype, NativeFunction::MapGetOrInsert, "getOrInsert"_str, 2);
    method(context, prototype, NativeFunction::MapGetOrInsertComputed, "getOrInsertComputed"_str,
           2);
    method(context, prototype, NativeFunction::MapHas, "has"_str, 1);
    method(context, prototype, NativeFunction::MapSet, "set"_str, 2);
    method(context, prototype, NativeFunction::MapKeys, "keys"_str, 0);
    method(context, prototype, NativeFunction::MapValues, "values"_str, 0);
    method(context, prototype, NativeFunction::MapForEach, "forEach"_str, 1);
    method(context, constructor, NativeFunction::MapGroupBy, "groupBy"_str, 2);
    auto entries = context.make_function(NativeFunction::MapEntries, "entries"_str, 0);
    data(heap, prototype, "entries"_str, entries.value());
    (void)heap
        .define_data_property(prototype, {context.symbols().well_known(WellKnownSymbol::Iterator),
                                          entries.value(), true, false, true})
        .unwrap();
    auto size = context.make_function(NativeFunction::MapSize, "get size"_str, 0);
    (void)heap
        .define_accessor_property(prototype, {text("size"_str), size.value(), Value{}, false, true})
        .unwrap();
    auto species = context.make_function(NativeFunction::MapSpecies, "get [Symbol.species]"_str, 0);
    (void)heap
        .define_accessor_property(constructor,
                                  {context.symbols().well_known(WellKnownSymbol::Species),
                                   species.value(), Value{}, false, true})
        .unwrap();
    auto tag = context.symbols().well_known(WellKnownSymbol::ToStringTag);
    (void)heap
        .define_data_property(prototype, {tag, Value::String(text("Map"_str)), false, false, true})
        .unwrap();
    (void)heap
        .define_data_property(intrinsics.map_iterator_prototype,
                              {tag, Value::String(text("Map Iterator"_str)), false, false, true})
        .unwrap();
    method(context, intrinsics.map_iterator_prototype, NativeFunction::MapIteratorNext, "next"_str,
           0);
}
} // namespace vecjs::builtins::map
