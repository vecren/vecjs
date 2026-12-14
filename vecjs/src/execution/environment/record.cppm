module;
#include <rstd/enum.hpp>

export module vecjs:execution.environment.record;
export import :core.value.core;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {

enum class BindingError {
    Duplicate,
    Missing,
    Uninitialized,
    Immutable,
    AlreadyInitialized,
    CyclicImport
};

struct ImportTarget {
    EnvironmentId environment;
    JsString name;
};
class BindingValue {
    RSTD_ENUM(BindingValue, (Direct, (Value value;)), (Indirect, (ImportTarget target;)))
};

struct FunctionBindings {
    Value this_value;
    Value new_target;
    Option<ObjectId> home_object;
    bool this_initialized{true};
    Option<ObjectId> function_object{};
    bool super_call_allowed{};
};

class DeclarativeBindingPosition {
    usize index_;

    explicit DeclarativeBindingPosition(usize index) : index_(index) {}
    friend class DeclarativeRecord;
};

class DeclarativeBindingSlot {
    EnvironmentId environment_;
    DeclarativeBindingPosition position_;
    rstd::uint64_t layout_version_;

    DeclarativeBindingSlot(EnvironmentId environment, DeclarativeBindingPosition position,
                           rstd::uint64_t layout_version)
        : environment_(environment), position_(position), layout_version_(layout_version) {}
    friend class Heap;

  public:
    auto environment() const -> EnvironmentId { return environment_; }
};

class DeclarativeRecord {
    struct Binding {
        JsString name;
        Value value;
        bool initialized{};
        bool mutable_{};
        bool strict{};
        bool deletable{};
        Option<ImportTarget> import_target;
    };
    Option<EnvironmentId> outer_;
    Vec<Binding> bindings_;
    Option<FunctionBindings> function_;
    bool module_{};
    Option<ObjectId> import_meta_;

    auto index(const JsString &name) const -> Option<usize> {
        for (usize i{}; i < bindings_.len(); ++i)
            if (bindings_[i].name == name)
                return Some(usize(i));
        return None();
    }
    static auto read(const Binding &binding) -> Result<BindingValue, BindingError> {
        if (!binding.initialized)
            return Err(BindingError::Uninitialized);
        if (binding.import_target.is_some())
            return Ok(BindingValue::Indirect(ImportTarget(*binding.import_target)));
        return Ok(BindingValue::Direct(Value(binding.value)));
    }
    auto direct_binding(DeclarativeBindingPosition position) const -> const Binding * {
        if (position.index_ >= bindings_.len())
            return nullptr;
        const auto &binding = bindings_[position.index_];
        return binding.initialized && binding.import_target.is_none() ? &binding : nullptr;
    }
    friend class Heap;
    using BindingBuffers = Vec<Vec<Binding>>;
    void recycle_bindings(BindingBuffers &buffers) {
        if (bindings_.capacity() == usize() || bindings_.capacity() > usize(4) ||
            buffers.len() >= usize(512))
            return;
        bindings_.clear();
        buffers.push(rstd::move(bindings_));
    }
    template <class Name>
    void initialize_parameters(usize count, slice<Value> arguments, Name name_at,
                               BindingBuffers &buffers) {
        if (count > usize() && count <= usize(4) && bindings_.capacity() < count &&
            !buffers.is_empty())
            bindings_ = buffers.pop().unwrap();
        bindings_.reserve(count);
        for (usize i{}; i < count; ++i)
            add_parameter(name_at(i), i < arguments.len() ? arguments[i] : Value{});
    }
    void add_parameter(const JsString &name, Value value) {
        // A duplicate parameter takes the value at its last position, even if omitted.
        auto existing = index(name);
        if (existing.is_some()) {
            bindings_[*existing].value = rstd::move(value);
            return;
        }
        bindings_.push(Binding{name, rstd::move(value), true, true, false, false, None()});
    }
    void reset_block() {
        for (auto &binding : bindings_) {
            binding.value.replace_Undefined();
            binding.initialized = false;
        }
    }
    auto borrow_mutable(DeclarativeBindingPosition position) -> Value * {
        const auto *binding = direct_binding(position);
        return binding && binding->mutable_ ? &bindings_[position.index_].value : nullptr;
    }
    auto matches(DeclarativeBindingPosition position, const JsString &name) const -> bool {
        return position.index_ < bindings_.len() && bindings_[position.index_].name == name;
    }
    static auto write(Binding &binding, Value value, bool strict)
        -> Result<rstd::empty, BindingError> {
        if (!binding.initialized)
            return Err(BindingError::Uninitialized);
        if (!binding.mutable_) {
            if (strict || binding.strict)
                return Err(BindingError::Immutable);
        } else
            binding.value = rstd::move(value);
        return Ok(rstd::empty{});
    }

  public:
    explicit DeclarativeRecord(Option<EnvironmentId> outer,
                               Option<FunctionBindings> function = None(), bool module = false)
        : outer_(outer), function_(rstd::move(function)), module_(module) {}
    auto is_module() const -> bool { return module_; }
    auto import_meta() const -> Option<ObjectId> { return import_meta_; }
    void set_import_meta(ObjectId object) {
        rstd_assert(module_ && import_meta_.is_none());
        import_meta_ = Some(object);
    }
    auto function_bindings() const -> const Option<FunctionBindings> & { return function_; }
    auto get_this_binding() const -> Result<Value, BindingError> {
        if (function_.is_none())
            return Err(BindingError::Missing);
        if (!function_->this_initialized)
            return Err(BindingError::Uninitialized);
        return Ok(Value(function_->this_value));
    }
    auto bind_this_value(Value value) -> Result<Value, BindingError> {
        if (function_.is_none())
            return Err(BindingError::Missing);
        if (function_->this_initialized)
            return Err(BindingError::AlreadyInitialized);
        function_->this_value = rstd::move(value);
        function_->this_initialized = true;
        return Ok(Value(function_->this_value));
    }
    auto outer() const -> Option<EnvironmentId> { return outer_; }
    auto has(const JsString &name) const -> bool { return index(name).is_some(); }
    auto binding_count() const -> usize { return bindings_.len(); }
    auto find_binding(const JsString &name) const -> Option<DeclarativeBindingPosition> {
        return index(name).map([](usize index) { return DeclarativeBindingPosition(index); });
    }
    auto create(JsString name, bool mutable_, bool strict, bool deletable)
        -> Result<rstd::empty, BindingError> {
        if (has(name))
            return Err(BindingError::Duplicate);
        bindings_.push(Binding{rstd::move(name), {}, false, mutable_, strict, deletable, None()});
        return Ok(rstd::empty{});
    }
    auto create_import(JsString name, ImportTarget target) -> Result<rstd::empty, BindingError> {
        if (has(name))
            return Err(BindingError::Duplicate);
        bindings_.push(
            Binding{rstd::move(name), {}, true, false, true, false, Some(rstd::move(target))});
        return Ok(rstd::empty{});
    }
    auto initialize(const JsString &name, Value value) -> Result<rstd::empty, BindingError> {
        auto found = index(name);
        if (found.is_none())
            return Err(BindingError::Missing);
        auto &binding = bindings_[*found];
        if (binding.initialized)
            return Err(BindingError::AlreadyInitialized);
        binding.value = rstd::move(value);
        binding.initialized = true;
        return Ok(rstd::empty{});
    }
    auto get(const JsString &name) const -> Result<BindingValue, BindingError> {
        auto found = index(name);
        if (found.is_none())
            return Err(BindingError::Missing);
        return read(bindings_[*found]);
    }
    auto get(DeclarativeBindingPosition position, const JsString &name) const
        -> Result<BindingValue, BindingError> {
        return matches(position, name) ? read(bindings_[position.index_]) : get(name);
    }
    auto borrow_direct(DeclarativeBindingPosition position) const -> const Value * {
        const auto *binding = direct_binding(position);
        return binding ? &binding->value : nullptr;
    }
    auto set(const JsString &name, Value value, bool strict) -> Result<rstd::empty, BindingError> {
        auto found = index(name);
        if (found.is_none()) {
            if (strict)
                return Err(BindingError::Missing);
            (void)create(name, true, false, true).unwrap();
            return initialize(name, rstd::move(value));
        }
        return write(bindings_[*found], rstd::move(value), strict);
    }
    auto set(DeclarativeBindingPosition position, const JsString &name, Value value, bool strict)
        -> Result<rstd::empty, BindingError> {
        if (matches(position, name))
            return write(bindings_[position.index_], rstd::move(value), strict);
        return set(name, rstd::move(value), strict);
    }
    auto delete_binding(const JsString &name) -> bool {
        auto found = index(name);
        if (found.is_none())
            return true;
        if (!bindings_[*found].deletable)
            return false;
        (void)bindings_.remove(*found);
        return true;
    }
    template <typename Visitor, typename EnvironmentVisitor>
    void trace(Visitor &&visitor, EnvironmentVisitor &&environment) const {
        if (import_meta_.is_some())
            visitor(Value::Object(*import_meta_));
        if (function_.is_some()) {
            visitor(function_->this_value);
            visitor(function_->new_target);
            if (function_->function_object.is_some())
                visitor(Value::Object(*function_->function_object));
            if (function_->home_object.is_some())
                visitor(Value::Object(*function_->home_object));
        }
        for (const auto &binding : bindings_)
            if (binding.import_target.is_some())
                environment(binding.import_target->environment);
            else if (binding.initialized)
                visitor(binding.value);
    }
};

struct ObjectEnvironmentRecord {
    ObjectId object;
    bool with_environment;
    Option<EnvironmentId> outer;
};
class EnvironmentRecord {
    RSTD_ENUM(EnvironmentRecord, (Declarative, (DeclarativeRecord record;)),
              (Object, (ObjectEnvironmentRecord record;)))
  public:
    auto outer() const -> Option<EnvironmentId> {
        return is_Declarative() ? as_Declarative().record.outer() : as_Object().record.outer;
    }
    template <class Visit> void visit_owned_symbols(Visit &visit) const {
        auto value = [&](const Value &edge) {
            if (edge.is_Symbol())
                visit(edge.as_Symbol().value);
        };
        auto environment = [](EnvironmentId) {};
        trace(value, environment);
    }
    template <typename Visitor, typename EnvironmentVisitor>
    void trace(Visitor &&visitor, EnvironmentVisitor &&environment) const {
        if (is_Declarative())
            as_Declarative().record.trace(visitor, environment);
        else
            visitor(Value::Object(as_Object().record.object));
    }
};

} // namespace vecjs
