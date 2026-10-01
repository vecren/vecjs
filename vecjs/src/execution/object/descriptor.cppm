module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.object.descriptor;
import :core.heap.core;
import :execution.completion;
import :parse.source;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins {
class DescriptorResult {
    RSTD_ENUM(DescriptorResult, (Descriptor, (PropertyDescriptor value; Vec<Root> roots;)),
              (Abrupt, (Completion value;)))
};
template <class Context>
auto descriptor(Context &context, Value value, Span span) -> Result<DescriptorResult, Diagnostic> {
    if (!value.is_Object())
        return Ok(DescriptorResult::Abrupt(
            context.type_error("property descriptor is not an object"_str)));
    auto source = context.heap().root(value).unwrap();
    Vec<Root> roots;
    PropertyDescriptor result;
    const ref<str> fields[] = {"enumerable"_str, "configurable"_str, "value"_str,
                               "writable"_str,   "get"_str,          "set"_str};
    for (unsigned index = 0; index < 6; ++index) {
        auto key = JsString::from_utf8(fields[index]);
        auto present = rstd_try(context.has(source.value(), key, span));
        if (present.abrupt())
            return Ok(DescriptorResult::Abrupt(rstd::move(present)));
        if (!present.value()->as_Boolean().value)
            continue;
        auto read = rstd_try(context.get(value, key, span));
        if (read.abrupt())
            return Ok(DescriptorResult::Abrupt(rstd::move(read)));
        const auto &field = *read.value();
        roots.push(context.heap().root(field).unwrap());
        switch (index) {
        case 0:
            result.enumerable = Some(field.to_boolean());
            break;
        case 1:
            result.configurable = Some(field.to_boolean());
            break;
        case 2:
            result.value = Some(Value(field));
            break;
        case 3:
            result.writable = Some(field.to_boolean());
            break;
        default:
            if (!field.is_Undefined() && !context.is_callable(field))
                return Ok(
                    DescriptorResult::Abrupt(context.type_error("accessor is not callable"_str)));
            if (index == 4)
                result.getter = Some(Value(field));
            else
                result.setter = Some(Value(field));
        }
    }
    if (result.is_data() && result.is_accessor())
        return Ok(
            DescriptorResult::Abrupt(context.type_error("mixed data and accessor descriptor"_str)));
    return Ok(DescriptorResult::Descriptor(rstd::move(result), rstd::move(roots)));
}
template <class Context>
auto from_descriptor(Context &context, const PropertyDescriptor &descriptor) -> Root {
    auto &heap = context.heap();
    auto result = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    auto id = result.value().as_Object().id;
    if (descriptor.value.is_some())
        (void)heap
            .define_data_property(
                id, {JsString::from_utf8("value"_str), *descriptor.value, true, true, true})
            .unwrap();
    if (descriptor.writable.is_some())
        (void)heap
            .define_data_property(id, {JsString::from_utf8("writable"_str),
                                       Value::Boolean(*descriptor.writable), true, true, true})
            .unwrap();
    if (descriptor.getter.is_some())
        (void)heap
            .define_data_property(
                id, {JsString::from_utf8("get"_str), *descriptor.getter, true, true, true})
            .unwrap();
    if (descriptor.setter.is_some())
        (void)heap
            .define_data_property(
                id, {JsString::from_utf8("set"_str), *descriptor.setter, true, true, true})
            .unwrap();
    if (descriptor.enumerable.is_some())
        (void)heap
            .define_data_property(id, {JsString::from_utf8("enumerable"_str),
                                       Value::Boolean(*descriptor.enumerable), true, true, true})
            .unwrap();
    if (descriptor.configurable.is_some())
        (void)heap
            .define_data_property(id, {JsString::from_utf8("configurable"_str),
                                       Value::Boolean(*descriptor.configurable), true, true, true})
            .unwrap();
    return result;
}
template <class Context>
auto from_descriptor(Context &context, const Option<Property> &property)
    -> Result<Completion, Diagnostic> {
    if (property.is_none())
        return Ok(Completion::normal(Value{}));
    auto result = from_descriptor(context, property_descriptor(*property));
    return Ok(Completion::normal(result.value()));
}
} // namespace vecjs::builtins
