module;
#include <rstd/enum.hpp>

export module vecjs:execution.environment.record;
export import :core.value.core;
import :parse.ast;
import rstd;

using rstd::rc::make_rc;
using rstd::rc::Rc;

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

class CaptureLayout {
    struct Slot {
        JsString name;
        bool mutable_;
        bool initialized;
        bool constant{};
        usize source{usize::MAX};
    };
    Vec<Slot> slots_;
    usize parameters_{};
    friend class DeclarativeRecord;

  public:
    struct Initializer {
        usize destination;
        usize source;
        bool constant;
    };
    struct Initialization {
        slice<Initializer> writes{};
        slice<Value> constants{};
    };
    auto parameters() const -> usize { return parameters_; }
    auto is_lexical(usize index) const -> bool { return !slots_[index].initialized; }
    auto find(const JsString &name) const -> Option<usize> {
        for (usize i{}; i < slots_.len(); ++i)
            if (slots_[i].name == name)
                return Some(usize(i));
        return None();
    }
    auto is_empty() const -> bool { return slots_.is_empty(); }
    auto project(const Script &script, FunctionId single, slice<FunctionId> array,
                 slice<Initializer> writes) const -> Rc<CaptureLayout> {
        Vec<bool> used;
        used.resize(slots_.len(), false);
        bool outer{};
        auto mark = [&](const JsString &name) {
            if (auto slot = find(name); slot.is_some())
                used[*slot] = true;
            else
                outer = true;
        };
        if (array.is_empty()) {
            if (!script.visit_closure_names(single, mark))
                return {};
        } else {
            for (auto child : array)
                if (!script.visit_closure_names(child, mark))
                    return {};
        }
        auto closed = make_rc<CaptureLayout>();
        for (usize i{}; i < slots_.len(); ++i) {
            if (!used[i])
                continue;
            const auto &slot = slots_[i];
            Slot retained{slot.name, slot.mutable_, slot.initialized};
            if (i < parameters_)
                retained.source = i;
            for (const auto &write : writes)
                if (write.destination == i) {
                    retained.initialized = true;
                    retained.source = write.source;
                    retained.constant = write.constant;
                }
            closed.get()->slots_.push(rstd::move(retained));
        }
        // Outer name resolution must still pay for this lexical level.
        if (closed->is_empty() && outer)
            return {};
        return closed;
    }
    static auto create(const FunctionInfo &function, const ScopeInfo &scope) -> Rc<CaptureLayout> {
        if (!function.strict || !function.can_bind_parameters_directly() ||
            !scope.functions.is_empty())
            return {};
        auto layout = make_rc<CaptureLayout>();
        auto &slots = layout.get()->slots_;
        layout.get()->parameters_ = function.parameter_names.len();
        slots.reserve(layout->parameters_ + scope.var_names.len() + scope.lexical_names.len());
        for (const auto &parameter : function.parameter_names)
            slots.push(Slot{parameter.name, true, true});
        for (const auto &decl : scope.var_names)
            if (layout->find(decl.name).is_none())
                slots.push(Slot{decl.name, true, true});
        for (const auto &decl : scope.lexical_names) {
            if (decl.kind != DeclarationKind::Let && decl.kind != DeclarationKind::Const)
                return {};
            slots.push(Slot{decl.name, decl.kind == DeclarationKind::Let, false});
        }
        return layout;
    }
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
    struct Cell {
        Value value;
        bool initialized;
    };
    class Bindings {
        RSTD_ENUM_DEFAULT(Bindings, (List), (List, (Vec<Binding> entries; bool simple_catch;)),
                          (Module, (Vec<Binding> entries; Option<ObjectId> meta;)),
                          (Single, (JsString name; Value value; bool mutable_;)),
                          (Captured, (Rc<CaptureLayout> layout; Vec<Cell> cells;)))
    };
    static_assert(sizeof(Bindings) <=
                  sizeof(Vec<Binding>) + sizeof(Option<ObjectId>) + alignof(Option<ObjectId>));

    Option<EnvironmentId> outer_;
    Bindings bindings_ = Bindings::List(Vec<Binding>{}, false);
    Option<FunctionBindings> function_;

    auto entries() const -> const Vec<Binding> & {
        return is_module() ? bindings_.as_Module().entries : bindings_.as_List().entries;
    }
    auto entries() -> Vec<Binding> & {
        if (bindings_.is_Captured()) {
            auto &capture = bindings_.as_Captured();
            Vec<Binding> expanded;
            expanded.reserve(capture.cells.len() + usize(1));
            for (usize i{}; i < capture.cells.len(); ++i) {
                const auto &slot = capture.layout->slots_[i];
                auto &cell = capture.cells[i];
                expanded.push(Binding{slot.name, rstd::move(cell.value), cell.initialized,
                                      slot.mutable_, !slot.mutable_, false, None()});
            }
            bindings_.replace_List(rstd::move(expanded), false);
        } else if (bindings_.is_Single()) {
            // Expanding a single binding must preserve its position and writability.
            auto &slot = bindings_.as_Single();
            Vec<Binding> expanded;
            expanded.reserve(usize(2));
            expanded.push(Binding{rstd::move(slot.name), rstd::move(slot.value), true,
                                  slot.mutable_, !slot.mutable_, false, None()});
            bindings_ = Bindings::List(rstd::move(expanded), false);
        }
        return is_module() ? bindings_.as_Module().entries : bindings_.as_List().entries;
    }

    auto index(const JsString &name) const -> Option<usize> {
        if (bindings_.is_Captured())
            return bindings_.as_Captured().layout->find(name);
        if (bindings_.is_Single())
            return bindings_.as_Single().name == name ? Some(usize()) : None<usize>();
        const auto &list = entries();
        for (usize i{}; i < list.len(); ++i)
            if (list[i].name == name)
                return Some(usize(i));
        return None();
    }
    auto read(usize position) const -> Result<BindingValue, BindingError> {
        if (bindings_.is_Single())
            return Ok(BindingValue::Direct(Value(bindings_.as_Single().value)));
        if (bindings_.is_Captured()) {
            const auto &cell = bindings_.as_Captured().cells[position];
            if (!cell.initialized)
                return Err(BindingError::Uninitialized);
            return Ok(BindingValue::Direct(Value(cell.value)));
        }
        const auto &binding = entries()[position];
        if (!binding.initialized)
            return Err(BindingError::Uninitialized);
        if (binding.import_target.is_some())
            return Ok(BindingValue::Indirect(ImportTarget(*binding.import_target)));
        return Ok(BindingValue::Direct(Value(binding.value)));
    }
    template <class Storage>
    static auto direct_value(Storage &bindings, DeclarativeBindingPosition position,
                             bool require_mutable) -> decltype(&bindings.as_Single().value) {
        if (bindings.is_Single()) {
            auto &slot = bindings.as_Single();
            return position.index_ == usize() && (!require_mutable || slot.mutable_) ? &slot.value
                                                                                     : nullptr;
        }
        if (bindings.is_Captured()) {
            auto &capture = bindings.as_Captured();
            const auto i = position.index_;
            if (i >= capture.cells.len() || !capture.cells[i].initialized ||
                (require_mutable && !capture.layout->slots_[i].mutable_))
                return nullptr;
            return &capture.cells[i].value;
        }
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
        if (bindings_.is_Single() || bindings_.is_Captured())
            return;
        auto &list = entries();
        if (list.capacity() == usize() || list.capacity() > usize(4) || buffers.len() >= usize(512))
            return;
        list.clear();
        buffers.push(rstd::move(list));
    }
    template <class Read> void initialize_closed(const Rc<CaptureLayout> &layout, Read read) {
        const auto &slots = layout->slots_;
        if (slots.len() == usize(1) && slots[usize()].initialized) {
            const auto &only = slots[usize()];
            bindings_.replace_Single(only.name, read(only), only.mutable_);
            return;
        }
        auto cells = Vec<Cell>::with_capacity(slots.len());
        for (const auto &slot : slots)
            cells.push(Cell{slot.initialized ? read(slot) : Value{}, slot.initialized});
        bindings_.replace_Captured(layout, rstd::move(cells));
    }
    void close_capture(const Rc<CaptureLayout> &layout) {
        initialize_closed(layout, [&](const auto &slot) {
            auto current = get(slot.name).unwrap();
            return rstd::move(current.as_Direct().value);
        });
        function_ = None();
    }
    template <class Validate>
    void initialize_closed(const Rc<CaptureLayout> &layout, slice<Value> arguments,
                           slice<Value> constants, Validate validate) {
        initialize_closed(layout, [&](const auto &slot) {
            if (!slot.constant && slot.source >= arguments.len())
                return Value{};
            const auto &value = (slot.constant ? constants : arguments)[slot.source];
            validate(value);
            return Value(value);
        });
    }
    void initialize_capture(const Rc<CaptureLayout> &layout, slice<Value> arguments,
                            CaptureLayout::Initialization init) {
        const auto &slots = layout->slots_;
        const auto count = layout->parameters_;
        if (slots.len() == usize(1) && count == usize(1)) {
            bindings_.replace_Single(slots[usize()].name,
                                     arguments.is_empty() ? Value{} : arguments[usize()], true);
            return;
        }
        auto cells = Vec<Cell>::with_capacity(slots.len());
        for (usize i{}; i < slots.len(); ++i)
            cells.push(Cell{i < count && i < arguments.len() ? arguments[i] : Value{},
                            slots[i].initialized});
        for (const auto &write : init.writes) {
            auto &cell = cells[write.destination];
            cell.value = write.constant ? init.constants[write.source] : cells[write.source].value;
            cell.initialized = true;
        }
        bindings_.replace_Captured(layout, rstd::move(cells));
    }
    template <class Name>
    void initialize_parameters(usize count, slice<Value> arguments, Name name_at,
                               BindingBuffers &buffers) {
        if (count == usize(1) && !is_module()) {
            bindings_ = Bindings::Single(name_at(usize()),
                                         arguments.is_empty() ? Value{} : arguments[usize()], true);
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
        if (bindings_.is_Single())
            return position.index_ == usize() && bindings_.as_Single().name == name;
        if (bindings_.is_Captured()) {
            const auto &slots = bindings_.as_Captured().layout->slots_;
            return position.index_ < slots.len() && slots[position.index_].name == name;
        }
        const auto &list = entries();
        return position.index_ < list.len() && list[position.index_].name == name;
    }
    auto write(usize position, Value value, bool strict) -> Result<rstd::empty, BindingError> {
        if (bindings_.is_Single()) {
            if (!bindings_.as_Single().mutable_)
                return Err(BindingError::Immutable);
            bindings_.as_Single().value = rstd::move(value);
            return Ok(rstd::empty{});
        }
        if (bindings_.is_Captured()) {
            auto &capture = bindings_.as_Captured();
            if (!capture.cells[position].initialized)
                return Err(BindingError::Uninitialized);
            if (!capture.layout->slots_[position].mutable_)
                return Err(BindingError::Immutable);
            capture.cells[position].value = rstd::move(value);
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
    struct Scope {
        EnvironmentId outer;
    };
    DeclarativeRecord(Scope scope) : outer_(Some(scope.outer)) {}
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
        if (bindings_.is_Captured())
            return bindings_.as_Captured().cells.len();
        return bindings_.is_Single() ? usize(1) : entries().len();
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
        if (bindings_.is_Captured()) {
            auto &cell = bindings_.as_Captured().cells[*found];
            if (cell.initialized)
                return Err(BindingError::AlreadyInitialized);
            cell.value = rstd::move(value);
            cell.initialized = true;
            return Ok(rstd::empty{});
        }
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
        if (bindings_.is_Single() || bindings_.is_Captured() || !entries()[*found].deletable)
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
        if (bindings_.is_Single()) {
            visitor(bindings_.as_Single().value);
            return;
        }
        if (bindings_.is_Captured()) {
            for (const auto &cell : bindings_.as_Captured().cells)
                if (cell.initialized)
                    visitor(cell.value);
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
    EnvironmentRecord(DeclarativeRecord::Scope scope) : EnvironmentRecord(Declarative(scope)) {}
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
