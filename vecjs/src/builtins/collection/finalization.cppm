module;
#include <rstd/macro.hpp>
export module vecjs:builtins.collection.finalization;
import :builtins.common;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;
export namespace vecjs::builtins::finalization {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::FinalizationRegistry &&
           function <= NativeFunction::FinalizationUnregister;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, Value receiver, slice<Value> args,
            Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto first = argument(args, 0);
    if (function == NativeFunction::FinalizationRegistry) {
        if (new_target.is_Undefined())
            return Ok(context.type_error("FinalizationRegistry requires new"_str));
        if (!context.is_callable(first))
            return Ok(context.type_error("cleanup callback is not callable"_str));
        auto callback = heap.root(first).unwrap();
        auto parent = rstd_try(prototype_from_constructor(
            context, new_target, PrototypeIntrinsic::FinalizationRegistry, span));
        if (parent.abrupt())
            return Ok(rstd::move(parent));
        auto registry =
            heap.make_finalization_registry(callback.value(), context.realm_id(),
                                            Some(ObjectId(parent.value()->as_Object().id)))
                .unwrap();
        return normal(registry.value());
    }
    if (!heap.is_finalization_registry(receiver).unwrap())
        return Ok(context.type_error("incompatible FinalizationRegistry receiver"_str));
    if (!can_be_held_weakly(first))
        return Ok(context.type_error("invalid finalization target or token"_str));
    auto id = receiver.as_Object().id;
    if (function == NativeFunction::FinalizationUnregister)
        return normal(Value::Boolean(heap.finalization_unregister(id, first).unwrap()));
    auto held = argument(args, 1), token = argument(args, 2);
    if (same_value(first, held))
        return Ok(context.type_error("held value is the target"_str));
    if (!token.is_Undefined() && !can_be_held_weakly(token))
        return Ok(context.type_error("invalid finalization token"_str));
    heap.finalization_register(id, first, held, token).unwrap();
    return normal(Value{});
}
template <class Context> void initialize(Context &context) {
    auto prototype = context.intrinsics().finalization_prototype;
    method(context, prototype, NativeFunction::FinalizationRegister, "register"_str, 2);
    method(context, prototype, NativeFunction::FinalizationUnregister, "unregister"_str, 1);
    (void)context.heap()
        .define_data_property(prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("FinalizationRegistry"_str)), false, false, true})
        .unwrap();
}
} // namespace vecjs::builtins::finalization
