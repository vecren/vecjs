module;
#include <rstd/enum.hpp>

export module vecjs:core.array.iterator.record;
export import :execution.completion;
import rstd;

export namespace vecjs {
struct IteratorRecordData {
    Value iterator;
    Value next_method;
    bool done{};
    template <class Visit> void trace(Visit &visit) const {
        visit(iterator);
        visit(next_method);
    }
};
enum class AsyncDelegationPosition { Request, UnwrapReturn, MissingReturn, Result, Close };
struct AsyncIteratorDelegationData {
    IteratorRecordData iterator;
    AsyncDelegationPosition position{AsyncDelegationPosition::Request};
    bool returning{};
    template <class Visit> void trace(Visit &visit) const { iterator.trace(visit); }
};
class IteratorDelegationResult {
    RSTD_ENUM(IteratorDelegationResult, (Yield, (Value result;)), (Await, (Value value;)),
              (Complete, (Completion completion;)))
};
class IteratorRecordResult {
    RSTD_ENUM(IteratorRecordResult, (Iterator, (IteratorRecordData record;)),
              (Abrupt, (Completion completion;)))
};
} // namespace vecjs
