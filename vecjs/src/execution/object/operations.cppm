module;
#include <rstd/macro.hpp>

export module vecjs:execution.object.operations;
export import :core.heap.core;
export import :execution.completion;
export import :parse.source;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::object_operations {
template <class Context>
auto copy_data_properties(Context &context, ObjectId target, Value source,
                          slice<PropertyKey> excluded, Span span)
    -> Result<Completion, Diagnostic> {
    if (source.is_Null() || source.is_Undefined())
        return Ok(Completion::normal());
    auto target_root = context.heap().root(Value::Object(target)).unwrap();
    auto source_root = context.heap().root(source).unwrap();
    auto object = rstd_try(context.to_object(source_root.value(), span));
    if (object.abrupt())
        return Ok(rstd::move(object));
    auto from = context.heap().root(*object.value()).unwrap();
    auto queried_keys = rstd_try(context.own_keys(from.value(), span));
    if (queried_keys.is_Abrupt())
        return Ok(rstd::move(queried_keys.as_Abrupt().value));
    const auto &keys = queried_keys.as_Keys().values;
    for (const auto &key : keys) {
        rstd_try(context.tick(span));
        bool skip = false;
        for (const auto &item : excluded) {
            rstd_try(context.tick(span));
            if (item == key) {
                skip = true;
                break;
            }
        }
        if (skip)
            continue;
        auto queried_property = rstd_try(context.own_property(from.value(), key, span));
        if (queried_property.is_Abrupt())
            return Ok(rstd::move(queried_property.as_Abrupt().value));
        const auto &descriptor = queried_property.as_Property().value;
        if (descriptor.is_none() || !descriptor->enumerable)
            continue;
        auto value = rstd_try(context.get(from.value(), key, span));
        if (value.abrupt())
            return Ok(rstd::move(value));
        auto value_root = context.heap().root(*value.value()).unwrap();
        PropertyDescriptor data;
        data.value = Some(value_root.value());
        data.writable = Some(true);
        data.enumerable = Some(true);
        data.configurable = Some(true);
        auto defined = rstd_try(context.define(target, key, data, span));
        if (defined.abrupt())
            return Ok(rstd::move(defined));
        if (!defined.value()->as_Boolean().value)
            return Ok(context.type_error("cannot copy data property"_str));
    }
    return Ok(Completion::normal());
}
} // namespace vecjs::object_operations
