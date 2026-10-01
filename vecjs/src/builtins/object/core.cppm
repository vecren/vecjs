module;
#include <rstd/macro.hpp>

export module vecjs:builtins.object.core;
import :execution.object.descriptor;
import :builtins.common;
import :core.value.number;
import :core.array.iterator.core;
import :core.collection.grouping;
import :execution.object.list;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::object {
inline auto handles(NativeFunction function) -> bool {
    return (function >= NativeFunction::ObjectSeal && function <= NativeFunction::ObjectGroupBy) ||
           function == NativeFunction::ObjectKeys || function == NativeFunction::OwnPropertyNames ||
           function == NativeFunction::OwnPropertySymbols;
}
template <class Context>
auto integrity(Context &context, NativeFunction function, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    bool testing =
        function == NativeFunction::ObjectIsSealed || function == NativeFunction::ObjectIsFrozen;
    bool frozen =
        function == NativeFunction::ObjectFreeze || function == NativeFunction::ObjectIsFrozen;
    if (!value.is_Object())
        return normal(testing ? Value::Boolean(true) : value);
    auto source = context.heap().root(value).unwrap();
    auto id = value.as_Object().id;
    if (testing) {
        auto extensible = rstd_try(context.is_extensible(value, span));
        if (extensible.abrupt())
            return Ok(rstd::move(extensible));
        if (extensible.value()->as_Boolean().value)
            return normal(Value::Boolean(false));
    } else {
        auto prevented = rstd_try(context.prevent_extensions(value, span));
        if (prevented.abrupt())
            return Ok(rstd::move(prevented));
        if (!prevented.value()->as_Boolean().value)
            return Ok(context.type_error("cannot prevent extensions"_str));
    }
    auto queried_keys = rstd_try(context.own_keys(value, span));
    if (queried_keys.is_Abrupt())
        return Ok(rstd::move(queried_keys.as_Abrupt().value));
    const auto &keys = queried_keys.as_Keys().values;
    for (const auto &key : keys) {
        rstd_try(context.tick(span));
        PropertyDescriptor descriptor;
        descriptor.configurable = Some(false);
        if (testing || frozen) {
            auto queried_property = rstd_try(context.own_property(value, key, span));
            if (queried_property.is_Abrupt())
                return Ok(rstd::move(queried_property.as_Abrupt().value));
            const auto &current = queried_property.as_Property().value;
            if (current.is_none())
                continue;
            if (testing) {
                if (current->configurable || (frozen && !current->accessor && current->writable))
                    return normal(Value::Boolean(false));
                continue;
            }
            if (!current->accessor)
                descriptor.writable = Some(false);
        }
        auto defined = rstd_try(define(context, id, key, descriptor, span));
        if (defined.abrupt())
            return Ok(rstd::move(defined));
    }
    return normal(testing ? Value::Boolean(true) : value);
}
template <class Context>
auto enumerate(Context &context, NativeFunction function, Value value, Span span)
    -> Result<Completion, Diagnostic> {
    auto object = rstd_try(context.to_object(value, span));
    if (object.abrupt())
        return Ok(rstd::move(object));
    auto &heap = context.heap();
    auto source = heap.root(*object.value()).unwrap();
    auto queried_keys = rstd_try(context.own_keys(source.value(), span));
    if (queried_keys.is_Abrupt())
        return Ok(rstd::move(queried_keys.as_Abrupt().value));
    const auto &keys = queried_keys.as_Keys().values;
    auto result = heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
    double index = 0;
    for (const auto &key : keys) {
        rstd_try(context.tick(span));
        if ((function == NativeFunction::OwnPropertySymbols) == key.is_string())
            continue;
        Value item = key.value();
        if (function != NativeFunction::OwnPropertySymbols &&
            function != NativeFunction::OwnPropertyNames) {
            auto queried_property = rstd_try(context.own_property(source.value(), key, span));
            if (queried_property.is_Abrupt())
                return Ok(rstd::move(queried_property.as_Abrupt().value));
            const auto &property = queried_property.as_Property().value;
            if (property.is_none() || !property->enumerable)
                continue;
            if (function != NativeFunction::ObjectKeys) {
                auto read = rstd_try(context.get(source.value(), key, span));
                if (read.abrupt())
                    return Ok(rstd::move(read));
                auto current = heap.root(*read.value()).unwrap();
                if (function == NativeFunction::ObjectEntries) {
                    auto entry =
                        heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
                    data(heap, entry.value().as_Object().id, "0"_str, key.value(), true);
                    data(heap, entry.value().as_Object().id, "1"_str, current.value(), true);
                    item = entry.value();
                } else {
                    item = current.value();
                }
            }
        }
        (void)heap
            .define_data_property(result.value().as_Object().id, {number::to_string(index++), item})
            .unwrap();
    }
    return normal(result.value());
}
template <class Context>
auto assign(Context &context, slice<Value> args, Span span) -> Result<Completion, Diagnostic> {
    auto object = rstd_try(context.to_object(argument(args, 0), span));
    if (object.abrupt())
        return Ok(rstd::move(object));
    auto &heap = context.heap();
    auto target = heap.root(*object.value()).unwrap();
    Vec<Root> arguments;
    for (const auto &arg : args)
        arguments.push(heap.root(arg).unwrap());
    for (usize index(1); index < args.len(); ++index) {
        auto value = args[index];
        if (value.is_Null() || value.is_Undefined())
            continue;
        auto boxed = rstd_try(context.to_object(value, span));
        if (boxed.abrupt())
            return Ok(rstd::move(boxed));
        auto source = heap.root(*boxed.value()).unwrap();
        auto queried_keys = rstd_try(context.own_keys(source.value(), span));
        if (queried_keys.is_Abrupt())
            return Ok(rstd::move(queried_keys.as_Abrupt().value));
        const auto &keys = queried_keys.as_Keys().values;
        for (const auto &key : keys) {
            rstd_try(context.tick(span));
            auto queried_property = rstd_try(context.own_property(source.value(), key, span));
            if (queried_property.is_Abrupt())
                return Ok(rstd::move(queried_property.as_Abrupt().value));
            const auto &property = queried_property.as_Property().value;
            if (property.is_none() || !property->enumerable)
                continue;
            auto read = rstd_try(context.get(source.value(), key, span));
            if (read.abrupt())
                return Ok(rstd::move(read));
            auto current = heap.root(*read.value()).unwrap();
            auto written = rstd_try(context.set(target.value(), key, current.value(), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
        }
    }
    return normal(target.value());
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    auto value = argument(args, 0);
    if (function >= NativeFunction::ObjectSeal && function <= NativeFunction::ObjectIsFrozen)
        return integrity(context, function, value, span);
    if (function == NativeFunction::ObjectGroupBy) {
        auto grouped = rstd_try(grouping::group_by(context, value, argument(args, 1),
                                                   grouping::KeyCoercion::Property, span));
        if (grouped.is_Abrupt())
            return Ok(rstd::move(grouped.as_Abrupt().completion));
        auto result = context.heap().make_object().unwrap();
        for (const auto &group : grouped.as_Groups().values) {
            Vec<Value> values;
            for (const auto &element : group.elements)
                values.push(element.value());
            auto array = rstd_try(array_from_list(context, values.as_slice(), span));
            (void)context.heap()
                .define_data_property(result.value().as_Object().id,
                                      {PropertyKey::from_value(group.key.value()), array.value()})
                .unwrap();
        }
        return normal(result.value());
    }
    if (function == NativeFunction::ObjectFromEntries) {
        if (value.is_Null() || value.is_Undefined())
            return Ok(context.type_error("entries are null or undefined"_str));
        auto target =
            context.heap().make_object(Some(context.intrinsics().object_prototype)).unwrap();
        return iteration::add_entries_from_iterable(
            context, target.value(), value,
            [&](Value object, Value key, Value entry_value) -> Result<Completion, Diagnostic> {
                auto converted = rstd_try(coercion::to_property_key(context, key, span));
                if (converted.abrupt())
                    return Ok(rstd::move(converted));
                (void)context.heap()
                    .define_data_property(
                        object.as_Object().id,
                        {PropertyKey::from_value(*converted.value()), entry_value})
                    .unwrap();
                return normal(Value{});
            },
            span);
    }
    if (function == NativeFunction::ObjectAssign)
        return assign(context, args, span);
    if (function != NativeFunction::ObjectHasOwn &&
        function != NativeFunction::ObjectGetOwnPropertyDescriptors)
        return enumerate(context, function, value, span);
    auto object = rstd_try(context.to_object(value, span));
    if (object.abrupt())
        return Ok(rstd::move(object));
    auto &heap = context.heap();
    auto source = heap.root(*object.value()).unwrap();
    if (function == NativeFunction::ObjectHasOwn) {
        auto key = rstd_try(coercion::to_property_key(context, argument(args, 1), span));
        if (key.abrupt())
            return Ok(rstd::move(key));
        auto property = rstd_try(
            context.own_property(source.value(), PropertyKey::from_value(*key.value()), span));
        if (property.is_Abrupt())
            return Ok(rstd::move(property.as_Abrupt().value));
        return normal(Value::Boolean(property.as_Property().value.is_some()));
    }
    auto queried_keys = rstd_try(context.own_keys(source.value(), span));
    if (queried_keys.is_Abrupt())
        return Ok(rstd::move(queried_keys.as_Abrupt().value));
    const auto &keys = queried_keys.as_Keys().values;
    auto result = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    for (const auto &key : keys) {
        rstd_try(context.tick(span));
        auto queried_property = rstd_try(context.own_property(source.value(), key, span));
        if (queried_property.is_Abrupt())
            return Ok(rstd::move(queried_property.as_Abrupt().value));
        const auto &property = queried_property.as_Property().value;
        if (property.is_none())
            continue;
        auto converted = rstd_try(from_descriptor(context, property));
        (void)heap.define_data_property(result.value().as_Object().id, {key, *converted.value()})
            .unwrap();
    }
    return normal(result.value());
}
template <class Context> void initialize(Context &context, ObjectId constructor) {
    method(context, constructor, NativeFunction::ObjectGroupBy, "groupBy"_str, 2);
    method(context, constructor, NativeFunction::ObjectFromEntries, "fromEntries"_str, 1);
    method(context, constructor, NativeFunction::ObjectAssign, "assign"_str, 2);
    method(context, constructor, NativeFunction::ObjectValues, "values"_str, 1);
    method(context, constructor, NativeFunction::ObjectEntries, "entries"_str, 1);
    method(context, constructor, NativeFunction::ObjectGetOwnPropertyDescriptors,
           "getOwnPropertyDescriptors"_str, 1);
    method(context, constructor, NativeFunction::ObjectHasOwn, "hasOwn"_str, 2);
    method(context, constructor, NativeFunction::ObjectSeal, "seal"_str, 1);
    method(context, constructor, NativeFunction::ObjectFreeze, "freeze"_str, 1);
    method(context, constructor, NativeFunction::ObjectIsSealed, "isSealed"_str, 1);
    method(context, constructor, NativeFunction::ObjectIsFrozen, "isFrozen"_str, 1);
}
} // namespace vecjs::builtins::object
