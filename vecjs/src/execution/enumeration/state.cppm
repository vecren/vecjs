module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.enumeration.state;
export import :core.object;
export import :core.heap.error;
export import :execution.completion;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {
class EnumerationStep {
    RSTD_ENUM(EnumerationStep, (Key, (JsString name;)), (Progress), (Done),
              (Abrupt, (Completion value;)))
};

class PropertyEnumerationState {
    Option<ObjectId> object_;
    Vec<PropertyKey> remaining_;
    Vec<JsString> visited_;
    usize index_;
    bool prepared_{};

  public:
    explicit PropertyEnumerationState(ObjectId object) : object_(Some(object)) {}
    PropertyEnumerationState() = default;
    PropertyEnumerationState(PropertyEnumerationState &&other)
        : object_(other.object_), remaining_(rstd::move(other.remaining_)),
          visited_(rstd::move(other.visited_)), index_(other.index_), prepared_(other.prepared_) {
        other.object_ = None();
        other.index_ = usize();
        other.prepared_ = false;
    }
    auto operator=(PropertyEnumerationState &&other) -> PropertyEnumerationState & {
        if (this != &other) {
            object_ = other.object_;
            remaining_ = rstd::move(other.remaining_);
            visited_ = rstd::move(other.visited_);
            index_ = other.index_;
            prepared_ = other.prepared_;
            other.object_ = None();
            other.index_ = usize();
            other.prepared_ = false;
        }
        return *this;
    }
    auto current_object() const -> Option<ObjectId> { return object_; }
    template <class Error = HeapError, class Heap>
    auto advance(Heap &heap) -> Result<EnumerationStep, Error> {
        if (object_.is_none())
            return Ok(EnumerationStep::Done());
        auto object = *object_;
        auto retained = rstd_try(heap.root(Value::Object(object)));
        if (!prepared_) {
            remaining_ = rstd_try(heap.own_keys(object));
            prepared_ = true;
            index_ = usize();
            return Ok(EnumerationStep::Progress());
        }
        if (index_ < remaining_.len()) {
            auto property_key = remaining_[index_];
            if (!property_key.is_string()) {
                ++index_;
                return Ok(EnumerationStep::Progress());
            }
            auto key = property_key.string();
            for (const auto &visited : visited_)
                if (visited == key) {
                    ++index_;
                    return Ok(EnumerationStep::Progress());
                }
            auto property = rstd_try(heap.own_property(object, key));
            ++index_;
            if (property.is_some()) {
                visited_.push(JsString(key));
                if (property->enumerable)
                    return Ok(EnumerationStep::Key(rstd::move(key)));
            }
            return Ok(EnumerationStep::Progress());
        }
        auto prototype = rstd_try(heap.prototype(object));
        if (prototype.is_none()) {
            object_ = None();
            remaining_ = Vec<PropertyKey>{};
            visited_ = Vec<JsString>{};
            return Ok(EnumerationStep::Done());
        }
        object_ = prototype;
        prepared_ = false;
        return Ok(EnumerationStep::Progress());
    }
    auto completed() const -> bool { return object_.is_none(); }
    template <class Visit> void trace(Visit &visit) const {
        if (object_.is_some())
            visit(Value::Object(*object_));
        for (const auto &key : remaining_)
            if (!key.is_string())
                visit(key.value());
    }
};
} // namespace vecjs
