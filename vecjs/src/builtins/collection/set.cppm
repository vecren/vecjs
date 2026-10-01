module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:builtins.collection.set;
import :builtins.common;
import :core.array.iterator.core;
import :core.value.number;
import rstd;
import :execution.object.list;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::set_operations {
struct Record {
    Root object;
    double size;
    Root has;
    Root keys;
};
class Acquisition {
    RSTD_ENUM(Acquisition, (Record, (Record value;)), (Abrupt, (Completion value;)))
};
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::SetDifference && function <= NativeFunction::SetIsSupersetOf;
}
template <class Context>
auto get_record(Context &context, Value value, Span span) -> Result<Acquisition, Diagnostic> {
    if (!value.is_Object())
        return Ok(
            Acquisition::Abrupt(context.type_error("set-like argument is not an object"_str)));
    auto object = context.heap().root(value).unwrap();
    auto raw = rstd_try(context.get(value, text("size"_str), span));
    if (raw.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(raw)));
    auto size = rstd_try(coercion::to_number(context, *raw.value(), span));
    if (size.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(size)));
    double numeric = size.value()->as_Number().value;
    if (f64(numeric).is_nan())
        return Ok(Acquisition::Abrupt(context.type_error("set-like size is NaN"_str)));
    numeric = number::to_integer(numeric);
    if (numeric < 0)
        return Ok(Acquisition::Abrupt(context.range_error("set-like size is negative"_str)));
    auto has = rstd_try(context.get(value, text("has"_str), span));
    if (has.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(has)));
    if (!context.is_callable(*has.value()))
        return Ok(Acquisition::Abrupt(context.type_error("set-like has is not callable"_str)));
    auto retained_has = context.heap().root(*has.value()).unwrap();
    auto keys = rstd_try(context.get(value, text("keys"_str), span));
    if (keys.abrupt())
        return Ok(Acquisition::Abrupt(rstd::move(keys)));
    if (!context.is_callable(*keys.value()))
        return Ok(Acquisition::Abrupt(context.type_error("set-like keys is not callable"_str)));
    return Ok(Acquisition::Record(Record{rstd::move(object), numeric, rstd::move(retained_has),
                                         context.heap().root(*keys.value()).unwrap()}));
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, Value other, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (!heap.is_set(receiver).unwrap())
        return Ok(context.type_error("incompatible Set receiver"_str));
    auto source = heap.root(receiver).unwrap();
    auto acquired = rstd_try(get_record(context, other, span));
    if (acquired.is_Abrupt())
        return Ok(rstd::move(acquired.as_Abrupt().value));
    auto &record = acquired.as_Record().value;
    auto id = receiver.as_Object().id;
    double size = static_cast<double>(heap.set_size(id).unwrap().to_primitive());
    bool subset = function == NativeFunction::SetIsSubsetOf;
    bool superset = function == NativeFunction::SetIsSupersetOf;
    bool disjoint = function == NativeFunction::SetIsDisjointFrom;
    bool predicate = subset || superset || disjoint;
    bool difference = function == NativeFunction::SetDifference;
    bool intersection = function == NativeFunction::SetIntersection;
    bool union_ = function == NativeFunction::SetUnion;
    if ((subset && size > record.size) || (superset && size < record.size))
        return normal(Value::Boolean(false));
    Option<Root> result;
    if (difference)
        result = Some(heap.make_set_copy(id, context.intrinsics().set_prototype).unwrap());
    else if (intersection)
        result = Some(heap.make_set(Some(context.intrinsics().set_prototype)).unwrap());
    bool use_has = subset || ((difference || intersection || disjoint) && size <= record.size);
    if (use_has) {
        auto scanned = difference ? result->value().as_Object().id : id;
        usize position;
        for (;;) {
            rstd_try(context.tick(span));
            auto next = heap.set_next(scanned, position).unwrap();
            if (next.is_none())
                return predicate ? normal(Value::Boolean(true)) : normal(result->value());
            auto value = heap.root(*next).unwrap();
            Vec<Value> arguments;
            arguments.push(value.value());
            auto tested = rstd_try(context.call(record.has.value(), record.object.value(),
                                                arguments.as_slice(), span));
            if (tested.abrupt())
                return Ok(rstd::move(tested));
            bool present = tested.value()->to_boolean();
            if ((disjoint && present) || (subset && !present))
                return normal(Value::Boolean(false));
            if (difference && present)
                (void)heap.set_delete(result->value().as_Object().id, value.value()).unwrap();
            else if (intersection && present)
                heap.set_add(result->value().as_Object().id, value.value()).unwrap();
        }
    }
    auto iterator =
        rstd_try(iteration::from_method(context, record.object.value(), record.keys.value(), span));
    if (iterator.is_Abrupt())
        return Ok(rstd::move(iterator.as_Abrupt().completion));
    auto &keys = iterator.as_Iterator().record;
    if (!predicate && !difference && !intersection)
        result = Some(heap.make_set_copy(id, context.intrinsics().set_prototype).unwrap());
    for (;;) {
        rstd_try(context.tick(span));
        auto next = rstd_try(iteration::step_value(context, keys, span));
        if (next.abrupt())
            return Ok(rstd::move(next));
        if (next.value().is_none())
            return predicate ? normal(Value::Boolean(true)) : normal(result->value());
        auto value = heap.root(*next.value()).unwrap();
        bool present = heap.set_has(id, value.value()).unwrap();
        if ((disjoint && present) || (superset && !present)) {
            auto closed = rstd_try(iteration::close(context, keys, Completion::normal(), span));
            if (closed.abrupt())
                return Ok(rstd::move(closed));
            return normal(Value::Boolean(false));
        }
        if (predicate)
            continue;
        auto target = result->value().as_Object().id;
        if (difference)
            (void)heap.set_delete(target, value.value()).unwrap();
        else if (intersection) {
            if (present)
                heap.set_add(target, value.value()).unwrap();
        } else if (union_ || !present)
            heap.set_add(target, value.value()).unwrap();
        else
            (void)heap.set_delete(target, value.value()).unwrap();
    }
}
template <class Context> void initialize(Context &context, ObjectId prototype) {
    method(context, prototype, NativeFunction::SetDifference, "difference"_str, 1);
    method(context, prototype, NativeFunction::SetIntersection, "intersection"_str, 1);
    method(context, prototype, NativeFunction::SetUnion, "union"_str, 1);
    method(context, prototype, NativeFunction::SetSymmetricDifference, "symmetricDifference"_str,
           1);
    method(context, prototype, NativeFunction::SetIsDisjointFrom, "isDisjointFrom"_str, 1);
    method(context, prototype, NativeFunction::SetIsSubsetOf, "isSubsetOf"_str, 1);
    method(context, prototype, NativeFunction::SetIsSupersetOf, "isSupersetOf"_str, 1);
}
} // namespace vecjs::builtins::set_operations
export namespace vecjs::builtins::set {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::Set && function <= NativeFunction::SetIsSupersetOf;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    if (set_operations::handles(function))
        return set_operations::invoke(context, function, receiver, argument(args, 0), span);
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto first = argument(args, 0);
    if (function == NativeFunction::SetSpecies)
        return normal(receiver);
    if (function == NativeFunction::Set) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("Set requires new"_str));
        auto iterable = heap.root(first).unwrap();
        auto parent = rstd_try(
            prototype_from_constructor(context, new_target, PrototypeIntrinsic::Set, span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        auto set = heap.make_set(Some(ObjectId(parent.value()->as_Object().id))).unwrap();
        if (first.is_Null() || first.is_Undefined())
            return normal(set.value());
        auto adder = rstd_try(context.get(set.value(), text("add"_str), span));
        if (adder.abrupt())
            return Ok(rstd::move(adder));
        if (!context.is_callable(*adder.value()))
            return Ok(context.type_error("Set adder is not callable"_str));
        auto callable = heap.root(*adder.value()).unwrap();
        auto acquired = rstd_try(iteration::get(context, iterable.value(), span));
        if (acquired.is_Abrupt())
            return Ok(rstd::move(acquired.as_Abrupt().completion));
        auto record = rstd::move(acquired.as_Iterator().record);
        for (;;) {
            rstd_try(context.tick(span));
            auto next = rstd_try(iteration::step_value(context, record, span));
            if (next.abrupt())
                return Ok(rstd::move(next));
            if (next.value().is_none())
                return normal(set.value());
            auto current = heap.root(*next.value()).unwrap();
            Vec<Value> arguments;
            arguments.push(current.value());
            auto called =
                rstd_try(context.call(callable.value(), set.value(), arguments.as_slice(), span));
            if (called.abrupt())
                return iteration::close(context, record, rstd::move(called), span);
        }
    }
    if (function == NativeFunction::SetIteratorNext) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible Set iterator receiver"_str));
        auto resumed = heap.set_iterator_next(receiver.as_Object().id);
        if (resumed.is_err())
            return Ok(context.type_error("incompatible Set iterator receiver"_str));
        auto result = resumed.unwrap();
        if (result.value.is_none())
            return Ok(iteration::result(heap, intrinsics.object_prototype, Value{}, true));
        auto value = heap.root(*result.value).unwrap();
        if (result.kind == SetIterationKind::Entries) {
            Vec<Value> values;
            values.push(value.value());
            values.push(value.value());
            auto array = rstd_try(array_from_list(context, values.as_slice(), span));
            return Ok(iteration::result(heap, intrinsics.object_prototype, array.value(), false));
        }
        return Ok(iteration::result(heap, intrinsics.object_prototype, value.value(), false));
    }
    if (!heap.is_set(receiver).unwrap())
        return Ok(context.type_error("incompatible Set receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    auto id = receiver.as_Object().id;
    switch (function) {
    case NativeFunction::SetClear:
        heap.set_clear(id).unwrap();
        return normal(Value{});
    case NativeFunction::SetDelete:
        return normal(Value::Boolean(heap.set_delete(id, first).unwrap()));
    case NativeFunction::SetHas:
        return normal(Value::Boolean(heap.set_has(id, first).unwrap()));
    case NativeFunction::SetAdd:
        heap.set_add(id, first).unwrap();
        return normal(receiver);
    case NativeFunction::SetSize:
        return normal(
            Value::Number(static_cast<double>(heap.set_size(id).unwrap().to_primitive())));
    case NativeFunction::SetValues:
    case NativeFunction::SetEntries:
        return normal(heap.make_set_iterator(id,
                                             function == NativeFunction::SetValues
                                                 ? SetIterationKind::Values
                                                 : SetIterationKind::Entries,
                                             intrinsics.set_iterator_prototype)
                          .unwrap()
                          .value());
    case NativeFunction::SetForEach: {
        if (!context.is_callable(first))
            return Ok(context.type_error("Set callback is not callable"_str));
        auto callable = heap.root(first).unwrap();
        auto this_arg = heap.root(argument(args, 1)).unwrap();
        usize position;
        for (;;) {
            rstd_try(context.tick(span));
            auto next = heap.set_next(id, position).unwrap();
            if (next.is_none())
                return normal(Value{});
            auto value = heap.root(*next).unwrap();
            Vec<Value> arguments;
            arguments.push(value.value());
            arguments.push(value.value());
            arguments.push(Value(receiver));
            auto called = rstd_try(
                context.call(callable.value(), this_arg.value(), arguments.as_slice(), span));
            if (called.abrupt())
                return Ok(rstd::move(called));
        }
    }
    default:
        rstd::panic("unhandled Set function");
    }
}
template <class Context> void initialize(Context &context, ObjectId constructor) {
    auto &heap = context.heap();
    auto intrinsics = context.intrinsics();
    auto prototype = intrinsics.set_prototype;
    set_operations::initialize(context, prototype);
    method(context, prototype, NativeFunction::SetClear, "clear"_str, 0);
    method(context, prototype, NativeFunction::SetDelete, "delete"_str, 1);
    method(context, prototype, NativeFunction::SetHas, "has"_str, 1);
    method(context, prototype, NativeFunction::SetAdd, "add"_str, 1);
    method(context, prototype, NativeFunction::SetForEach, "forEach"_str, 1);
    method(context, prototype, NativeFunction::SetEntries, "entries"_str, 0);
    auto values = context.make_function(NativeFunction::SetValues, "values"_str, 0);
    data(heap, prototype, "values"_str, values.value());
    data(heap, prototype, "keys"_str, values.value());
    (void)heap
        .define_data_property(prototype, {context.symbols().well_known(WellKnownSymbol::Iterator),
                                          values.value(), true, false, true})
        .unwrap();
    auto size = context.make_function(NativeFunction::SetSize, "get size"_str, 0);
    (void)heap
        .define_accessor_property(prototype, {text("size"_str), size.value(), Value{}, false, true})
        .unwrap();
    auto species = context.make_function(NativeFunction::SetSpecies, "get [Symbol.species]"_str, 0);
    (void)heap
        .define_accessor_property(constructor,
                                  {context.symbols().well_known(WellKnownSymbol::Species),
                                   species.value(), Value{}, false, true})
        .unwrap();
    auto tag = context.symbols().well_known(WellKnownSymbol::ToStringTag);
    (void)heap
        .define_data_property(prototype, {tag, Value::String(text("Set"_str)), false, false, true})
        .unwrap();
    (void)heap
        .define_data_property(intrinsics.set_iterator_prototype,
                              {tag, Value::String(text("Set Iterator"_str)), false, false, true})
        .unwrap();
    method(context, intrinsics.set_iterator_prototype, NativeFunction::SetIteratorNext, "next"_str,
           0);
}
} // namespace vecjs::builtins::set
