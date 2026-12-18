module;
#include <rstd/enum.hpp>
export module vecjs:core.function.native_closure;
export import :core.promise;
export import :execution.interpreter.elements;
export import :core.array.iterator.record;
import rstd;
using rstd::rc::Rc;
using namespace rstd::prelude;

export namespace vecjs {
struct ProxyRevocation {
    Value proxy;
};
struct PromiseResolution {
    bool called{};
};
enum class ArrayFromAsyncStep { Input, Mapped, Close };
struct ArrayFromAsyncState {
    PromiseCapability capability;
    Value mapper;
    Value receiver;
    Value target;
    Value array_like;
    Option<IteratorRecordData> iterator;
    double length{};
    double index{};
    ArrayFromAsyncStep step{ArrayFromAsyncStep::Input};
    Value error;
    template <class Visit> void trace(Visit &visit) const {
        capability.trace(visit);
        visit(mapper);
        visit(receiver);
        visit(target);
        visit(array_like);
        if (iterator)
            iterator->trace(visit);
        visit(error);
    }
    template <class Visit, class Env> void trace(Visit &visit, Env &) const { trace(visit); }
};
struct DecoratorInitializers {
    Vec<Value> items;
    bool closed{};
};
enum class ClassAccess { Has, Get, Set, Getter, Setter };
class NativeClosure {
    RSTD_ENUM(NativeClosure, (ProxyRevoke, (Rc<ProxyRevocation> state;)),
              (AddInitializer, (Rc<DecoratorInitializers> state;)),
              (ClassMember, (ClassFieldName key; ClassAccess operation;)),
              (DisposeResume, (Value stack; PromiseCapability cap; bool reject;)), (DisposeIgnore),
              (ShadowCall, (Value target;)), (ShadowImport, (JsString name; bool reject;)),
              (ArrayFromAsync, (Rc<ArrayFromAsyncState> state; bool reject;)),
              (AsyncFromSyncUnwrap, (bool done;)),
              (AsyncFromSyncClose, (IteratorRecordData record;)),
              (AsyncGeneratorResume, (Value generator; bool reject; bool draining;)),
              (AsyncResume, (Value execution; bool reject;)), (Empty),
              (ModuleExecution, (usize job; bool reject;)),
              (ImportFulfill, (PromiseCapability capability; Value namespace_object;)),
              (PromiseResolve, (Value promise; Rc<PromiseResolution> resolution; bool reject;)),
              (PromiseExecutor, (Rc<PromiseCapability> capability;)),
              (PromiseFinally, (Value constructor; Value handler; bool reject;)),
              (PromiseFinallyValue, (Value value; bool reject;)),
              (PromiseElement,
               (Rc<PromiseGroup> group; usize index; Rc<PromiseResolution> called; bool reject;)))
  public:
    template <class Owned, class Shared>
    void visit_symbol_ownership(Owned &owned, Shared &shared) const {
        auto payload = [&](const auto &data) {
            shared(data.get(), data.strong_count(), [&](auto &visit) {
                auto value = [&](const Value &edge) {
                    if (edge.is_Symbol())
                        visit(edge.as_Symbol().value);
                };
                data->trace(value);
            });
        };
        if (is_PromiseElement())
            payload(as_PromiseElement().group);
        else if (is_ArrayFromAsync())
            payload(as_ArrayFromAsync().state);
        else if (is_PromiseExecutor())
            payload(as_PromiseExecutor().capability);
        else {
            auto value = [&](const Value &edge) {
                if (edge.is_Symbol())
                    owned(edge.as_Symbol().value);
            };
            trace(value);
        }
    }
    template <class Visit> void trace(Visit &visit) const {
        if (is_ClassMember()) {
            if (as_ClassMember().key.is_Public())
                visit(as_ClassMember().key.as_Public().key.value());
        } else if (is_AddInitializer()) {
            for (const auto &fn : as_AddInitializer().state->items)
                visit(fn);
        } else if (is_ProxyRevoke())
            visit(as_ProxyRevoke().state->proxy);
        else if (is_ShadowCall())
            visit(as_ShadowCall().target);
        else if (is_DisposeResume()) {
            visit(as_DisposeResume().stack);
            as_DisposeResume().cap.trace(visit);
        } else if (is_ArrayFromAsync())
            as_ArrayFromAsync().state->trace(visit);
        else if (is_AsyncFromSyncClose())
            as_AsyncFromSyncClose().record.trace(visit);
        else if (is_AsyncGeneratorResume())
            visit(as_AsyncGeneratorResume().generator);
        else if (is_AsyncResume())
            visit(as_AsyncResume().execution);
        else if (is_ImportFulfill()) {
            as_ImportFulfill().capability.trace(visit);
            visit(as_ImportFulfill().namespace_object);
        } else if (is_PromiseElement())
            as_PromiseElement().group->trace(visit);
        else if (is_PromiseResolve())
            visit(as_PromiseResolve().promise);
        else if (is_PromiseExecutor())
            as_PromiseExecutor().capability->trace(visit);
        else if (is_PromiseFinally()) {
            visit(as_PromiseFinally().constructor);
            visit(as_PromiseFinally().handler);
        } else if (is_PromiseFinallyValue())
            visit(as_PromiseFinallyValue().value);
    }
};
} // namespace vecjs
