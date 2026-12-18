module;
#include <rstd/macro.hpp>
export module vecjs:builtins.collection.upsert;
import :builtins.common;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins {
template <class Context>
auto get_or_insert(Context &context, NativeFunction function, Value receiver, Value key,
                   Value value, Span span) -> Result<Completion, Diagnostic> {
    bool weak = function == NativeFunction::WeakMapGetOrInsert ||
                function == NativeFunction::WeakMapGetOrInsertComputed;
    bool computed = function == NativeFunction::MapGetOrInsertComputed ||
                    function == NativeFunction::WeakMapGetOrInsertComputed;
    if (computed && !context.is_callable(value))
        return Ok(context.type_error("map callback is not callable"_str));
    if (weak && !can_be_held_weakly(key))
        return Ok(context.type_error("invalid weak collection key"_str));
    auto &heap = context.heap();
    auto id = receiver.as_Object().id;
    key = collection::canonical_key(rstd::move(key));
    auto existing = (weak ? heap.weak_map_get(id, key) : heap.map_get(id, key)).unwrap();
    if (existing)
        return normal(*existing);
    if (computed) {
        auto target = heap.root(receiver).unwrap();
        auto retained = heap.root(key).unwrap();
        auto callback = heap.root(value).unwrap();
        Vec<Value> arguments;
        arguments.push(retained.value());
        auto result = rstd_try(context.call(callback.value(), Value{}, arguments.as_slice(), span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        value = *result.value();
    }
    // The callback may have inserted the key or replaced the storage.
    if (weak)
        heap.weak_map_set(id, key, value).unwrap();
    else
        heap.map_set(id, key, value).unwrap();
    return normal(value);
}
} // namespace vecjs::builtins
