module;
#include <rstd/enum.hpp>

export module vecjs:execution.object.result;
export import :core.heap.core;
export import :execution.completion;
import rstd;
using namespace rstd::prelude;

export namespace vecjs {
class OwnPropertyResult {
    RSTD_ENUM(OwnPropertyResult, (Property, (Option<vecjs::Property> value; Vec<Root> roots;)),
              (Abrupt, (Completion value;)))

  public:
    static auto property(Heap &heap, Option<vecjs::Property> value) -> OwnPropertyResult {
        Vec<Root> roots;
        if (value.is_some()) {
            roots.push(heap.root(value->value).unwrap());
            roots.push(heap.root(value->getter).unwrap());
            roots.push(heap.root(value->setter).unwrap());
        }
        return Property(rstd::move(value), rstd::move(roots));
    }
};
class OwnKeysResult {
    RSTD_ENUM(OwnKeysResult, (Keys, (Vec<PropertyKey> values;)), (Abrupt, (Completion value;)))
};
} // namespace vecjs
