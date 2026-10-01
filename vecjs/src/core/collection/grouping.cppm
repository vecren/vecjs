module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:core.collection.grouping;
import :core.array.iterator.core;
import :execution.coercion;
import :core.collection.storage;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::grouping {
enum class KeyCoercion { Property, Collection };
struct Group {
    Root key;
    Vec<Root> elements;
};
class GroupResult {
    RSTD_ENUM(GroupResult, (Groups, (Vec<Group> values;)), (Abrupt, (Completion completion;)))
};
template <class Context>
auto group_by(Context &context, Value items, Value callback, KeyCoercion coercion_kind, Span span)
    -> Result<GroupResult, Diagnostic> {
    if (items.is_Null() || items.is_Undefined())
        return Ok(
            GroupResult::Abrupt(context.type_error("grouping source is null or undefined"_str)));
    if (!context.is_callable(callback))
        return Ok(GroupResult::Abrupt(context.type_error("grouping callback is not callable"_str)));
    auto &heap = context.heap();
    auto source = heap.root(items).unwrap();
    auto callable = heap.root(callback).unwrap();
    auto acquired = rstd_try(iteration::get(context, source.value(), span));
    if (acquired.is_Abrupt())
        return Ok(GroupResult::Abrupt(rstd::move(acquired.as_Abrupt().completion)));
    auto record = rstd::move(acquired.as_Iterator().record);
    Vec<Group> groups;
    for (double index = 0;; ++index) {
        rstd_try(context.tick(span));
        if (index >= 9007199254740991.0) {
            auto closed = rstd_try(iteration::close(
                context, record,
                context.type_error("grouping index exceeds the safe integer limit"_str), span));
            return Ok(GroupResult::Abrupt(rstd::move(closed)));
        }
        auto next = rstd_try(iteration::step_value(context, record, span));
        if (next.abrupt())
            return Ok(GroupResult::Abrupt(rstd::move(next)));
        if (next.value().is_none())
            return Ok(GroupResult::Groups(rstd::move(groups)));
        auto element = heap.root(*next.value()).unwrap();
        Vec<Value> arguments;
        arguments.push(element.value());
        arguments.push(Value::Number(index));
        auto key = rstd_try(context.call(callable.value(), Value{}, arguments.as_slice(), span));
        if (!key.abrupt() && coercion_kind == KeyCoercion::Property)
            key = rstd_try(coercion::to_property_key(context, *key.value(), span));
        if (key.abrupt()) {
            auto closed = rstd_try(iteration::close(context, record, rstd::move(key), span));
            return Ok(GroupResult::Abrupt(rstd::move(closed)));
        }
        Value normalized = *key.value();
        if (coercion_kind == KeyCoercion::Collection)
            normalized = collection::canonical_key(rstd::move(normalized));
        usize group_index;
        while (group_index < groups.len() &&
               !same_value(groups[group_index].key.value(), normalized))
            ++group_index;
        if (group_index == groups.len())
            groups.push(Group{heap.root(normalized).unwrap(), {}});
        groups[group_index].elements.push(rstd::move(element));
    }
}
} // namespace vecjs::grouping
