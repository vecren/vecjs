export module vecjs:execution.bytecode.compiler;

export import :execution.bytecode.code;
import :core.object;
import :execution.environment.record;
import :parse.ast;
import rstd;

using rstd::rc::Rc;
using namespace rstd::literals;
using namespace rstd::prelude;

namespace vecjs::bytecode {

struct Assembly {
    Vec<Instruction> instructions;
    Vec<Value> constants;
    Vec<Slot> slots;
    Vec<ExceptionHandler> handlers;
    Vec<NamedProperty> named_properties;
    Vec<JsString> binding_names;
    usize iterator_slots{};
    bool managed_scopes{};
    bool retains_script{};
    bool generator_parameters{};
};

class BodyCompiler {
    enum class ChainMode { Value, Call, Delete };
    struct ControlExit {
        usize branch;
        Vec<usize> reset;
    };
    enum class ControlKind { Label, Loop, Iterator, Switch };
    struct Control {
        usize scope_size;
        unsigned finally_depth;
        Option<usize> completion;
        Vec<JsString> labels;
        ControlKind kind;
        Vec<ControlExit> breaks;
        Vec<ControlExit> continues;
    };
    struct ScopeMark {
        usize slots;
        unsigned depth;
    };

    const Script &script_;
    Option<FunctionId> function_;
    Vec<Instruction> instructions_;
    Vec<Value> constants_;
    Vec<NamedProperty> named_properties_;
    Vec<JsString> binding_names_;
    Vec<Slot> slots_;
    Vec<usize> visible_;
    Vec<Control> controls_;
    Vec<ExceptionHandler> handlers_;
    struct ResourceScope {
        usize start;
        usize slot;
        bool asynchronous;
    };
    Vec<ResourceScope> resources_;
    unsigned iterator_slots_{};
    Option<usize> completion_;
    SuspensionMode suspension_mode_{SuspensionMode::None};
    bool function_environment_{};
    bool managed_scopes_{};
    bool retry_environments_{};
    bool retains_script_{};
    unsigned scope_depth_{};
    unsigned finally_depth_{};
    unsigned depth_{};

    class Depth {
        unsigned &depth_;

      public:
        explicit Depth(unsigned &depth) : depth_(depth) { ++depth_; }
        ~Depth() { --depth_; }
    };

    auto emit(Op op, Span span, usize operand = {}, unsigned flags = 0) -> usize {
        const auto pc = instructions_.len();
        instructions_.push(Instruction{op, operand, span, flags, scope_depth_});
        return pc;
    }
    void patch(usize branch, usize target) { instructions_[branch].operand = target; }
    auto add_constant(Value value) -> usize {
        const auto index = constants_.len();
        constants_.push(rstd::move(value));
        return index;
    }
    auto binding_operand(const JsString &name) -> usize {
        for (usize index{}; index < binding_names_.len(); ++index)
            if (binding_names_[index] == name)
                return index;
        auto index = binding_names_.len();
        binding_names_.push(JsString(name));
        return index;
    }
    void constant(Value value, Span span) {
        emit(Op::Constant, span, add_constant(rstd::move(value)));
    }

    static auto operand(Punctuator op) -> usize { return usize(static_cast<unsigned>(op)); }

    auto find_slot(const JsString &name, usize visible_size) const -> Option<usize> {
        for (auto i = visible_size; i != usize{};) {
            const auto slot = visible_[--i];
            if (slots_[slot].name == name)
                return Some(usize(slot));
        }
        return None();
    }
    auto without_parentheses(ExpressionId id) const -> ExpressionId {
        while (script_.expression(id).data.is_Parenthesized())
            id = script_.expression(id).data.as_Parenthesized().inner;
        return id;
    }
    auto unwrap_parentheses(ExpressionId id) const -> const Expression & {
        return script_.expression(without_parentheses(id));
    }
    auto target_slot(const Expression &target, usize visible_size) const -> Option<usize> {
        if (!target.data.is_Identifier())
            return None();
        return find_slot(target.data.as_Identifier().name, visible_size);
    }
    auto uses_local_slots() const -> bool { return function_.is_some() && !function_environment_; }
    auto root_scope() const -> const ScopeInfo & {
        return function_.is_some() ? script_.scope(script_.function(*function_).scope)
                                   : script_.global_scope();
    }
    void add_slot(const JsString &name, SlotKind kind) {
        visible_.push(slots_.len());
        slots_.push(Slot{JsString(name), kind});
    }
    auto scope_mark() const -> ScopeMark { return {visible_.len(), scope_depth_}; }
    void enter_environment(Op op, usize id, Span span, unsigned flags = 0) {
        emit(op, span, id, flags);
        ++scope_depth_;
    }
    void leave_environment(Span span) {
        emit(Op::ExitScope, span);
        --scope_depth_;
    }
    auto require_binding_context() -> bool {
        if (managed_scopes_)
            return true;
        retry_environments_ = true;
        return false;
    }
    void bind_pattern(PatternId pattern, bool initialize, Span span) {
        emit(Op::BindPattern, span, pattern.index, initialize ? 1 : 0);
    }
    auto enter_scope(ScopeId id, Span span, bool local_bindings = false) -> bool {
        const auto &scope = script_.scope(id);
        if (managed_scopes_) {
            if (!scope.lexical_names.is_empty() || !scope.functions.is_empty())
                enter_environment(Op::EnterScope, id.index, span);
            return true;
        }
        if (!scope.functions.is_empty())
            return require_binding_context();
        if (!uses_local_slots() && !local_bindings && !scope.lexical_names.is_empty())
            return require_binding_context();
        for (const auto &binding : scope.lexical_names) {
            if (binding.kind != DeclarationKind::Let && !is_const_binding(binding.kind))
                return false;
            const auto slot = slots_.len();
            add_slot(binding.name,
                     binding.kind == DeclarationKind::Let ? SlotKind::Let : SlotKind::Const);
            emit(Op::ResetSlot, span, slot);
        }
        return true;
    }
    void reset_slots(usize scope_size, Span span) {
        for (auto i = visible_.len(); i > scope_size;)
            emit(Op::ResetSlot, span, visible_[--i]);
    }
    void leave_scope(ScopeMark scope, Span span) {
        if (scope.depth < scope_depth_)
            leave_environment(span);
        reset_slots(scope.slots, span);
        visible_.truncate(scope.slots);
    }

    auto new_completion_slot() -> usize {
        const auto slot = slots_.len();
        slots_.push(Slot{JsString{}, SlotKind::Var, true});
        return slot;
    }
    void store_completion(Span span) {
        if (completion_.is_some())
            emit(Op::StoreSlot, span, *completion_);
        emit(Op::Drop, span);
    }
    void clear_completion(Span span) {
        if (completion_.is_some()) {
            constant(Value{}, span);
            store_completion(span);
        }
    }
    auto leave_with_completion(Option<usize> destination, Span span) -> Option<usize> {
        unsigned slot = 0;
        if (destination.is_some()) {
            if (*destination >= usize(u32::MAX.to_primitive()))
                return None();
            slot = static_cast<unsigned>(destination->to_primitive()) + 1;
        }
        if (completion_.is_some())
            emit(Op::LoadSlot, span, *completion_);
        else
            constant(Value{}, span);
        return Some(emit(Op::Leave, span, {}, slot));
    }
    auto begin_loop_completion(Span span) -> Option<usize> {
        const auto outer = completion_;
        if (outer.is_some()) {
            completion_ = Some(new_completion_slot());
            clear_completion(span);
        }
        return outer;
    }
    void end_loop_completion(Option<usize> outer, Span span) {
        if (outer.is_some()) {
            emit(Op::LoadSlot, span, *completion_);
            clear_completion(span);
            completion_ = outer;
            store_completion(span);
        }
    }

    auto short_circuit(Punctuator op, Span span) -> Option<usize> {
        switch (op) {
        case Punctuator::And:
        case Punctuator::AndAssign:
            emit(Op::Dup, span);
            return Some(emit(Op::JumpIfFalse, span));
        case Punctuator::Or:
        case Punctuator::OrAssign:
        case Punctuator::Nullish:
        case Punctuator::NullishAssign: {
            emit(Op::Dup, span);
            const auto test = op == Punctuator::Nullish || op == Punctuator::NullishAssign
                                  ? Op::JumpIfNullish
                                  : Op::JumpIfFalse;
            const auto right = emit(test, span);
            const auto end = emit(Op::Jump, span);
            patch(right, instructions_.len());
            return Some(usize(end));
        }
        default:
            return None();
        }
    }
    auto binary(const ExpressionData &data, Span span) -> bool {
        const auto &binary = data.as_Binary();
        if (!expression(binary.left))
            return false;
        const auto op = binary.op;
        if (const auto end = short_circuit(op, span); end.is_some()) {
            emit(Op::Drop, span);
            if (!expression(binary.right))
                return false;
            patch(*end, instructions_.len());
            return true;
        }
        if (op == Punctuator::Comma)
            emit(Op::Drop, span);
        if (!expression(binary.right))
            return false;
        if (op != Punctuator::Comma)
            emit(Op::Binary, span, operand(op));
        return true;
    }
    auto assign(const ExpressionData &data, Span span) -> bool {
        const auto &assignment = data.as_Assignment();
        const auto &target = unwrap_parentheses(assignment.target);
        const auto slot = target_slot(target, visible_.len());
        const auto op = assignment.op;
        Option<usize> end;
        if (slot.is_none() && !resolve_target(target))
            return false;
        if (op != Punctuator::Assign) {
            if (slot.is_some())
                emit(Op::LoadSlot, span, *slot);
            else
                emit(Op::LoadReference, span);
            end = short_circuit(op, span);
            if (end.is_some())
                emit(Op::Drop, span);
        }
        const auto *name = op == Punctuator::Assign || end.is_some()
                               ? script_.identifier_name(assignment.target)
                               : nullptr;
        if (!expression(assignment.value, name))
            return false;
        if (op != Punctuator::Assign && end.is_none())
            emit(Op::Compound, span, operand(op));
        if (slot.is_some())
            emit(Op::StoreSlot, span, *slot);
        else
            emit(Op::StoreReference, span);
        if (end.is_some() && slot.is_none()) {
            const auto stored = emit(Op::Jump, span);
            patch(*end, instructions_.len());
            emit(Op::DropReference, span);
            patch(stored, instructions_.len());
        } else if (end.is_some())
            patch(*end, instructions_.len());
        return true;
    }
    auto conditional(const ExpressionData &data, Span span) -> bool {
        const auto &conditional = data.as_Conditional();
        if (!expression(conditional.condition))
            return false;
        const auto alternate = emit(Op::JumpIfFalse, span);
        if (!expression(conditional.consequent))
            return false;
        const auto end = emit(Op::Jump, span);
        patch(alternate, instructions_.len());
        if (!expression(conditional.alternate))
            return false;
        patch(end, instructions_.len());
        return true;
    }
    auto is_implicit_arguments(const JsString &name) const -> bool {
        return uses_local_slots() && !is_arrow(script_.function(*function_).kind) &&
               name == JsString::from_utf8("arguments"_str);
    }
    auto resolve_name(const JsString &name, Span span) -> bool {
        if (is_implicit_arguments(name))
            return require_binding_context();
        emit(Op::ResolveBinding, span, binding_operand(name));
        return true;
    }
    auto load_name(const JsString &name, Span span, bool for_call, bool allow_unresolvable = false)
        -> bool {
        if (const auto slot = find_slot(name, visible_.len()); slot.is_some()) {
            emit(Op::LoadSlot, span, *slot);
            if (for_call)
                constant(Value{}, span);
            return true;
        }
        if (is_implicit_arguments(name))
            return require_binding_context();
        emit(for_call ? Op::LoadBindingForCall : Op::LoadBinding, span, binding_operand(name),
             allow_unresolvable ? 1 : 0);
        return true;
    }
    auto member_operation(ExpressionId key, Span span, Op op) -> bool {
        const auto &literal = unwrap_parentheses(key);
        if ((op == Op::LoadProperty || op == Op::LoadPropertyForCall ||
             op == Op::ResolveProperty) &&
            literal.data.is_Literal() && literal.data.as_Literal().value.is_String()) {
            const auto index = named_properties_.len();
            named_properties_.push(
                NamedProperty{literal.data.as_Literal().value.as_String().value, span});
            const auto named = op == Op::ResolveProperty ? Op::ResolveNamedProperty
                               : op == Op::LoadProperty  ? Op::LoadNamedProperty
                                                         : Op::LoadNamedPropertyForCall;
            emit(named, literal.span, index);
            return true;
        }
        if (!expression(key))
            return false;
        emit(op, span);
        return true;
    }
    auto property(const ExpressionData &data, Span span, Op op) -> bool {
        const auto &member = data.as_Member();
        return expression(member.base) && member_operation(member.key, span, op);
    }
    auto resolve_target(const Expression &target) -> bool {
        if (target.data.is_Identifier())
            return resolve_name(target.data.as_Identifier().name, target.span);
        if (target.data.is_PrivateMember()) {
            const auto &member = target.data.as_PrivateMember();
            if (!expression(member.base))
                return false;
            emit(Op::ResolvePrivate, target.span, add_constant(Value::String(member.name)));
            return true;
        }
        if (target.data.is_SuperProperty()) {
            if (!require_binding_context())
                return false;
            emit(Op::LoadThis, target.span);
            if (!expression(target.data.as_SuperProperty().key))
                return false;
            emit(Op::ResolveSuper, target.span);
            return true;
        }
        return target.data.is_Member() && property(target.data, target.span, Op::ResolveProperty);
    }
    auto delete_operand(ExpressionId id, Span span) -> bool {
        const auto &target = unwrap_parentheses(id);
        if (target.data.is_OptionalChain())
            return optional_chain(without_parentheses(id), ChainMode::Delete);
        if (target.data.is_Identifier() || target.data.is_Member() ||
            target.data.is_SuperProperty()) {
            if (target_slot(target, visible_.len()).is_some() && !require_binding_context())
                return false;
            if (!resolve_target(target))
                return false;
            emit(Op::DeleteReference, span);
        } else {
            if (target.data.is_PrivateMember() || !expression(id))
                return false;
            emit(Op::Drop, span);
            constant(Value::Boolean(true), span);
        }
        return true;
    }
    auto load_callee(ExpressionId id, const Expression &callee) -> bool {
        if (callee.data.is_Identifier())
            return load_name(callee.data.as_Identifier().name, callee.span, true);
        if (callee.data.is_Member())
            return property(callee.data, callee.span, Op::LoadPropertyForCall);
        if (callee.data.is_OptionalChain())
            return optional_chain(without_parentheses(id), ChainMode::Call);
        if (callee.data.is_PrivateMember() || callee.data.is_SuperProperty()) {
            if (!resolve_target(callee))
                return false;
            emit(Op::ReadReferenceForCall, callee.span);
            return true;
        }
        if (!expression(id))
            return false;
        constant(Value{}, callee.span);
        return true;
    }
    auto invoke_with_arguments(Op op, Span span, slice<ExpressionElement> elements) -> bool {
        bool spread = false;
        for (const auto &argument : elements)
            spread |= argument.spread;
        if (spread)
            emit(Op::BeginArguments, span);
        for (const auto &argument : elements) {
            if (!expression(argument.expression))
                return false;
            if (spread)
                emit(argument.spread ? Op::SpreadArguments : Op::AppendArgument, argument.span);
        }
        emit(op, span, spread ? usize() : elements.len(), spread ? 1 : 0);
        return true;
    }
    auto tail_call(ExpressionId id, Option<usize> link = None()) const -> bool {
        return suspension_mode_ == SuspensionMode::None && function_.is_some() &&
               script_.is_tail_call(*function_, id, link);
    }
    auto call(ExpressionId id, const ExpressionData &data, Span span) -> bool {
        const auto &call = data.as_Call();
        const auto &callee = unwrap_parentheses(call.callee);
        const auto tail = tail_call(id);
        const auto eval = callee.data.is_Identifier() &&
                          callee.data.as_Identifier().name == JsString::from_utf8("eval"_str);
        if (eval &&
            (tail || ((uses_local_slots() || !visible_.is_empty()) && !require_binding_context())))
            return false;
        const auto op = eval ? Op::CallEval : tail ? Op::TailCall : Op::Call;
        return load_callee(call.callee, callee) &&
               invoke_with_arguments(op, span, call.arguments.as_slice());
    }
    auto optional_chain(ExpressionId id, ChainMode mode) -> bool {
        const auto &node = script_.expression(id);
        const auto &chain = node.data.as_OptionalChain();
        auto links = chain.links.as_slice();
        if (links.is_empty())
            return false;
        if (links[usize()].data.is_Call()) {
            if (!load_callee(chain.base, unwrap_parentheses(chain.base)))
                return false;
        } else if (!expression(chain.base)) {
            return false;
        }

        Vec<usize> nullish;
        Vec<usize> nullish_callee;
        for (usize i{}; i < links.len(); ++i) {
            const auto &link = links[i];
            const auto next = i + usize(1);
            const bool last = next == links.len();
            const bool for_call = last ? mode == ChainMode::Call : links[next].data.is_Call();
            const bool deleting = last && mode == ChainMode::Delete;
            if (link.optional) {
                if (link.data.is_Call()) {
                    nullish_callee.push(emit(Op::JumpIfNullishCallee, link.span));
                } else {
                    emit(Op::Dup, link.span);
                    nullish.push(emit(Op::JumpIfNullish, link.span));
                }
            }
            if (link.data.is_Call()) {
                const auto op = last && mode == ChainMode::Value && tail_call(id, Some(usize(i)))
                                    ? Op::TailCall
                                    : Op::Call;
                if (!invoke_with_arguments(op, link.span, link.data.as_Call().arguments.as_slice()))
                    return false;
                if (for_call)
                    constant(Value{}, link.span);
                if (deleting) {
                    emit(Op::Drop, link.span);
                    constant(Value::Boolean(true), link.span);
                }
            } else if (link.data.is_Member()) {
                const auto op = deleting   ? Op::ResolveProperty
                                : for_call ? Op::LoadPropertyForCall
                                           : Op::LoadProperty;
                if (!member_operation(link.data.as_Member().key, link.span, op))
                    return false;
                if (deleting)
                    emit(Op::DeleteReference, link.span);
            } else if (link.data.is_Private() && !deleting) {
                const auto &name = link.data.as_Private().name;
                emit(Op::ResolvePrivate, link.span, add_constant(Value::String(name)));
                emit(for_call ? Op::ReadReferenceForCall : Op::ReadReference, link.span);
            } else {
                return false;
            }
        }

        if (!nullish.is_empty() || !nullish_callee.is_empty()) {
            const auto done = emit(Op::Jump, node.span);
            if (!nullish_callee.is_empty()) {
                for (auto branch : nullish_callee)
                    patch(branch, instructions_.len());
                emit(Op::Drop, node.span);
            }
            for (auto branch : nullish)
                patch(branch, instructions_.len());
            emit(Op::Drop, node.span);
            constant(mode == ChainMode::Delete ? Value::Boolean(true) : Value{}, node.span);
            if (mode == ChainMode::Call)
                constant(Value{}, node.span);
            patch(done, instructions_.len());
        }
        return true;
    }
    auto class_definition(ClassId definition, Span span, const JsString *name,
                          bool property_name = false) -> bool {
        if (!require_binding_context())
            return false;
        if (property_name) {
            emit(Op::CreateClassWithKey, span, definition.index);
            return true;
        }
        unsigned flags{};
        if (name) {
            const auto index = add_constant(Value::String(*name));
            if (index >= usize(u32::MAX.to_primitive()))
                return false;
            flags = static_cast<unsigned>(index.to_primitive()) + 1;
        }
        emit(Op::CreateClass, span, definition.index, flags);
        return true;
    }
    auto array(const ExpressionData &data, Span span) -> bool {
        const auto &elements = data.as_Array().elements;
        bool dense = true;
        for (const auto &element : elements)
            dense &= element.is_some() && !element->spread;
        if (dense) {
            for (const auto &element : elements)
                if (!expression(element->expression))
                    return false;
            emit(Op::MakeArray, span, elements.len());
            return true;
        }
        emit(Op::MakeArray, span);
        for (const auto &element : elements) {
            if (element.is_none()) {
                emit(Op::ArrayHole, span);
                continue;
            }
            if (!expression(element->expression))
                return false;
            emit(element->spread ? Op::SpreadArray : Op::AppendArray, element->span);
        }
        return true;
    }
    auto object(const ExpressionData &data, Span span) -> bool {
        emit(Op::CreateObject, span);
        for (const auto &entry : data.as_Object().entries) {
            if (entry.is_Spread()) {
                const auto &spread = entry.as_Spread();
                if (!expression(spread.expression))
                    return false;
                emit(Op::SpreadObject, spread.span);
                continue;
            }
            const auto &property = entry.as_Property();
            if (!expression(property.key))
                return false;
            emit(Op::ToPropertyKey, script_.expression(property.key).span);
            const auto location = script_.expression(property.value).span;
            if (property.kind == ObjectEntryKind::Method) {
                if (!require_binding_context())
                    return false;
                emit(Op::DefineObjectMethod, location, property.value.index);
                continue;
            }
            const bool prototype = property.kind == ObjectEntryKind::Prototype;
            if (!expression(property.value, nullptr, !prototype))
                return false;
            emit(prototype ? Op::DefineObjectPrototype : Op::DefineObjectProperty, location);
        }
        return true;
    }
    auto template_literal(const ExpressionData &data, Span span) -> bool {
        const auto &literal = data.as_Template();
        if (literal.parts[usize()].cooked.is_none())
            return false;
        constant(Value::String(*literal.parts[usize()].cooked), span);
        for (usize i{}; i < literal.substitutions.len(); ++i) {
            const auto substitution = literal.substitutions[i];
            const auto &part = literal.parts[i + usize(1)];
            if (part.cooked.is_none() || !expression(substitution))
                return false;
            emit(Op::AppendTemplate, script_.expression(substitution).span,
                 add_constant(Value::String(*part.cooked)));
        }
        return true;
    }
    auto tagged_template(ExpressionId id, const ExpressionData &data, Span span) -> bool {
        const auto &tagged = data.as_TaggedTemplate();
        if (!load_callee(tagged.callee, unwrap_parentheses(tagged.callee)))
            return false;
        retains_script_ = true;
        const auto &literal = script_.expression(tagged.literal);
        emit(Op::GetTemplateObject, literal.span, tagged.literal.index);
        const auto &substitutions = literal.data.as_Template().substitutions;
        for (const auto substitution : substitutions)
            if (!expression(substitution))
                return false;
        const bool tail = suspension_mode_ == SuspensionMode::None && function_.is_some() &&
                          script_.is_tail_call(*function_, id);
        emit(tail ? Op::TailCall : Op::Call, span, substitutions.len() + usize(1));
        return true;
    }
    auto expression(ExpressionId id, const JsString *name = nullptr, bool property_name = false)
        -> bool {
        if (depth_ == ParseOptions{}.max_depth)
            return false;
        const Depth depth(depth_);
        const auto &expression_node = script_.expression(id);
        const auto &data = expression_node.data;
        const auto span = expression_node.span;
        switch (data.tag()) {
        case ExpressionData::Tag::InvalidAssignment:
            emit(Op::ThrowInvalidAssignment, span);
            return true;
        case ExpressionData::Tag::RegExp:
            retains_script_ = true;
            emit(Op::CreateRegExp, span, id.index);
            return true;
        case ExpressionData::Tag::Literal:
            if (data.as_Literal().value.is_Object() || data.as_Literal().value.is_Symbol())
                return false;
            constant(data.as_Literal().value, span);
            return true;
        case ExpressionData::Tag::Function: {
            if (!require_binding_context())
                return false;
            if (property_name) {
                emit(Op::CreatePropertyClosure, span, id.index);
                return true;
            }
            unsigned flags{};
            if (name) {
                const auto index = add_constant(Value::String(*name));
                if (index >= usize(u32::MAX.to_primitive()))
                    return false;
                flags = static_cast<unsigned>(index.to_primitive()) + 1;
            }
            emit(Op::CreateClosure, span, id.index, flags);
            return true;
        }
        case ExpressionData::Tag::Identifier:
            return load_name(data.as_Identifier().name, span, false);
        case ExpressionData::Tag::This:
            emit(Op::LoadThis, span);
            return true;
        case ExpressionData::Tag::NewTarget:
            emit(Op::LoadNewTarget, span);
            return true;
        case ExpressionData::Tag::ImportMeta:
            emit(Op::LoadImportMeta, span);
            return true;
        case ExpressionData::Tag::ImportCall: {
            const auto &call = data.as_ImportCall();
            if (!expression(call.specifier))
                return false;
            if (call.options.is_some()) {
                if (!expression(*call.options))
                    return false;
            } else {
                constant(Value{}, span);
            }
            emit(Op::DynamicImport, span, {}, static_cast<unsigned>(call.phase));
            return true;
        }
        case ExpressionData::Tag::Await:
            if ((suspension_mode_ != SuspensionMode::Await &&
                 suspension_mode_ != SuspensionMode::AsyncGenerator) ||
                !expression(data.as_Await().operand))
                return false;
            emit(Op::Await, span);
            return true;
        case ExpressionData::Tag::Yield: {
            const auto &yield = data.as_Yield();
            if (suspension_mode_ != SuspensionMode::Yield &&
                suspension_mode_ != SuspensionMode::AsyncGenerator)
                return false;
            if (yield.operand.is_some()) {
                if (!expression(*yield.operand))
                    return false;
            } else {
                constant(Value{}, span);
            }
            if (!yield.delegate && suspension_mode_ == SuspensionMode::AsyncGenerator)
                emit(Op::Await, span);
            emit(yield.delegate ? Op::YieldStar : Op::Yield, span);
            return true;
        }
        case ExpressionData::Tag::Parenthesized:
            return expression(data.as_Parenthesized().inner, name, property_name);
        case ExpressionData::Tag::Unary: {
            const auto &unary = data.as_Unary();
            const auto &target = unwrap_parentheses(unary.operand);
            if (unary.op == UnaryOperator::Delete)
                return delete_operand(unary.operand, span);
            const auto loaded =
                unary.op == UnaryOperator::TypeOf && target.data.is_Identifier()
                    ? load_name(target.data.as_Identifier().name, target.span, false, true)
                    : expression(unary.operand);
            if (!loaded)
                return false;
            emit(Op::Unary, span, usize(static_cast<unsigned>(unary.op)));
            return true;
        }
        case ExpressionData::Tag::Binary:
            return binary(data, span);
        case ExpressionData::Tag::Relation: {
            const auto &relation = data.as_Relation();
            if (!expression(relation.left) || !expression(relation.right))
                return false;
            emit(Op::Relation, span, usize(static_cast<unsigned>(relation.op)));
            return true;
        }
        case ExpressionData::Tag::Assignment:
            return assign(data, span);
        case ExpressionData::Tag::Destructure: {
            const auto &assignment = data.as_Destructure();
            if (!require_binding_context() || !expression(assignment.value))
                return false;
            emit(Op::Dup, span);
            bind_pattern(assignment.pattern, false, span);
            return true;
        }
        case ExpressionData::Tag::Update: {
            const auto &update = data.as_Update();
            const auto &target = unwrap_parentheses(update.target);
            const auto slot = target_slot(target, visible_.len());
            const auto flags = (update.increment ? 1u : 0u) | (update.prefix ? 2u : 0u);
            if (slot.is_some())
                emit(Op::UpdateSlot, span, *slot, flags);
            else {
                if (!resolve_target(target))
                    return false;
                emit(Op::UpdateReference, span, {}, flags);
            }
            return true;
        }
        case ExpressionData::Tag::Conditional:
            return conditional(data, span);
        case ExpressionData::Tag::Member:
            return property(data, span, Op::LoadProperty);
        case ExpressionData::Tag::OptionalChain:
            return optional_chain(id, ChainMode::Value);
        case ExpressionData::Tag::PrivateMember:
        case ExpressionData::Tag::SuperProperty:
            if (!resolve_target(expression_node))
                return false;
            emit(Op::ReadReference, span);
            return true;
        case ExpressionData::Tag::PrivateIn: {
            const auto &test = data.as_PrivateIn();
            if (!expression(test.object))
                return false;
            emit(Op::PrivateIn, span, add_constant(Value::String(test.name)));
            return true;
        }
        case ExpressionData::Tag::Call:
            return call(id, data, span);
        case ExpressionData::Tag::SuperCall: {
            if (!require_binding_context())
                return false;
            emit(Op::PrepareSuperCall, span);
            const auto &call = data.as_SuperCall();
            return invoke_with_arguments(Op::SuperCall, span, call.arguments.as_slice());
        }
        case ExpressionData::Tag::New: {
            const auto &creation = data.as_New();
            return expression(creation.callee) &&
                   invoke_with_arguments(Op::Construct, span, creation.arguments.as_slice());
        }
        case ExpressionData::Tag::Array:
            return array(data, span);
        case ExpressionData::Tag::Object:
            return object(data, span);
        case ExpressionData::Tag::Template:
            return template_literal(data, span);
        case ExpressionData::Tag::TaggedTemplate:
            return tagged_template(id, data, span);
        case ExpressionData::Tag::Class:
            return class_definition(data.as_Class().definition, span, name, property_name);
        default:
            return false;
        }
    }

    auto begin_resources(const ScopeInfo &scope) -> bool {
        const auto kind = scope.resource_kind();
        if (!kind)
            return false;
        const auto slot = slots_.len();
        slots_.push(Slot{JsString{}, SlotKind::Var});
        resources_.push(
            ResourceScope{instructions_.len(), slot, *kind == DeclarationKind::AwaitUsing});
        ++finally_depth_;
        return true;
    }
    void register_resource(DeclarationKind kind, Span span) {
        if (!is_resource_binding(kind))
            return;
        const auto &scope = resources_[resources_.len() - usize(1)];
        const auto flags =
            unsigned(scope.asynchronous) | (unsigned(kind == DeclarationKind::AwaitUsing) << 1);
        emit(Op::AddResource, span, scope.slot, flags);
    }
    auto end_resources(bool active, Span span) -> bool {
        if (!active)
            return true;
        const auto scope = resources_.pop().unwrap();
        auto leave = leave_with_completion(completion_, span);
        if (!leave)
            return false;
        const auto cleanup = instructions_.len();
        emit(Op::DisposeResources, span, scope.slot, unsigned(scope.asynchronous));
        emit(Op::EndFinally, span);
        const auto end = instructions_.len();
        handlers_.push(ExceptionHandler{scope.start, cleanup, cleanup, end});
        patch(*leave, end);
        --finally_depth_;
        return true;
    }
    auto declaration(const StatementData &data, Span span) -> bool {
        const auto &variable = data.as_Variable();
        if (variable.kind == DeclarationKind::Import)
            return false;
        const bool is_var = variable.kind == DeclarationKind::Var;
        for (const auto &declaration : variable.declarations) {
            if (is_var && declaration.initializer.is_none())
                continue;
            const auto &pattern = script_.pattern(declaration.pattern).data;
            const auto *name_hint = script_.binding_identifier(declaration.pattern);
            if (!pattern.is_Target() || (!is_var && managed_scopes_)) {
                if (!require_binding_context())
                    return false;
                if (declaration.initializer.is_some()) {
                    if (!expression(*declaration.initializer, name_hint))
                        return false;
                } else {
                    constant(Value{}, span);
                }
                register_resource(variable.kind, declaration.span);
                bind_pattern(declaration.pattern, !is_var, span);
                continue;
            }
            const auto &target = unwrap_parentheses(pattern.as_Target().expression);
            if (!target.data.is_Identifier())
                return false;
            const auto &name = target.data.as_Identifier().name;
            const auto slot = find_slot(name, visible_.len());
            if (slot.is_none() &&
                (uses_local_slots() || !is_var || !resolve_name(name, target.span)))
                return false;
            if (declaration.initializer.is_some()) {
                if (!expression(*declaration.initializer, name_hint))
                    return false;
            } else {
                constant(Value{}, span);
            }
            register_resource(variable.kind, declaration.span);
            if (slot.is_some())
                emit(is_var ? Op::StoreSlot : Op::InitSlot, span, *slot);
            else
                emit(Op::StoreReference, span);
            if (is_var)
                emit(Op::Drop, span);
        }
        return true;
    }
    auto statements(slice<StatementId> body) -> bool {
        for (const auto id : body)
            if (!statement(id))
                return false;
        return true;
    }
    void push_control(Vec<JsString> labels, ControlKind kind) {
        controls_.push(
            Control{visible_.len(), finally_depth_, completion_, rstd::move(labels), kind, {}, {}});
    }
    void finish_exits(Vec<ControlExit> &exits, Option<usize> target, bool fallthrough) {
        Option<usize> skip;
        for (auto &exit : exits) {
            if (exit.reset.is_empty())
                continue;
            const auto span = instructions_[exit.branch].span;
            if (fallthrough && skip.is_none())
                skip = Some(emit(Op::Jump, span));
            patch(exit.branch, instructions_.len());
            for (auto slot : exit.reset)
                emit(Op::ResetSlot, span, slot);
            exit.branch = emit(Op::Jump, span);
        }
        if (skip.is_some())
            patch(*skip, instructions_.len());
        for (const auto &exit : exits)
            patch(exit.branch, target.is_some() ? *target : instructions_.len());
    }
    void finish_control(Option<usize> continue_at = None()) {
        auto control = controls_.pop().unwrap();
        finish_exits(control.continues, continue_at, true);
        finish_exits(control.breaks, None(), true);
    }
    auto control_jump(bool break_, const Option<JsString> &target, Span span) -> bool {
        for (auto i = controls_.len(); i != usize();) {
            auto &control = controls_[--i];
            const bool iteration =
                control.kind == ControlKind::Loop || control.kind == ControlKind::Iterator;
            bool matches =
                target.is_none() && (iteration || (break_ && control.kind == ControlKind::Switch));
            if (target.is_some())
                for (const auto &label : control.labels)
                    matches |= label == *target;
            if (!matches || (!break_ && !iteration))
                continue;
            auto &branches = break_ ? control.breaks : control.continues;
            if (control.finally_depth == finally_depth_ && control.completion == completion_ &&
                (!break_ || control.kind != ControlKind::Iterator)) {
                reset_slots(control.scope_size, span);
                branches.push(ControlExit{emit(Op::Jump, span), {}});
            } else {
                auto leave = leave_with_completion(control.completion, span);
                if (leave.is_none())
                    return false;
                Vec<usize> reset;
                for (auto slot = visible_.len(); slot > control.scope_size;)
                    reset.push(usize(visible_[--slot]));
                branches.push(ControlExit{*leave, rstd::move(reset)});
            }
            return true;
        }
        return false;
    }
    auto conditional_loop(const StatementData &data, Span span, Vec<JsString> labels = {}) -> bool {
        const auto &loop = data.as_Loop();
        const auto outer = begin_loop_completion(span);
        push_control(rstd::move(labels), ControlKind::Loop);
        const auto begin = instructions_.len();
        if (loop.do_first && !statement(loop.body))
            return false;
        const auto test_at = instructions_.len();
        if (!expression(loop.test))
            return false;
        const auto end = emit(Op::JumpIfFalse, span);
        if (!loop.do_first && !statement(loop.body))
            return false;
        emit(Op::Jump, span, begin);
        patch(end, instructions_.len());
        finish_control(Some(usize(test_at)));
        end_loop_completion(outer, span);
        return true;
    }
    auto for_loop(const StatementData &data, Span span, Vec<JsString> labels = {}) -> bool {
        const auto &loop = data.as_For();
        const auto outer = scope_mark();
        if (!enter_scope(loop.scope, span))
            return false;
        const bool dispose = begin_resources(script_.scope(loop.scope));
        const bool per_iteration = loop.per_iteration && scope_depth_ > outer.depth;
        const auto outer_completion = completion_;
        completion_ = None();
        if (loop.initializer.is_some() && !statement(*loop.initializer))
            return false;
        if (per_iteration)
            emit(Op::NextIteration, span, loop.scope.index);
        completion_ = outer_completion;
        begin_loop_completion(span);
        push_control(rstd::move(labels), ControlKind::Loop);
        const auto test_at = instructions_.len();
        Option<usize> end;
        if (loop.test.is_some()) {
            if (!expression(*loop.test))
                return false;
            end = Some(emit(Op::JumpIfFalse, span));
        }
        if (!statement(loop.body))
            return false;
        const auto update_at = instructions_.len();
        if (per_iteration)
            emit(Op::NextIteration, span, loop.scope.index);
        if (loop.update.is_some()) {
            if (!expression(*loop.update))
                return false;
            emit(Op::Drop, span);
        }
        emit(Op::Jump, span, test_at);
        if (end.is_some())
            patch(*end, instructions_.len());
        finish_control(Some(usize(update_at)));
        if (!end_resources(dispose, span))
            return false;
        leave_scope(outer, span);
        end_loop_completion(outer_completion, span);
        return true;
    }
    auto bind_iteration(const ForBinding &binding, usize iterator, Span span) -> bool {
        const bool declaration = binding.is_Declaration();
        const auto id =
            declaration ? binding.as_Declaration().pattern : binding.as_Assignment().pattern;
        const auto &pattern = script_.pattern(id);
        const bool initialize =
            declaration && binding.as_Declaration().kind != DeclarationKind::Var;
        if (!pattern.data.is_Target() || (initialize && managed_scopes_)) {
            if (!require_binding_context())
                return false;
            emit(Op::IteratorValue, span, iterator);
            if (initialize)
                register_resource(binding.as_Declaration().kind, span);
            bind_pattern(id, initialize, span);
            return true;
        }
        const auto &target = unwrap_parentheses(pattern.data.as_Target().expression);
        const auto slot = target_slot(target, visible_.len());
        if (slot.is_none() && (initialize || !resolve_target(target)))
            return false;
        emit(Op::IteratorValue, span, iterator);
        if (initialize)
            register_resource(binding.as_Declaration().kind, span);
        if (slot.is_some())
            emit(initialize ? Op::InitSlot : Op::StoreSlot, span, *slot);
        else
            emit(Op::StoreReference, span);
        if (!initialize)
            emit(Op::Drop, span);
        return true;
    }
    auto for_each_loop(const StatementData &data, Span span, Vec<JsString> labels = {}) -> bool {
        const bool enumerates = data.is_ForIn();
        const auto mode = enumerates                     ? IterationMode::PropertyNames
                          : data.as_ForOf().asynchronous ? IterationMode::Async
                                                         : IterationMode::Sync;
        if (iterator_slots_ == u32::MAX.to_primitive() ||
            (mode == IterationMode::Async && suspension_mode_ != SuspensionMode::Await &&
             suspension_mode_ != SuspensionMode::AsyncGenerator))
            return false;
        const auto scope = enumerates ? data.as_ForIn().scope : data.as_ForOf().scope;
        const auto source = enumerates ? data.as_ForIn().object : data.as_ForOf().iterable;
        const auto &binding = enumerates ? data.as_ForIn().binding : data.as_ForOf().binding;
        const auto body = enumerates ? data.as_ForIn().body : data.as_ForOf().body;
        const auto outer = scope_mark();
        const bool environment = managed_scopes_ && !script_.scope(scope).lexical_names.is_empty();
        if (environment)
            enter_environment(Op::EnterScope, scope.index, span, 1);
        else if (!enter_scope(scope, span, true))
            return false;
        if (!expression(source))
            return false;
        if (environment)
            leave_environment(span);
        const auto iterator = iterator_slots_++;
        emit(Op::IteratorOpen, span, usize(iterator), static_cast<unsigned>(mode));
        const auto outer_completion = begin_loop_completion(span);
        ++finally_depth_;
        push_control(rstd::move(labels), ControlKind::Iterator);
        const auto start = instructions_.len();
        reset_slots(outer.slots, span);
        const auto done = emit(Op::IteratorStep, span, {}, iterator);
        if (environment)
            enter_environment(Op::EnterScope, scope.index, span);
        const bool dispose = begin_resources(script_.scope(scope));
        if (!bind_iteration(binding, usize(iterator), span) || !statement(body) ||
            !end_resources(dispose, span))
            return false;
        if (environment)
            leave_environment(span);
        emit(Op::Jump, span, start);
        auto control = controls_.pop().unwrap();
        finish_exits(control.continues, Some(usize(start)), false);
        patch(done, instructions_.len());
        auto exhausted = leave_with_completion(completion_, span);
        if (exhausted.is_none())
            return false;
        const auto cleanup = instructions_.len();
        emit(Op::IteratorClose, span, usize(iterator));
        emit(Op::EndFinally, span);
        handlers_.push(ExceptionHandler{start, cleanup, cleanup, instructions_.len()});
        --finally_depth_;
        finish_exits(control.breaks, None(), false);
        patch(*exhausted, instructions_.len());
        leave_scope(outer, span);
        end_loop_completion(outer_completion, span);
        return true;
    }
    auto switch_statement(const StatementData &data, Span span, Vec<JsString> labels = {}) -> bool {
        const auto &selection = data.as_Switch();
        if (!expression(selection.value))
            return false;
        const auto outer = scope_mark();
        if (!enter_scope(selection.scope, span))
            return false;
        const auto outer_completion = begin_loop_completion(span);
        push_control(rstd::move(labels), ControlKind::Switch);

        Vec<Option<usize>> cases;
        bool has_default = false;
        for (const auto &clause : selection.clauses) {
            if (clause.test.is_none()) {
                has_default = true;
                cases.push(None());
                continue;
            }
            const auto test_span = script_.expression(*clause.test).span;
            emit(Op::Dup, test_span);
            if (!expression(*clause.test))
                return false;
            emit(Op::Binary, test_span, operand(Punctuator::StrictEqual));
            const auto unmatched = emit(Op::JumpIfFalse, test_span);
            emit(Op::Drop, test_span);
            cases.push(Some(emit(Op::Jump, test_span)));
            patch(unmatched, instructions_.len());
        }
        emit(Op::Drop, span);
        const auto unmatched = emit(Op::Jump, span);
        for (usize i{}; i < selection.clauses.len(); ++i) {
            if (cases[i].is_some())
                patch(*cases[i], instructions_.len());
            else
                patch(unmatched, instructions_.len());
            if (!statements(selection.clauses[i].body.as_slice()))
                return false;
        }
        finish_control();
        if (!has_default)
            patch(unmatched, instructions_.len());
        leave_scope(outer, span);
        end_loop_completion(outer_completion, span);
        return true;
    }
    auto with_statement(const StatementData &data, Span span) -> bool {
        const auto &with = data.as_With();
        if (!require_binding_context() || !expression(with.object))
            return false;
        enter_environment(Op::EnterWith, {}, span);
        clear_completion(span);
        if (!statement(with.body))
            return false;
        leave_environment(span);
        return true;
    }
    auto labeled_statement(const Statement &labeled) -> bool {
        Vec<JsString> labels;
        const auto *node = &labeled;
        StatementId body{};
        while (node->data.is_Label()) {
            const auto &label = node->data.as_Label();
            labels.push(JsString(label.name));
            body = label.body;
            node = &script_.statement(body);
        }
        if (node->data.is_Loop())
            return conditional_loop(node->data, node->span, rstd::move(labels));
        if (node->data.is_For())
            return for_loop(node->data, node->span, rstd::move(labels));
        if (node->data.is_ForIn() || node->data.is_ForOf())
            return for_each_loop(node->data, node->span, rstd::move(labels));
        if (node->data.is_Switch())
            return switch_statement(node->data, node->span, rstd::move(labels));
        push_control(rstd::move(labels), ControlKind::Label);
        if (!statement(body))
            return false;
        finish_control();
        return true;
    }
    auto if_statement(const StatementData &data, Span span) -> bool {
        const auto &condition = data.as_If();
        if (!expression(condition.test))
            return false;
        clear_completion(span);
        const auto when_false = emit(Op::JumpIfFalse, span);
        if (!statement(condition.consequent))
            return false;
        if (condition.alternate.is_none()) {
            patch(when_false, instructions_.len());
            return true;
        }
        const auto end = emit(Op::Jump, span);
        patch(when_false, instructions_.len());
        if (!statement(*condition.alternate))
            return false;
        patch(end, instructions_.len());
        return true;
    }
    void clear_protected_slots(usize first_slot, Span span) {
        for (auto slot = first_slot; slot < slots_.len(); ++slot) {
            if (slots_[slot].kind == SlotKind::Var) {
                constant(Value{}, span);
                emit(Op::StoreSlot, span, slot);
                emit(Op::Drop, span);
            } else {
                emit(Op::ResetSlot, span, slot);
            }
        }
    }
    auto catch_statement(const CatchClause &handler, usize start, usize end, usize first_slot,
                         Span span) -> bool {
        if (start == end)
            return true;
        const auto skip = emit(Op::Jump, span);
        handlers_.push(ExceptionHandler{start, end, instructions_.len()});
        clear_protected_slots(first_slot, span);
        clear_completion(span);
        const auto outer = scope_mark();
        if (handler.parameter.is_some()) {
            const auto &pattern = script_.pattern(*handler.parameter);
            if (managed_scopes_ || !pattern.data.is_Target() ||
                pattern.bound_names.len() != usize(1)) {
                if (!require_binding_context())
                    return false;
                enter_environment(Op::EnterCatch, handler.parameter->index, pattern.span);
                bind_pattern(*handler.parameter, true, pattern.span);
            } else {
                const auto &binding = pattern.bound_names[usize{}];
                const auto slot = slots_.len();
                add_slot(binding.name, SlotKind::Let);
                emit(Op::ResetSlot, binding.span, slot);
                emit(Op::InitSlot, binding.span, slot);
            }
        } else {
            emit(Op::Drop, span);
        }
        if (!statement(handler.body))
            return false;
        leave_scope(outer, span);
        patch(skip, instructions_.len());
        return true;
    }
    auto try_statement(const StatementData &data, Span span) -> bool {
        const auto &attempt = data.as_Try();
        clear_completion(span);
        const auto start = instructions_.len();
        const auto first_slot = slots_.len();
        if (attempt.finalizer.is_some())
            ++finally_depth_;
        if (!statement(attempt.body))
            return false;
        const auto try_end = instructions_.len();
        if (attempt.handler.is_some() &&
            !catch_statement(*attempt.handler, start, try_end, first_slot, span))
            return false;
        if (attempt.finalizer.is_none())
            return true;
        const auto outer_completion = completion_;
        auto leave = leave_with_completion(outer_completion, span);
        if (leave.is_none())
            return false;
        const auto cleanup = instructions_.len();
        clear_protected_slots(first_slot, span);
        if (outer_completion.is_some()) {
            completion_ = Some(new_completion_slot());
            clear_completion(span);
        }
        if (!statement(*attempt.finalizer))
            return false;
        clear_completion(span);
        emit(Op::EndFinally, span);
        const auto after = instructions_.len();
        handlers_.push(ExceptionHandler{start, cleanup, cleanup, after});
        patch(*leave, after);
        completion_ = outer_completion;
        --finally_depth_;
        return true;
    }
    auto statement(StatementId id) -> bool {
        if (depth_ == ParseOptions{}.max_depth)
            return false;
        const Depth depth(depth_);
        const auto &statement_node = script_.statement(id);
        const auto &data = statement_node.data;
        const auto span = statement_node.span;
        switch (data.tag()) {
        case StatementData::Tag::Empty:
            return true;
        case StatementData::Tag::Expression:
            if (!expression(data.as_Expression().expression))
                return false;
            store_completion(span);
            return true;
        case StatementData::Tag::ExportDefault: {
            const auto name = JsString::from_utf8("default"_str);
            if (!expression(data.as_ExportDefault().expression, &name))
                return false;
            emit(Op::InitializeName, span,
                 add_constant(Value::String(default_export_binding_name())));
            return true;
        }
        case StatementData::Tag::Variable:
            return declaration(data, span);
        case StatementData::Tag::Block: {
            const auto &block = data.as_Block();
            const auto outer = scope_mark();
            if (!enter_scope(block.scope, span))
                return false;
            const bool dispose = begin_resources(script_.scope(block.scope));
            if (!statements(block.body.as_slice()) || !end_resources(dispose, span))
                return false;
            leave_scope(outer, span);
            return true;
        }
        case StatementData::Tag::Return:
            if (function_.is_none())
                return false;
            if (data.as_Return().value.is_some()) {
                if (!expression(*data.as_Return().value))
                    return false;
                if (suspension_mode_ == SuspensionMode::AsyncGenerator)
                    emit(Op::Await, span);
            } else
                constant(Value{}, span);
            emit(Op::Return, span);
            return true;
        case StatementData::Tag::Throw:
            if (!expression(data.as_Throw().value))
                return false;
            emit(Op::Throw, span);
            return true;
        case StatementData::Tag::If:
            return if_statement(data, span);
        case StatementData::Tag::Loop:
            return conditional_loop(data, span);
        case StatementData::Tag::For:
            return for_loop(data, span);
        case StatementData::Tag::ForIn:
        case StatementData::Tag::ForOf:
            return for_each_loop(data, span);
        case StatementData::Tag::Switch:
            return switch_statement(data, span);
        case StatementData::Tag::With:
            return with_statement(data, span);
        case StatementData::Tag::Try:
            return try_statement(data, span);
        case StatementData::Tag::Label:
            return labeled_statement(statement_node);
        case StatementData::Tag::Break:
            return control_jump(true, data.as_Break().target, span);
        case StatementData::Tag::Continue:
            return control_jump(false, data.as_Continue().target, span);
        case StatementData::Tag::Class: {
            const auto definition = data.as_Class().definition;
            if (!class_definition(definition, span, nullptr))
                return false;
            const auto &name = *script_.class_info(definition).name;
            emit(Op::InitializeName, span, add_constant(Value::String(name)));
            return true;
        }
        case StatementData::Tag::Function:
            if (managed_scopes_) {
                const auto &fn = script_.function(data.as_Function().function);
                if (fn.block_binding != BlockBinding::None)
                    emit(Op::CopyBlockFunction, span, add_constant(Value::String(*fn.name)),
                         fn.block_binding == BlockBinding::Script);
                return true;
            }
            if (!uses_local_slots())
                for (const auto &declaration : root_scope().functions)
                    if (declaration.function.index == data.as_Function().function.index)
                        return true;
            return false;
        default:
            return false;
        }
    }

    auto finish(bool generator_parameters = false) -> Option<Assembly> {
        return Some(Assembly{rstd::move(instructions_), rstd::move(constants_), rstd::move(slots_),
                             rstd::move(handlers_), rstd::move(named_properties_),
                             rstd::move(binding_names_), usize(iterator_slots_), managed_scopes_,
                             retains_script_, generator_parameters});
    }

    auto can_compile_script_scope() -> bool {
        if (managed_scopes_)
            return true;
        const auto &scope = script_.global_scope();
        if (!script_.is_module())
            return scope.lexical_names.is_empty() || require_binding_context();
        // A linked module already owns its imports and hoisted function bindings.
        for (const auto &binding : scope.lexical_names) {
            if (binding.kind == DeclarationKind::Import)
                continue;
            bool function = false;
            for (const auto &declaration : scope.functions)
                function |= declaration.name == binding.name;
            if (binding.kind != DeclarationKind::Let || !function)
                return require_binding_context();
        }
        return true;
    }

    auto layout_slots(const FunctionInfo &function, const ScopeInfo &scope) -> bool {
        for (const auto &parameter : function.parameters) {
            const auto &pattern = script_.pattern(parameter.pattern);
            if (!pattern.data.is_Target() || pattern.bound_names.len() != usize(1) ||
                parameter.rest || parameter.initializer.is_some())
                return false;
            const auto &name = pattern.bound_names[usize{}].name;
            if (find_slot(name, visible_.len()).is_some())
                return false;
            add_slot(name, SlotKind::Parameter);
        }
        for (const auto &binding : scope.var_names) {
            if (find_slot(binding.name, visible_.len()).is_none()) {
                if (is_implicit_arguments(binding.name))
                    return false;
                add_slot(binding.name, SlotKind::Var);
            }
        }
        return enter_scope(function.scope, function.span);
    }
    auto layout_generator_bindings(const FunctionInfo &function, const ScopeInfo &scope) -> bool {
        if (retains_script_ || !slots_.is_empty() || !function.strict ||
            !function.can_bind_parameters_directly() || !scope.functions.is_empty() ||
            !scope.var_names.is_empty() || (!managed_scopes_ && !scope.lexical_names.is_empty()))
            return false;
        // Managed scopes need the verified control edges and capture analysis.
        if (managed_scopes_)
            return true;
        if (function.parameter_names.is_empty())
            return false;
        // Only read-only parameters can replace the entire function environment.
        for (const auto &ins : instructions_) {
            switch (ins.op) {
            case Op::LoadThis:
            case Op::LoadNewTarget:
            case Op::LoadName:
            case Op::LoadNameForCall:
            case Op::ResolveName:
            case Op::ResolveBinding:
            case Op::LoadBindingForCall:
            case Op::CallEval:
                return false;
            default:
                break;
            }
        }
        Vec<usize> indices;
        const auto &parameters = function.parameter_names;
        for (const auto &name : binding_names_) {
            usize index{};
            while (index < parameters.len() && parameters[index].name != name)
                ++index;
            if (index == parameters.len())
                return false;
            indices.push(usize(index));
        }
        for (const auto &parameter : parameters)
            slots_.push(Slot{JsString(parameter.name), SlotKind::Parameter});
        for (auto &ins : instructions_) {
            if (ins.op == Op::LoadBinding) {
                ins.op = Op::LoadParameterBinding;
                ins.operand = indices[ins.operand];
                ins.flags = 0;
            }
        }
        binding_names_.clear();
        return true;
    }

    auto field_initializer(const FunctionInfo &function) -> bool {
        const auto initializer = *function.initializer;
        const auto &target = unwrap_parentheses(initializer).data;
        const bool named = target.is_Class() || target.is_Function();
        if (named) {
            slots_.push(Slot{JsString{}, SlotKind::Parameter});
            emit(Op::LoadSlot, function.span);
        }
        if (!expression(initializer, nullptr, named))
            return false;
        if (named) {
            emit(Op::Swap, function.span);
            emit(Op::Drop, function.span);
        }
        emit(Op::Return, function.span);
        return true;
    }

    static auto suspension_mode(const Script &script, Option<FunctionId> function)
        -> SuspensionMode {
        if (function.is_none())
            return script.has_top_level_await() ? SuspensionMode::Await : SuspensionMode::None;
        switch (script.function(*function).kind) {
        case FunctionKind::Async:
        case FunctionKind::AsyncMethod:
        case FunctionKind::AsyncArrow:
            return SuspensionMode::Await;
        case FunctionKind::Generator:
        case FunctionKind::GeneratorMethod:
            return SuspensionMode::Yield;
        case FunctionKind::AsyncGenerator:
        case FunctionKind::AsyncGeneratorMethod:
            return SuspensionMode::AsyncGenerator;
        default:
            return SuspensionMode::None;
        }
    }

    static auto needs_environment(const Script &script, Option<FunctionId> id, bool managed,
                                  SuspensionMode suspension) -> bool {
        if (id.is_none())
            return false;
        const auto &fn = script.function(*id);
        return managed || !script.scope(fn.scope).functions.is_empty() || !fn.simple_parameters ||
               fn.has_parameter_expressions || fn.kind == FunctionKind::ClassConstructor ||
               fn.kind == FunctionKind::FieldInitializer || suspension != SuspensionMode::None;
    }

    BodyCompiler(const Script &script, Option<FunctionId> function, bool managed_scopes = false)
        : script_(script), function_(function), suspension_mode_(suspension_mode(script, function)),
          function_environment_(
              needs_environment(script, function, managed_scopes, suspension_mode_)),
          managed_scopes_(managed_scopes) {}

    auto compile_function(bool optimize) -> Option<Assembly> {
        const auto &function = script_.function(*function_);
        if (function.kind == FunctionKind::DefaultClassConstructor)
            return None();
        if (function.kind == FunctionKind::FieldInitializer) {
            if (!field_initializer(function))
                return None();
            return finish();
        }
        const auto &scope = root_scope();
        if (function_environment_ && !scope.lexical_names.is_empty() && !require_binding_context())
            return None();
        if (uses_local_slots() && !layout_slots(function, scope))
            return None();
        const bool dispose = begin_resources(scope);
        if (!statements(function.body.as_slice()) || !end_resources(dispose, function.span))
            return None();
        constant(Value{}, function.span);
        emit(Op::Return, function.span);
        const bool local = optimize && suspension_mode_ == SuspensionMode::Yield &&
                           layout_generator_bindings(function, scope);
        return finish(local);
    }

    auto compile_script() -> Option<Assembly> {
        if (!can_compile_script_scope())
            return None();
        completion_ = Some(new_completion_slot());
        const auto end = script_.source().text().length();
        const Span end_span{end, end};
        const bool dispose = begin_resources(root_scope());
        if (!statements(script_.statements()) || !end_resources(dispose, end_span))
            return None();
        emit(Op::LoadSlot, end_span, *completion_);
        emit(Op::Return, end_span);
        return finish();
    }

  public:
    static auto lower(const Script &script, Option<FunctionId> function, bool optimize)
        -> Option<Assembly> {
        BodyCompiler compiler(script, function);
        auto body =
            function.is_some() ? compiler.compile_function(optimize) : compiler.compile_script();
        if (!compiler.retry_environments_)
            return body;
        BodyCompiler managed(script, function, true);
        return function.is_some() ? managed.compile_function(optimize) : managed.compile_script();
    }

    static auto assemble(const Script &script, Option<FunctionId> function, bool optimize,
                         Option<Assembly> assembly) -> Result<Option<Rc<Code>>, Diagnostic> {
        if (assembly.is_none())
            return Ok(None<Rc<Code>>());
        auto &input = *assembly;
        const auto mode = suspension_mode(script, function);
        const auto environment = needs_environment(script, function, input.managed_scopes, mode);
        if ((input.generator_parameters && (!optimize || mode != SuspensionMode::Yield)) ||
            (function.is_some() &&
             script.function(*function).kind == FunctionKind::DefaultClassConstructor))
            return Err(invalid(script.source(), {}, "incompatible bytecode body"_str));
        auto code = Code::create(
            script.source().clone(), rstd::move(input.instructions), rstd::move(input.constants),
            rstd::move(input.slots), optimize, environment, rstd::move(input.handlers), mode,
            input.iterator_slots,
            input.managed_scopes || input.retains_script ? Some(Script(script)) : None<Script>(),
            rstd::move(input.named_properties), rstd::move(input.binding_names));
        if (code.is_err())
            return Err(code.unwrap_err());
        auto body = code.unwrap();
        if (optimize && input.managed_scopes && function.is_some() &&
            body->needs_function_environment() && mode == SuspensionMode::None) {
            const auto &fn = script.function(*function);
            body.get()->set_capture_layout(CaptureLayout::create(fn, script.scope(fn.scope)),
                                           fn.kind == FunctionKind::Ordinary || is_arrow(fn.kind) ||
                                               fn.kind == FunctionKind::Method);
        }
        if (input.generator_parameters)
            body.get()->stores_generator_parameters_ =
                !input.managed_scopes ||
                body.get()->layout_generator_scopes(script.function(*function));
        return Ok(Some(rstd::move(body)));
    }
};

} // namespace vecjs::bytecode

export namespace vecjs::bytecode {

auto compile(const Script &script, FunctionId function, bool optimize = true)
    -> Result<Option<Rc<Code>>, Diagnostic> {
    Option<FunctionId> id = Some(FunctionId(function));
    return BodyCompiler::assemble(script, id, optimize, BodyCompiler::lower(script, id, optimize));
}

auto compile_script(const Script &script, bool optimize = true)
    -> Result<Option<Rc<Code>>, Diagnostic> {
    return BodyCompiler::assemble(script, None(), optimize,
                                  BodyCompiler::lower(script, None(), optimize));
}

} // namespace vecjs::bytecode
