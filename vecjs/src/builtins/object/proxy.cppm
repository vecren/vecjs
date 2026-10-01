module;
#include <rstd/macro.hpp>
export module vecjs:builtins.object.proxy;
import :builtins.common;
import rstd;
using rstd::rc::make_rc;
using namespace rstd::prelude;
using namespace rstd::literals;
export namespace vecjs::builtins::proxy {
inline auto handles(NativeFunction function) -> bool {
    return function == NativeFunction::Proxy || function == NativeFunction::ProxyRevocable;
}
template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Value new_target)
    -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::Proxy && new_target.is_Undefined())
        return Ok(context.type_error("Proxy requires new"_str));
    auto target = argument(args, 0), handler = argument(args, 1);
    if (!target.is_Object() || !handler.is_Object())
        return Ok(context.type_error("Proxy target and handler must be objects"_str));
    auto &heap = context.heap();
    auto proxy = heap.make_proxy(target, handler).unwrap();
    if (function == NativeFunction::Proxy)
        return normal(proxy.value());
    auto state = make_rc<ProxyRevocation>(ProxyRevocation{proxy.value()});
    auto revoke = context.make_closure(NativeClosure::ProxyRevoke(state), 0);
    auto result = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    data(heap, result.value().as_Object().id, "proxy"_str, proxy.value(), true);
    data(heap, result.value().as_Object().id, "revoke"_str, revoke.value(), true);
    return normal(result.value());
}
template <class Context> void initialize(Context &context, ObjectId global) {
    auto constructor = context.make_function(NativeFunction::Proxy, "Proxy"_str, 2);
    data(context.heap(), global, "Proxy"_str, constructor.value());
    method(context, constructor.value().as_Object().id, NativeFunction::ProxyRevocable,
           "revocable"_str, 2);
}
} // namespace vecjs::builtins::proxy
