module;
#include <rstd/macro.hpp>
export module vecjs:builtins.collection.weak;
import :builtins.common;
import :builtins.collection.upsert;
import :core.array.iterator.core;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
export namespace vecjs::builtins::weak_collection {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::WeakMap && function <= NativeFunction::WeakSetHas;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto first = argument(args, 0);
    bool map = function <= NativeFunction::WeakMapSet;
    if (function == NativeFunction::WeakMap || function == NativeFunction::WeakSet) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("weak collection requires new"_str));
        auto iterable = heap.root(first).unwrap();
        auto parent = rstd_try(prototype_from_constructor(
            context, new_target, map ? PrototypeIntrinsic::WeakMap : PrototypeIntrinsic::WeakSet,
            span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        auto prototype = Some(ObjectId(parent.value()->as_Object().id));
        auto target =
            (map ? heap.make_weak_map(prototype) : heap.make_weak_set(prototype)).unwrap();
        if (first.is_Null() || first.is_Undefined())
            return normal(target.value());
        auto adder = rstd_try(context.get(target.value(), text(map ? "set"_str : "add"_str), span));
        if (adder.abrupt())
            return Ok(rstd::move(adder));
        if (!context.is_callable(*adder.value()))
            return Ok(context.type_error("weak collection adder is not callable"_str));
        auto callable = heap.root(*adder.value()).unwrap();
        if (map)
            return iteration::add_entries_from_iterable(
                context, target.value(), iterable.value(),
                [&](Value receiver, Value key, Value value) -> Result<Completion, Diagnostic> {
                    Vec<Value> arguments;
                    arguments.push(rstd::move(key));
                    arguments.push(rstd::move(value));
                    return context.call(callable.value(), receiver, arguments.as_slice(), span);
                },
                span);
        auto acquired = rstd_try(iteration::get(context, iterable.value(), span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto &iterator = acquired.as_Iterator().record;
        for (;;) {
            rstd_try(context.tick(span));
            auto next = rstd_try(iteration::step_value(context, iterator, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                return normal(target.value());
            auto value = heap.root(*next.value()).unwrap();
            Vec<Value> arguments;
            arguments.push(value.value());
            auto added = rstd_try(
                context.call(callable.value(), target.value(), arguments.as_slice(), span));
            if (added.abrupt())
                return iteration::close(context, iterator, rstd::move(added), span);
        }
    }
    if (!(map ? heap.is_weak_map(receiver) : heap.is_weak_set(receiver)).unwrap())
        return Ok(context.type_error("incompatible weak collection receiver"_str));
    auto id = receiver.as_Object().id;
    if (function == NativeFunction::WeakMapGetOrInsert ||
        function == NativeFunction::WeakMapGetOrInsertComputed)
        return get_or_insert(context, function, receiver, first, argument(args, 1), span);
    if (function == NativeFunction::WeakMapSet || function == NativeFunction::WeakSetAdd) {
        if (!can_be_held_weakly(first))
            return Ok(context.type_error("invalid weak collection key"_str));
        if (map)
            heap.weak_map_set(id, first, argument(args, 1)).unwrap();
        else
            heap.weak_set_add(id, first).unwrap();
        return normal(receiver);
    }
    if (function == NativeFunction::WeakMapDelete || function == NativeFunction::WeakSetDelete)
        return normal(Value::Boolean(
            (map ? heap.weak_map_delete(id, first) : heap.weak_set_delete(id, first)).unwrap()));
    if (!map)
        return normal(Value::Boolean(heap.weak_set_has(id, first).unwrap()));
    auto result = heap.weak_map_get(id, first).unwrap();
    if (function == NativeFunction::WeakMapGet)
        return normal(result.is_some() ? *result : Value{});
    return normal(Value::Boolean(result.is_some()));
}
template <class Context> void initialize(Context &context) {
    auto intrinsics = context.intrinsics();
    auto map = intrinsics.weak_map_prototype;
    auto set = intrinsics.weak_set_prototype;
    method(context, map, NativeFunction::WeakMapDelete, "delete"_str, 1);
    method(context, map, NativeFunction::WeakMapGet, "get"_str, 1);
    method(context, map, NativeFunction::WeakMapGetOrInsert, "getOrInsert"_str, 2);
    method(context, map, NativeFunction::WeakMapGetOrInsertComputed, "getOrInsertComputed"_str, 2);
    method(context, map, NativeFunction::WeakMapHas, "has"_str, 1);
    method(context, map, NativeFunction::WeakMapSet, "set"_str, 2);
    method(context, set, NativeFunction::WeakSetAdd, "add"_str, 1);
    method(context, set, NativeFunction::WeakSetDelete, "delete"_str, 1);
    method(context, set, NativeFunction::WeakSetHas, "has"_str, 1);
    auto tag = context.symbols().well_known(WellKnownSymbol::ToStringTag);
    (void)context.heap()
        .define_data_property(map, {tag, Value::String(text("WeakMap"_str)), false, false, true})
        .unwrap();
    (void)context.heap()
        .define_data_property(set, {tag, Value::String(text("WeakSet"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::weak_collection
