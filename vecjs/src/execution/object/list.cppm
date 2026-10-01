module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.object.list;
import :core.heap.core;
import :execution.coercion;
import :core.value.number;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins {
template <class Context>
auto array_from_list(Context &context, slice<Value> values, Span span) -> Result<Root, Diagnostic> {
    if (values.len() > usize(0xffffffffu))
        return Err(Diagnostic{DiagnosticKind::ResourceLimit, span, "array list is too large"_str});
    auto &heap = context.heap();
    Vec<Root> roots;
    for (const auto &value : values)
        roots.push(heap.root(value).unwrap());
    auto array = heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
    for (usize index; index < values.len(); ++index)
        (void)heap
            .define_data_property(
                array.value().as_Object().id,
                {number::to_string(static_cast<double>(index.to_primitive())), values[index]})
            .unwrap();
    return Ok(rstd::move(array));
}
enum class ListElementType { Any, PropertyKey };
class ListResult {
    RSTD_ENUM(ListResult, (List, (Vec<Value> values; Vec<Root> roots;)),
              (Abrupt, (Completion value;)))
};
template <class Context>
auto array_like_list(Context &context, Value object, Span span,
                     ListElementType type = ListElementType::Any)
    -> Result<ListResult, Diagnostic> {
    if (!object.is_Object())
        return Ok(ListResult::Abrupt(context.type_error("argument list is not an object"_str)));
    auto source = context.heap().root(object).unwrap();
    Vec<Root> roots;
    auto length = rstd_try(coercion::length_of_array_like(context, object, span));
    if (length.abrupt())
        return Ok(ListResult::Abrupt(rstd::move(length)));
    Vec<Value> values;
    double count = length.value()->as_Number().value;
    for (double index = 0; index < count; ++index) {
        rstd_try(context.tick(span));
        auto value = rstd_try(context.get(object, number::to_string(index), span));
        if (value.abrupt())
            return Ok(ListResult::Abrupt(rstd::move(value)));
        if (type == ListElementType::PropertyKey && !value.value()->is_String() &&
            !value.value()->is_Symbol())
            return Ok(
                ListResult::Abrupt(context.type_error("list element is not a property key"_str)));
        roots.push(context.heap().root(*value.value()).unwrap());
        values.push(Value(*value.value()));
    }
    return Ok(ListResult::List(rstd::move(values), rstd::move(roots)));
}
} // namespace vecjs::builtins
