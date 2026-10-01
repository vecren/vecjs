module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.enumeration.core;
export import :core.heap.core;
export import :execution.enumeration.state;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {

class PropertyEnumerator {
    Heap &heap_;
    Option<Root> object_;
    PropertyEnumerationState state_;

    PropertyEnumerator(Heap &heap, Option<Root> object, PropertyEnumerationState state)
        : heap_(heap), object_(rstd::move(object)), state_(rstd::move(state)) {}

  public:
    static auto create(Heap &heap, ObjectId object) -> Result<PropertyEnumerator, HeapError> {
        return Ok(PropertyEnumerator(heap, Some(rstd_try(heap.root(Value::Object(object)))),
                                     PropertyEnumerationState(object)));
    }
    static auto resume(Heap &heap, PropertyEnumerationState &state)
        -> Result<PropertyEnumerator, HeapError> {
        Option<Root> object;
        if (state.current_object().is_some())
            object = Some(rstd_try(heap.root(Value::Object(*state.current_object()))));
        return Ok(PropertyEnumerator(heap, rstd::move(object), rstd::move(state)));
    }
    auto suspend() && -> PropertyEnumerationState {
        auto state = rstd::move(state_);
        object_ = None();
        return state;
    }
    auto advance() -> Result<EnumerationStep, HeapError> {
        auto result = rstd_try(state_.advance(heap_));
        auto current = state_.current_object();
        if (current.is_none())
            object_ = None();
        else if (object_.is_none() || object_->value().as_Object().id != *current)
            object_ = Some(rstd_try(heap_.root(Value::Object(*current))));
        return Ok(rstd::move(result));
    }
};

} // namespace vecjs
