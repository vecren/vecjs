module;
#include <rstd/macro.hpp>
export module vecjs:builtins.collection.weak_ref;
import :builtins.common;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
export namespace vecjs::builtins::weak_ref {
inline auto handles(NativeFunction function) -> bool {
    return function == NativeFunction::WeakRef || function == NativeFunction::WeakRefDeref;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (function == NativeFunction::WeakRef) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("WeakRef requires new"_str));
        auto value = argument(args, 0);
        if (!can_be_held_weakly(value))
            return Ok(context.type_error("invalid weak reference target"_str));
        auto target = heap.root(value).unwrap();
        auto parent = rstd_try(
            prototype_from_constructor(context, new_target, PrototypeIntrinsic::WeakRef, span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        auto reference =
            heap.make_weak_ref(target.value(), Some(ObjectId(parent.value()->as_Object().id)))
                .unwrap();
        context.add_to_kept_objects(target.value());
        return normal(reference.value());
    }
    if (!receiver.is_Object())
        return Ok(context.type_error("incompatible WeakRef receiver"_str));
    auto target = heap.weak_ref_target(receiver.as_Object().id);
    if (target.is_err())
        return Ok(context.type_error("incompatible WeakRef receiver"_str));
    auto value = target.unwrap();
    if (value.is_none())
        return normal(Value{});
    context.add_to_kept_objects(*value);
    return normal(*value);
}
template <class Context> void initialize(Context &context) {
    auto prototype = context.intrinsics().weak_ref_prototype;
    method(context, prototype, NativeFunction::WeakRefDeref, "deref"_str, 0);
    (void)context.heap()
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("WeakRef"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::weak_ref
