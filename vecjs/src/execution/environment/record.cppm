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
    class Bindings {
        RSTD_ENUM_DEFAULT(Bindings, (List), (List, (Vec<Binding> entries;)),
                          (Module, (Vec<Binding> entries; Option<ObjectId> meta;)),
                          (Parameter, (JsString name; Value value;)))
    };
    static_assert(sizeof(Bindings) <=
                  sizeof(Vec<Binding>) + sizeof(Option<ObjectId>) + alignof(Option<ObjectId>));

    Option<EnvironmentId> outer_;
    Bindings bindings_;
    Option<FunctionBindings> function_;

    auto entries() const -> const Vec<Binding> & {
        return is_module() ? bindings_.as_Module().entries : bindings_.as_List().entries;
    }
    auto entries() -> Vec<Binding> & {
        if (bindings_.is_Parameter()) {
            // Preserve the position of the captured parameter when more names are declared.
            auto &parameter = bindings_.as_Parameter();
            Vec<Binding> expanded;
            expanded.reserve(usize(2));
            expanded.push(Binding{rstd::move(parameter.name), rstd::move(parameter.value), true,
                                  true, false, false, None()});
            bindings_ = Bindings::List(rstd::move(expanded));
        }
        return is_module() ? bindings_.as_Module().entries : bindings_.as_List().entries;
    }

    auto index(const JsString &name) const -> Option<usize> {
        if (bindings_.is_Parameter())
            return bindings_.as_Parameter().name == name ? Some(usize()) : None<usize>();
        const auto &list = entries();
        for (usize i{}; i < list.len(); ++i)
            if (list[i].name == name)
                return Some(usize(i));
        return None();
    }
    auto read(usize position) const -> Result<BindingValue, BindingError> {
        if (bindings_.is_Parameter())
            return Ok(BindingValue::Direct(Value(bindings_.as_Parameter().value)));
        const auto &binding = entries()[position];
        if (!binding.initialized)
            return Err(BindingError::Uninitialized);
        if (binding.import_target.is_some())
            return Ok(BindingValue::Indirect(ImportTarget(*binding.import_target)));
        return Ok(BindingValue::Direct(Value(binding.value)));
    }
    template <class Storage>
    static auto direct_value(Storage &bindings, DeclarativeBindingPosition position,
                             bool require_mutable) -> decltype(&bindings.as_Parameter().value) {
        if (bindings.is_Parameter())
            return position.index_ == usize() ? &bindings.as_Parameter().value : nullptr;
        auto &list =
            bindings.is_Module() ? bindings.as_Module().entries : bindings.as_List().entries;
        if (position.index_ >= list.len())
            return nullptr;
        auto &binding = list[position.index_];
        if (!binding.initialized || binding.import_target.is_some() ||
            (require_mutable && !binding.mutable_))
            return nullptr;
        return &binding.value;
    }
    friend class Heap;
    void install_function(FunctionBindings &&bindings) {
        rstd_assert(function_.is_none() && !is_module());
        function_.insert(rstd::move(bindings));
    }
    using BindingBuffers = Vec<Vec<Binding>>;
    void recycle_bindings(BindingBuffers &buffers) {
        if (bindings_.is_Parameter())
            return;
        auto &list = entries();
        if (list.capacity() == usize() || list.capacity() > usize(4) || buffers.len() >= usize(512))
            return;
        list.clear();
        buffers.push(rstd::move(list));
    }
    template <class Name>
    void initialize_parameters(usize count, slice<Value> arguments, Name name_at,
                               BindingBuffers &buffers) {
        if (count == usize(1) && !is_module()) {
            bindings_ = Bindings::Parameter(name_at(usize()),
                                            arguments.is_empty() ? Value{} : arguments[usize()]);
            return;
        }
        auto &list = entries();
        if (count > usize() && count <= usize(4) && list.capacity() < count && !buffers.is_empty())
            list = buffers.pop().unwrap();
        list.reserve(count);
        for (usize i{}; i < count; ++i)
            add_parameter(name_at(i), i < arguments.len() ? arguments[i] : Value{});
    }
    void add_parameter(const JsString &name, Value value) {
        // A duplicate parameter takes the value at its last position, even if omitted.
        auto existing = index(name);
        if (existing.is_some()) {
            entries()[*existing].value = rstd::move(value);
            return;
        }
        entries().push(Binding{name, rstd::move(value), true, true, false, false, None()});
    }
    void reset_block() {
        for (auto &binding : entries()) {
            binding.value.replace_Undefined();
            binding.initialized = false;
        }
    }
    auto borrow_mutable(DeclarativeBindingPosition position) -> Value * {
        return direct_value(bindings_, position, true);
    }
    auto matches(DeclarativeBindingPosition position, const JsString &name) const -> bool {
        if (bindings_.is_Parameter())
            return position.index_ == usize() && bindings_.as_Parameter().name == name;
        const auto &list = entries();
        return position.index_ < list.len() && list[position.index_].name == name;
    }
    auto write(usize position, Value value, bool strict) -> Result<rstd::empty, BindingError> {
        if (bindings_.is_Parameter()) {
            bindings_.as_Parameter().value = rstd::move(value);
            return Ok(rstd::empty{});
        }
        auto &binding = entries()[position];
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
        : outer_(outer), function_(rstd::move(function)) {
        if (module)
            bindings_ = Bindings::Module(Vec<Binding>{}, None());
    }
    auto is_module() const -> bool { return bindings_.is_Module(); }
    auto import_meta() const -> Option<ObjectId> {
        return is_module() ? bindings_.as_Module().meta : None<ObjectId>();
    }
    void set_import_meta(ObjectId object) {
        rstd_assert(is_module() && bindings_.as_Module().meta.is_none());
        bindings_.as_Module().meta = Some(object);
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
    auto binding_count() const -> usize {
        return bindings_.is_Parameter() ? usize(1) : entries().len();
    }
    auto find_binding(const JsString &name) const -> Option<DeclarativeBindingPosition> {
        return index(name).map([](usize index) { return DeclarativeBindingPosition(index); });
    }
    auto create(JsString name, bool mutable_, bool strict, bool deletable)
        -> Result<rstd::empty, BindingError> {
        if (has(name))
            return Err(BindingError::Duplicate);
        entries().push(Binding{rstd::move(name), {}, false, mutable_, strict, deletable, None()});
        return Ok(rstd::empty{});
    }
    auto create_import(JsString name, ImportTarget target) -> Result<rstd::empty, BindingError> {
        if (has(name))
            return Err(BindingError::Duplicate);
        entries().push(
            Binding{rstd::move(name), {}, true, false, true, false, Some(rstd::move(target))});
        return Ok(rstd::empty{});
    }
    auto initialize(const JsString &name, Value value) -> Result<rstd::empty, BindingError> {
        auto found = index(name);
        if (found.is_none())
            return Err(BindingError::Missing);
        auto &binding = entries()[*found];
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
        return read(*found);
    }
    auto get(DeclarativeBindingPosition position, const JsString &name) const
        -> Result<BindingValue, BindingError> {
        return matches(position, name) ? read(position.index_) : get(name);
    }
    auto borrow_direct(DeclarativeBindingPosition position) const -> const Value * {
        return direct_value(bindings_, position, false);
    }
    auto set(const JsString &name, Value value, bool strict) -> Result<rstd::empty, BindingError> {
        auto found = index(name);
        if (found.is_none()) {
            if (strict)
                return Err(BindingError::Missing);
            (void)create(name, true, false, true).unwrap();
            return initialize(name, rstd::move(value));
        }
        return write(*found, rstd::move(value), strict);
    }
    auto set(DeclarativeBindingPosition position, const JsString &name, Value value, bool strict)
        -> Result<rstd::empty, BindingError> {
        if (matches(position, name))
            return write(position.index_, rstd::move(value), strict);
        return set(name, rstd::move(value), strict);
    }
    auto delete_binding(const JsString &name) -> bool {
        auto found = index(name);
        if (found.is_none())
            return true;
        if (bindings_.is_Parameter() || !entries()[*found].deletable)
            return false;
        (void)entries().remove(*found);
        return true;
    }
    template <typename Visitor, typename EnvironmentVisitor>
    void trace(Visitor &&visitor, EnvironmentVisitor &&environment) const {
        if (is_module() && bindings_.as_Module().meta.is_some())
            visitor(Value::Object(*bindings_.as_Module().meta));
        if (function_.is_some()) {
            visitor(function_->this_value);
            visitor(function_->new_target);
            if (function_->function_object.is_some())
                visitor(Value::Object(*function_->function_object));
            if (function_->home_object.is_some())
                visitor(Value::Object(*function_->home_object));
        }
        if (bindings_.is_Parameter()) {
            visitor(bindings_.as_Parameter().value);
            return;
        }
        for (const auto &binding : entries())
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
