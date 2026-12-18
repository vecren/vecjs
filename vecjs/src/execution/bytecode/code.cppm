module;
#include <rstd/macro.hpp>

export module vecjs:execution.bytecode.code;
export import :parse.ast;
export import :core.value.core;
import :core.object;
import :execution.environment.record;
import :core.value.number;
import :execution.operators.number;
import rstd;

using ::alloc::boxed::Box;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::bytecode {

enum class Op {
    Constant,
    LoadName,
    LoadProperty,
    LoadNamedProperty,
    LoadNameForCall,
    LoadPropertyForCall,
    LoadNamedPropertyForCall,
    LoadThis,
    LoadNewTarget,
    ResolveName,
    ResolveProperty,
    ResolveNamedProperty,
    LoadReference,
    StoreReference,
    DeleteReference,
    UpdateReference,
    MakeArray,
    Call,
    CallEval,
    Construct,
    TailCall,
    LoadSlot,
    StoreSlot,
    InitSlot,
    ResetSlot,
    UpdateSlot,
    Drop,
    Dup,
    Swap,
    Unary,
    Binary,
    Relation,
    Compound,
    Jump,
    JumpIfFalse,
    JumpIfNullish,
    JumpIfNullishCallee,
    Leave,
    EndFinally,
    IteratorOpen,
    IteratorStep,
    IteratorValue,
    IteratorClose,
    AddResource,
    DisposeResources,
    EnterScope,
    EnterCatch,
    EnterWith,
    NextIteration,
    ExitScope,
    BindPattern,
    CreateClosure,
    LoadImportMeta,
    DynamicImport,
    InitializeName,
    CopyBlockFunction,
    ThrowInvalidAssignment,
    CreatePropertyClosure,
    BeginArguments,
    AppendArgument,
    SpreadArguments,
    AppendArray,
    ArrayHole,
    SpreadArray,
    CreateObject,
    ToPropertyKey,
    DefineObjectProperty,
    DefineObjectPrototype,
    DefineObjectMethod,
    SpreadObject,
    AppendTemplate,
    GetTemplateObject,
    CreateRegExp,
    CreateClass,
    CreateClassWithKey,
    ResolvePrivate,
    PrivateIn,
    ResolveSuper,
    ReadReference,
    ReadReferenceForCall,
    DropReference,
    PrepareSuperCall,
    SuperCall,
    Await,
    Yield,
    YieldStar,
    Return,
    Throw,
    LoadBinding,
    LoadBindingForCall,
    ResolveBinding,
    UpdateSlotLoop,
    AddSlotConstantDrop,
    CompareJumpIfFalse,
    StoreSlotDrop,
    DiscardCompletion,
    StoreReferenceDrop,
    UpdateSlotDrop,
    ResolveBindingUpdateDrop,
    ResolveBindingUpdate,
    ResolveBindingUpdateDiscard,
    CompareSlotJumpIfFalse,
    BinaryConstant,
    BinaryInt32,
    LoadBindingNumber,
    LoadSlotNumber,
    CallRepeated,
    LoadSlotMethod,
    LoadSlotCall,
    LoadBindingProperty,
    LoadBindingMethod,
    LoadSlotProperty,
    AdvanceIteration,
    LoadBindingReference,
    LoadParameterBinding,
    LoadSlotElement,
    CallProperty,
    CreateObjectStores,
    LoadBindingSlot,
    LoadBindingSlotNumber,
    InitBindingSlot,
    UpdateBindingSlot,
    ResetScopeSlots,
    LocalIteration,
    LoadBindingSlotForCall,
    LoadOuterBinding,
    LoadOuterBindingForCall,
};

struct Instruction {
    Op op;
    usize operand{};
    Span span{};
    unsigned flags{};
    unsigned scope_depth{};
};

struct Operation {
    static constexpr unsigned store_width = 5;
    static constexpr unsigned update_bits = 2;
    static constexpr unsigned store_local = 1;
    static constexpr unsigned initial_field = 1;
    static constexpr unsigned direct_binding_store = 1;
    static constexpr unsigned direct_element_store = 1;
    static constexpr unsigned store_named_input = 1;
    static constexpr unsigned delete_named = 2;
    static constexpr unsigned binding_store_loop = 8;
    static constexpr unsigned accumulation_loop = 4;
    static constexpr unsigned element_store_loop = 16;
    static constexpr unsigned element_accumulation_loop = 32;
    static constexpr unsigned reuse_iteration = 1;
    static constexpr unsigned reuse_block = 2;
    static constexpr unsigned advance_binding = 1;

    static constexpr unsigned repeated_binary_call = 1;
    static constexpr unsigned unary_call = 2;
    static constexpr unsigned unary_call_add = 3;
    static constexpr unsigned binding_arguments = 4;

    Op op;
    unsigned flags;
    usize operand;
    Span span;

    auto update_lookups() const -> unsigned { return flags >> update_bits; }
};

struct NamedProperty {
    PropertyKey key;
    Span access_span;
    PropertyKey::StringPropertyKind string_kind{};
};

struct ExceptionHandler {
    usize begin;
    usize end;
    usize target;
    usize finally_end{};

    auto is_finally() const -> bool { return finally_end != usize(); }
    auto in_finally(usize pc) const -> bool { return target <= pc && pc < finally_end; }
};

enum class SuspensionMode { None, Await, Yield, AsyncGenerator };
enum class IterationMode { Sync, Async, PropertyNames };

enum class SlotKind { Parameter, Var, Let, Const };

struct Slot {
    JsString name;
    SlotKind kind;
    bool completion{};
};

} // namespace vecjs::bytecode

namespace vecjs::bytecode {

enum class Operand {
    None,
    Constant,
    NameConstant,
    Binding,
    NamedProperty,
    ArgumentCount,
    ArrayLength,
    Slot,
    LexicalSlot,
    UpdateSlot,
    UpdateReference,
    Unary,
    Binary,
    Relation,
    Compound,
    Target,
    LeaveTarget,
    IteratorSlot,
    IteratorStep,
    Scope,
    Pattern,
    Closure,
    TemplateSite,
    RegExpSite,
    Class,
};

struct InstructionInfo {
    enum class Flow { Next, Jump, Branch, Exit, Abrupt };

    ref<str> name;
    Operand operand;
    usize pop;
    usize push;
    Flow flow{Flow::Next};
    usize reference_pop{};
    usize reference_push{};
};

constexpr InstructionInfo instruction_info[] = {
    {"Constant"_str, Operand::Constant, usize(0), usize(1)},
    {"LoadName"_str, Operand::NameConstant, usize(0), usize(1)},
    {"LoadProperty"_str, Operand::None, usize(2), usize(1)},
    {"LoadNamedProperty"_str, Operand::NamedProperty, usize(1), usize(1)},
    {"LoadNameForCall"_str, Operand::NameConstant, usize(0), usize(2)},
    {"LoadPropertyForCall"_str, Operand::None, usize(2), usize(2)},
    {"LoadNamedPropertyForCall"_str, Operand::NamedProperty, usize(1), usize(2)},
    {"LoadThis"_str, Operand::None, usize(0), usize(1)},
    {"LoadNewTarget"_str, Operand::None, usize(0), usize(1)},
    {"ResolveName"_str, Operand::NameConstant, usize(0), usize(0), InstructionInfo::Flow::Next,
     usize(0), usize(1)},
    {"ResolveProperty"_str, Operand::None, usize(2), usize(0), InstructionInfo::Flow::Next,
     usize(0), usize(1)},
    {"ResolveNamedProperty"_str, Operand::NamedProperty, usize(1), usize(0),
     InstructionInfo::Flow::Next, usize(0), usize(1)},
    {"LoadReference"_str, Operand::None, usize(0), usize(1), InstructionInfo::Flow::Next, usize(1),
     usize(1)},
    {"StoreReference"_str, Operand::None, usize(1), usize(1), InstructionInfo::Flow::Next,
     usize(1)},
    {"DeleteReference"_str, Operand::None, usize(0), usize(1), InstructionInfo::Flow::Next,
     usize(1)},
    {"UpdateReference"_str, Operand::UpdateReference, usize(0), usize(1),
     InstructionInfo::Flow::Next, usize(1)},
    {"MakeArray"_str, Operand::ArrayLength, usize(0), usize(1)},
    {"Call"_str, Operand::ArgumentCount, usize(2), usize(1)},
    {"CallEval"_str, Operand::ArgumentCount, usize(2), usize(1)},
    {"Construct"_str, Operand::ArgumentCount, usize(1), usize(1)},
    {"TailCall"_str, Operand::ArgumentCount, usize(2), usize(0), InstructionInfo::Flow::Exit},
    {"LoadSlot"_str, Operand::Slot, usize(0), usize(1)},
    {"StoreSlot"_str, Operand::Slot, usize(1), usize(1)},
    {"InitSlot"_str, Operand::LexicalSlot, usize(1), usize(0)},
    {"ResetSlot"_str, Operand::LexicalSlot, usize(0), usize(0)},
    {"UpdateSlot"_str, Operand::UpdateSlot, usize(0), usize(1)},
    {"Drop"_str, Operand::None, usize(1), usize(0)},
    {"Dup"_str, Operand::None, usize(1), usize(2)},
    {"Swap"_str, Operand::None, usize(2), usize(2)},
    {"Unary"_str, Operand::Unary, usize(1), usize(1)},
    {"Binary"_str, Operand::Binary, usize(2), usize(1)},
    {"Relation"_str, Operand::Relation, usize(2), usize(1)},
    {"Compound"_str, Operand::Compound, usize(2), usize(1)},
    {"Jump"_str, Operand::Target, usize(0), usize(0), InstructionInfo::Flow::Jump},
    {"JumpIfFalse"_str, Operand::Target, usize(1), usize(0), InstructionInfo::Flow::Branch},
    {"JumpIfNullish"_str, Operand::Target, usize(1), usize(0), InstructionInfo::Flow::Branch},
    {"JumpIfNullishCallee"_str, Operand::Target, usize(2), usize(2), InstructionInfo::Flow::Branch},
    {"Leave"_str, Operand::LeaveTarget, usize(1), usize(0), InstructionInfo::Flow::Jump},
    {"EndFinally"_str, Operand::None, usize(0), usize(0), InstructionInfo::Flow::Exit},
    {"IteratorOpen"_str, Operand::IteratorSlot, usize(1), usize(0)},
    {"IteratorStep"_str, Operand::IteratorStep, usize(0), usize(0), InstructionInfo::Flow::Branch},
    {"IteratorValue"_str, Operand::IteratorSlot, usize(0), usize(1)},
    {"IteratorClose"_str, Operand::IteratorSlot, usize(0), usize(0)},
    {"AddResource"_str, Operand::Slot, usize(1), usize(1)},
    {"DisposeResources"_str, Operand::Slot, usize(0), usize(0)},
    {"EnterScope"_str, Operand::Scope, usize(0), usize(0)},
    {"EnterCatch"_str, Operand::Pattern, usize(0), usize(0)},
    {"EnterWith"_str, Operand::None, usize(1), usize(0)},
    {"NextIteration"_str, Operand::Scope, usize(0), usize(0)},
    {"ExitScope"_str, Operand::None, usize(0), usize(0)},
    {"BindPattern"_str, Operand::Pattern, usize(1), usize(0)},
    {"CreateClosure"_str, Operand::Closure, usize(0), usize(1)},
    {"LoadImportMeta"_str, Operand::None, usize(0), usize(1)},
    {"DynamicImport"_str, Operand::None, usize(2), usize(1)},
    {"InitializeName"_str, Operand::NameConstant, usize(1), usize(0)},
    {"CopyBlockFunction"_str, Operand::NameConstant, usize(0), usize(0)},
    {"ThrowInvalidAssignment"_str, Operand::None, usize(0), usize(0),
     InstructionInfo::Flow::Abrupt},
    {"CreatePropertyClosure"_str, Operand::Closure, usize(1), usize(2)},
    {"BeginArguments"_str, Operand::None, usize(0), usize(0)},
    {"AppendArgument"_str, Operand::None, usize(1), usize(0)},
    {"SpreadArguments"_str, Operand::None, usize(1), usize(0)},
    {"AppendArray"_str, Operand::None, usize(2), usize(1)},
    {"ArrayHole"_str, Operand::None, usize(1), usize(1)},
    {"SpreadArray"_str, Operand::None, usize(2), usize(1)},
    {"CreateObject"_str, Operand::None, usize(0), usize(1)},
    {"ToPropertyKey"_str, Operand::None, usize(1), usize(1)},
    {"DefineObjectProperty"_str, Operand::None, usize(3), usize(1)},
    {"DefineObjectPrototype"_str, Operand::None, usize(3), usize(1)},
    {"DefineObjectMethod"_str, Operand::Closure, usize(2), usize(1)},
    {"SpreadObject"_str, Operand::None, usize(2), usize(1)},
    {"AppendTemplate"_str, Operand::NameConstant, usize(2), usize(1)},
    {"GetTemplateObject"_str, Operand::TemplateSite, usize(0), usize(1)},
    {"CreateRegExp"_str, Operand::RegExpSite, usize(0), usize(1)},
    {"CreateClass"_str, Operand::Class, usize(0), usize(1)},
    {"CreateClassWithKey"_str, Operand::Class, usize(1), usize(2)},
    {"ResolvePrivate"_str, Operand::NameConstant, usize(1), usize(0), InstructionInfo::Flow::Next,
     usize(0), usize(1)},
    {"PrivateIn"_str, Operand::NameConstant, usize(1), usize(1)},
    {"ResolveSuper"_str, Operand::None, usize(2), usize(0), InstructionInfo::Flow::Next, usize(0),
     usize(1)},
    {"ReadReference"_str, Operand::None, usize(0), usize(1), InstructionInfo::Flow::Next, usize(1)},
    {"ReadReferenceForCall"_str, Operand::None, usize(0), usize(2), InstructionInfo::Flow::Next,
     usize(1)},
    {"DropReference"_str, Operand::None, usize(0), usize(0), InstructionInfo::Flow::Next, usize(1)},
    {"PrepareSuperCall"_str, Operand::None, usize(0), usize(1)},
    {"SuperCall"_str, Operand::ArgumentCount, usize(1), usize(1)},
    {"Await"_str, Operand::None, usize(1), usize(1)},
    {"Yield"_str, Operand::None, usize(1), usize(1)},
    {"YieldStar"_str, Operand::None, usize(1), usize(1)},
    {"Return"_str, Operand::None, usize(1), usize(0), InstructionInfo::Flow::Exit},
    {"Throw"_str, Operand::None, usize(1), usize(0), InstructionInfo::Flow::Exit},
    {"LoadBinding"_str, Operand::Binding, usize(0), usize(1)},
    {"LoadBindingForCall"_str, Operand::Binding, usize(0), usize(2)},
    {"ResolveBinding"_str, Operand::Binding, usize(0), usize(0), InstructionInfo::Flow::Next,
     usize(0), usize(1)},
    {"UpdateSlotLoop"_str, Operand::UpdateSlot, usize(0), usize(0), InstructionInfo::Flow::Branch},
    {"AddSlotConstantDrop"_str, Operand::Slot, usize(0), usize(0)},
    {"CompareJumpIfFalse"_str, Operand::Binary, usize(2), usize(0), InstructionInfo::Flow::Branch},
    {"StoreSlotDrop"_str, Operand::Slot, usize(1), usize(0)},
    {"DiscardCompletion"_str, Operand::Slot, usize(1), usize(0)},
    {"StoreReferenceDrop"_str, Operand::None, usize(1), usize(0), InstructionInfo::Flow::Next,
     usize(1)},
    {"UpdateSlotDrop"_str, Operand::UpdateSlot, usize(0), usize(0)},
    {"ResolveBindingUpdateDrop"_str, Operand::Binding, usize(0), usize(0)},
    {"ResolveBindingUpdate"_str, Operand::Binding, usize(0), usize(1)},
    {"ResolveBindingUpdateDiscard"_str, Operand::Binding, usize(0), usize(0)},
    {"CompareSlotJumpIfFalse"_str, Operand::Slot, usize(0), usize(0),
     InstructionInfo::Flow::Branch},
    {"BinaryConstant"_str, Operand::Constant, usize(1), usize(1)},
    {"BinaryInt32"_str, Operand::Binary, usize(2), usize(1)},
    {"LoadBindingNumber"_str, Operand::Binding, usize(0), usize(1)},
    {"LoadSlotNumber"_str, Operand::Slot, usize(0), usize(1)},
    {"CallRepeated"_str, Operand::ArgumentCount, usize(2), usize(1)},
    {"LoadSlotMethod"_str, Operand::Slot, usize(0), usize(2)},
    {"LoadSlotCall"_str, Operand::Slot, usize(0), usize(1)},
    {"LoadBindingProperty"_str, Operand::Binding, usize(0), usize(1)},
    {"LoadBindingMethod"_str, Operand::Binding, usize(0), usize(2)},
    {"LoadSlotProperty"_str, Operand::Slot, usize(0), usize(1)},
    {"AdvanceIteration"_str, Operand::Scope, usize(0), usize(0), InstructionInfo::Flow::Branch},
    {"LoadBindingReference"_str, Operand::Binding, usize(0), usize(1), InstructionInfo::Flow::Next,
     usize(0), usize(1)},
    {"LoadParameterBinding"_str, Operand::Slot, usize(0), usize(1)},
    {"LoadSlotElement"_str, Operand::Slot, usize(0), usize(1)},
    {"CallProperty"_str, Operand::ArgumentCount, usize(2), usize(1)},
    {"CreateObjectStores"_str, Operand::None, usize(0), usize(1)},
    {"LoadBindingSlot"_str, Operand::Slot, usize(0), usize(1)},
    {"LoadBindingSlotNumber"_str, Operand::Slot, usize(0), usize(1)},
    {"InitBindingSlot"_str, Operand::Pattern, usize(1), usize(0)},
    {"UpdateBindingSlot"_str, Operand::Slot, usize(0), usize(0)},
    {"ResetScopeSlots"_str, Operand::Slot, usize(0), usize(0)},
    {"LocalIteration"_str, Operand::None, usize(0), usize(0)},
    {"LoadBindingSlotForCall"_str, Operand::Slot, usize(0), usize(2)},
    {"LoadOuterBinding"_str, Operand::Binding, usize(0), usize(1)},
    {"LoadOuterBindingForCall"_str, Operand::Binding, usize(0), usize(2)},
};
static_assert(sizeof(instruction_info) / sizeof(InstructionInfo) ==
              static_cast<unsigned>(Op::LoadOuterBindingForCall) + 1);

auto has_lexical_slot(SlotKind kind) -> bool {
    return kind == SlotKind::Let || kind == SlotKind::Const;
}

auto binary_operator_name(Punctuator op) -> Option<ref<str>> {
    switch (op) {
    case Punctuator::Plus:
        return Some("+"_str);
    case Punctuator::Minus:
        return Some("-"_str);
    case Punctuator::Star:
        return Some("*"_str);
    case Punctuator::Slash:
        return Some("/"_str);
    case Punctuator::Percent:
        return Some("%"_str);
    case Punctuator::Power:
        return Some("**"_str);
    case Punctuator::LeftShift:
        return Some("<<"_str);
    case Punctuator::RightShift:
        return Some(">>"_str);
    case Punctuator::UnsignedRightShift:
        return Some(">>>"_str);
    case Punctuator::BitAnd:
        return Some("&"_str);
    case Punctuator::BitOr:
        return Some("|"_str);
    case Punctuator::BitXor:
        return Some("^"_str);
    case Punctuator::Less:
        return Some("<"_str);
    case Punctuator::LessEqual:
        return Some("<="_str);
    case Punctuator::Greater:
        return Some(">"_str);
    case Punctuator::GreaterEqual:
        return Some(">="_str);
    case Punctuator::Equal:
        return Some("=="_str);
    case Punctuator::NotEqual:
        return Some("!="_str);
    case Punctuator::StrictEqual:
        return Some("==="_str);
    case Punctuator::StrictNotEqual:
        return Some("!=="_str);
    default:
        return None();
    }
}

auto compound_operator_name(Punctuator op) -> Option<ref<str>> {
    switch (op) {
    case Punctuator::PlusAssign:
        return Some("+="_str);
    case Punctuator::MinusAssign:
        return Some("-="_str);
    case Punctuator::StarAssign:
        return Some("*="_str);
    case Punctuator::SlashAssign:
        return Some("/="_str);
    case Punctuator::PercentAssign:
        return Some("%="_str);
    case Punctuator::PowerAssign:
        return Some("**="_str);
    case Punctuator::LeftShiftAssign:
        return Some("<<="_str);
    case Punctuator::RightShiftAssign:
        return Some(">>="_str);
    case Punctuator::UnsignedRightShiftAssign:
        return Some(">>>="_str);
    case Punctuator::BitAndAssign:
        return Some("&="_str);
    case Punctuator::BitOrAssign:
        return Some("|="_str);
    case Punctuator::BitXorAssign:
        return Some("^="_str);
    default:
        return None();
    }
}

auto unary_operator_name(UnaryOperator op) -> Option<ref<str>> {
    switch (op) {
    case UnaryOperator::Plus:
        return Some("+"_str);
    case UnaryOperator::Minus:
        return Some("-"_str);
    case UnaryOperator::Not:
        return Some("!"_str);
    case UnaryOperator::BitNot:
        return Some("~"_str);
    case UnaryOperator::Void:
        return Some("void"_str);
    case UnaryOperator::TypeOf:
        return Some("typeof"_str);
    case UnaryOperator::Delete:
        return None();
    }
    return None();
}

auto operator_name(Operand kind, usize operand) -> Option<ref<str>> {
    if (kind == Operand::Unary) {
        if (operand > usize(static_cast<unsigned>(UnaryOperator::Delete)))
            return None();
        return unary_operator_name(static_cast<UnaryOperator>(operand.to_primitive()));
    }
    if (kind == Operand::Relation) {
        if (operand == usize(static_cast<unsigned>(RelationalOperator::In)))
            return Some("in"_str);
        if (operand == usize(static_cast<unsigned>(RelationalOperator::InstanceOf)))
            return Some("instanceof"_str);
        return None();
    }
    if (operand > usize(static_cast<unsigned>(Punctuator::OptionalChain)))
        return None();
    auto op = static_cast<Punctuator>(operand.to_primitive());
    return kind == Operand::Binary ? binary_operator_name(op) : compound_operator_name(op);
}

auto is_valid_operand(Instruction instruction, slice<Slot> slots, slice<Value> constants,
                      usize named_properties, usize binding_names, usize instructions,
                      usize iterator_slots, const Script *script) -> bool {
    auto info = instruction_info[static_cast<unsigned>(instruction.op)];
    auto operand = instruction.operand;
    if (instruction.op == Op::DynamicImport)
        return operand == usize() && instruction.flags <= static_cast<unsigned>(ImportPhase::Defer);
    if (info.operand != Operand::UpdateSlot && info.operand != Operand::UpdateReference &&
        info.operand != Operand::LeaveTarget && info.operand != Operand::IteratorStep &&
        info.operand != Operand::ArgumentCount && instruction.op != Op::CreateClosure &&
        instruction.op != Op::CreateClass && instruction.op != Op::IteratorOpen &&
        instruction.op != Op::BindPattern && instruction.op != Op::EnterScope &&
        instruction.op != Op::LoadName && instruction.op != Op::LoadBinding &&
        instruction.op != Op::AddResource && instruction.op != Op::DisposeResources &&
        instruction.op != Op::CopyBlockFunction && instruction.flags != 0)
        return false;
    switch (info.operand) {
    case Operand::None:
        return operand == usize();
    case Operand::Constant:
        return operand < constants.len();
    case Operand::NameConstant:
        return operand < constants.len() && constants[operand].is_String() &&
               instruction.flags <= 1;
    case Operand::Binding:
        return operand < binding_names && instruction.flags <= 1;
    case Operand::NamedProperty:
        return operand < named_properties;
    case Operand::ArgumentCount:
        return instruction.flags == 0 ? operand <= usize::MAX - info.pop
                                      : instruction.flags == 1 && operand == usize();
    case Operand::ArrayLength:
        return operand <= usize(u32::MAX.to_primitive());
    case Operand::Slot:
        if (instruction.op == Op::AddResource || instruction.op == Op::DisposeResources)
            return operand < slots.len() && slots[operand].kind == SlotKind::Var &&
                   (instruction.flags <= 1 ||
                    (instruction.op == Op::AddResource && instruction.flags == 3));
        return operand < slots.len() && (instruction.op != Op::LoadParameterBinding ||
                                         slots[operand].kind == SlotKind::Parameter);
    case Operand::LexicalSlot:
        return operand < slots.len() && has_lexical_slot(slots[operand].kind);
    case Operand::UpdateSlot:
        return operand < slots.len() && instruction.flags <= 3;
    case Operand::UpdateReference:
        return operand == usize() && instruction.flags <= 3;
    case Operand::Unary:
    case Operand::Binary:
    case Operand::Relation:
    case Operand::Compound:
        return operator_name(info.operand, operand).is_some();
    case Operand::Target:
        return operand < instructions;
    case Operand::LeaveTarget: {
        auto slot = usize(instruction.flags);
        return operand < instructions &&
               (slot == usize() ||
                (slot <= slots.len() && slots[slot - usize(1)].kind == SlotKind::Var));
    }
    case Operand::IteratorSlot:
        return operand < iterator_slots &&
               instruction.flags <= static_cast<unsigned>(IterationMode::PropertyNames);
    case Operand::IteratorStep:
        return operand < instructions && usize(instruction.flags) < iterator_slots;
    case Operand::Scope:
        return script && script->has_scope(ScopeId{operand}) && instruction.flags <= 1;
    case Operand::Pattern:
        return script && script->has_pattern(PatternId{operand}) && instruction.flags <= 1;
    case Operand::Closure: {
        const auto expression = ExpressionId{operand};
        const auto name = usize(instruction.flags);
        return script && script->has_expression(expression) &&
               script->expression(expression).data.is_Function() &&
               (name == usize() ||
                (name <= constants.len() && constants[name - usize(1)].is_String()));
    }
    case Operand::RegExpSite: {
        const auto expression = ExpressionId{operand};
        return script && script->has_expression(expression) &&
               script->expression(expression).data.is_RegExp();
    }
    case Operand::TemplateSite: {
        const auto expression = ExpressionId{operand};
        return script && script->has_expression(expression) &&
               script->expression(expression).data.is_Template();
    }
    case Operand::Class: {
        const auto name = usize(instruction.flags);
        return script && script->has_class(ClassId{operand}) &&
               (name == usize() ||
                (name <= constants.len() && constants[name - usize(1)].is_String()));
    }
    }
    return false;
}

auto invalid(const Source &source, Span span, ref<str> message) -> Diagnostic {
    Diagnostic error{DiagnosticKind::HostError, span, message};
    error.set_source(source);
    return error;
}

auto has_jump_target(InstructionInfo::Flow flow) -> bool {
    return flow == InstructionInfo::Flow::Jump || flow == InstructionInfo::Flow::Branch;
}

struct StackDepth {
    usize values{};
    usize references{};
    usize argument_lists{};

    auto operator==(const StackDepth &) const -> bool = default;
};

struct FrameLayout {
    StackDepth maximum;
    usize parameters{};
    usize read_only_parameters{};
    bool lexical_slots{};
    bool has_iterations{};
};

auto protects(const ExceptionHandler &handler, usize pc) -> bool {
    return handler.begin <= pc && pc < handler.end;
}

struct HandlerTable {
    Vec<ExceptionHandler> entries;
    Vec<Option<usize>> by_pc;
    Vec<Option<usize>> parents;
    Vec<Option<usize>> cleanup_by_pc;

    auto covering(usize pc) const -> Option<usize> {
        if (pc >= by_pc.len())
            return None();
        return by_pc[pc];
    }

    auto cleanup(usize pc) const -> const ExceptionHandler * {
        if (pc >= cleanup_by_pc.len() || cleanup_by_pc[pc].is_none())
            return nullptr;
        return &entries[*cleanup_by_pc[pc]];
    }

    auto transfer(usize origin, bool can_catch, Option<usize> target) const
        -> const ExceptionHandler * {
        for (auto index = covering(origin); index.is_some(); index = parents[*index]) {
            const auto &handler = entries[*index];
            if (target.is_some() && protects(handler, *target))
                break;
            if (handler.is_finally() || can_catch)
                return &handler;
        }
        return nullptr;
    }
};

auto build_handlers(const Source &source, slice<Instruction> instructions,
                    Vec<ExceptionHandler> entries) -> Result<HandlerTable, Diagnostic> {
    if (entries.is_empty())
        return Ok(HandlerTable{});
    const auto length = instructions.len();
    for (const auto &handler : entries) {
        if (handler.begin >= handler.end || handler.end > length || handler.target == usize() ||
            handler.target >= length || protects(handler, handler.target))
            return Err(invalid(source, {}, "invalid bytecode exception handler"_str));
        if (handler.is_finally() &&
            (handler.target < handler.end || handler.finally_end <= handler.target ||
             handler.finally_end > length ||
             instructions[handler.finally_end - usize(1)].op != Op::EndFinally))
            return Err(invalid(source, {}, "invalid bytecode finally region"_str));
    }

    rstd::slice_::sort_unstable_by(entries.deref_mut(),
                                   [](const ExceptionHandler &left, const ExceptionHandler &right) {
                                       if (left.begin != right.begin)
                                           return left.begin < right.begin;
                                       return right.end < left.end;
                                   });
    HandlerTable table{rstd::move(entries), {}, {}, {}};
    table.by_pc.resize(length, None<usize>());
    table.parents.resize(table.entries.len(), None<usize>());
    Vec<usize> active;
    Vec<usize> cleanups;
    usize next{};
    for (usize pc{}; pc < length; ++pc) {
        while (!active.is_empty() && table.entries[active[active.len() - usize(1)]].end == pc)
            active.pop();
        while (next < table.entries.len() && table.entries[next].begin == pc) {
            if (!active.is_empty()) {
                const auto &outer = table.entries[active[active.len() - usize(1)]];
                const auto &inner = table.entries[next];
                if (inner.end > outer.end || (inner.end == outer.end && inner.begin == outer.begin))
                    return Err(invalid(source, {}, "overlapping bytecode exception handlers"_str));
                table.parents[next] = Some(usize(active[active.len() - usize(1)]));
            }
            if (table.entries[next].is_finally())
                cleanups.push(usize(next));
            active.push(usize(next));
            ++next;
        }
        if (!active.is_empty())
            table.by_pc[pc] = Some(usize(active[active.len() - usize(1)]));
    }

    for (const auto &handler : table.entries) {
        for (auto covering = table.covering(handler.target); covering.is_some();
             covering = table.parents[*covering]) {
            const auto &outer = table.entries[*covering];
            if (handler.is_finally() && handler.target == outer.begin)
                continue;
            if (outer.begin > handler.begin || outer.end < handler.end)
                return Err(
                    invalid(source, {}, "bytecode handler enters another protected range"_str));
        }
    }
    if (!cleanups.is_empty()) {
        rstd::slice_::sort_unstable_by(cleanups.deref_mut(), [&](usize left, usize right) {
            return table.entries[left].target < table.entries[right].target;
        });
        table.cleanup_by_pc.resize(length, None<usize>());
        active.clear();
        next = usize();
        for (usize pc{}; pc < length; ++pc) {
            while (!active.is_empty() &&
                   table.entries[active[active.len() - usize(1)]].finally_end == pc)
                active.pop();
            if (next < cleanups.len() && table.entries[cleanups[next]].target == pc) {
                auto index = cleanups[next++];
                const auto &entry = table.entries[index];
                if ((next < cleanups.len() && table.entries[cleanups[next]].target == pc) ||
                    (!active.is_empty() &&
                     entry.finally_end >=
                         table.entries[active[active.len() - usize(1)]].finally_end))
                    return Err(invalid(source, {}, "overlapping bytecode finally regions"_str));
                active.push(usize(index));
            }
            if (!active.is_empty())
                table.cleanup_by_pc[pc] = Some(usize(active[active.len() - usize(1)]));
        }
        for (const auto &handler : table.entries) {
            const auto *enclosing =
                table.cleanup(handler.is_finally() ? handler.target - usize(1) : handler.target);
            if (enclosing && enclosing->in_finally(handler.target) &&
                (!enclosing->in_finally(handler.begin) ||
                 !enclosing->in_finally(handler.end - usize(1))))
                return Err(invalid(source, {}, "bytecode handler enters a finally region"_str));
        }
    }
    return Ok(rstd::move(table));
}

auto verify(const Source &source, slice<Instruction> instructions, slice<Value> constants,
            slice<Slot> slots, const HandlerTable &table, SuspensionMode suspension,
            usize iterator_slots, const Script *script, slice<NamedProperty> named_properties,
            usize binding_names) -> Result<FrameLayout, Diagnostic> {
    if (instructions.is_empty())
        return Err(invalid(source, {}, "empty bytecode body"_str));
    if (iterator_slots > instructions.len())
        return Err(invalid(source, {}, "too many bytecode iterator slots"_str));
    if (static_cast<unsigned>(suspension) > static_cast<unsigned>(SuspensionMode::AsyncGenerator))
        return Err(invalid(source, {}, "invalid bytecode suspension mode"_str));

    for (const auto &constant : constants)
        if (constant.is_Object() || constant.is_Symbol())
            return Err(invalid(source, {}, "invalid bytecode constant"_str));
    for (const auto &property : named_properties)
        if (!property.key.is_string() || property.access_span.begin > property.access_span.end ||
            property.access_span.end > source.text().length())
            return Err(invalid(source, {}, "invalid bytecode named property"_str));

    FrameLayout layout;
    bool parameters = true;
    for (const auto &slot : slots) {
        switch (slot.kind) {
        case SlotKind::Parameter:
            if (!parameters)
                return Err(invalid(source, {}, "bytecode parameters must precede locals"_str));
            ++layout.parameters;
            break;
        case SlotKind::Var:
        case SlotKind::Let:
        case SlotKind::Const:
            parameters = false;
            if (has_lexical_slot(slot.kind))
                layout.lexical_slots = true;
            break;
        default:
            return Err(invalid(source, {}, "invalid bytecode slot kind"_str));
        }
    }

    if (suspension == SuspensionMode::None)
        layout.read_only_parameters = layout.parameters;
    const bool can_await =
        suspension == SuspensionMode::Await || suspension == SuspensionMode::AsyncGenerator;
    const bool can_yield =
        suspension == SuspensionMode::Yield || suspension == SuspensionMode::AsyncGenerator;
    Vec<usize> scope_at;
    Vec<usize> scope_parent;
    if (script) {
        scope_at.reserve(instructions.len());
        scope_parent.resize(instructions.len() + usize(1), usize());
    }
    usize scope{};
    unsigned scope_depth{};
    usize instruction_pc{};
    for (auto instruction : instructions) {
        auto pc = instruction_pc++;
        if (instruction.span.begin > instruction.span.end ||
            instruction.span.end > source.text().length())
            return Err(invalid(source, {}, "invalid bytecode source span"_str));
        const bool parameter_load =
            instruction.op == Op::LoadParameterBinding && suspension == SuspensionMode::Yield;
        if ((!parameter_load &&
             static_cast<unsigned>(instruction.op) > static_cast<unsigned>(Op::ResolveBinding)) ||
            !is_valid_operand(instruction, slots, constants, named_properties.len(), binding_names,
                              instructions.len(), iterator_slots, script))
            return Err(invalid(source, instruction.span, "invalid bytecode instruction"_str));
        // Only the parameter prefix before the first writable slot may alias caller storage.
        if ((instruction.op == Op::StoreSlot || instruction.op == Op::UpdateSlot) &&
            instruction.operand < layout.read_only_parameters)
            layout.read_only_parameters = instruction.operand;
        if ((!script && instruction.op == Op::EnterWith) ||
            instruction.scope_depth != scope_depth ||
            (instruction.op == Op::ExitScope && scope_depth == 0))
            return Err(invalid(source, instruction.span, "invalid bytecode scope depth"_str));
        if (script) {
            scope_at.push(usize(scope));
            if (instruction.op == Op::EnterScope || instruction.op == Op::EnterCatch ||
                instruction.op == Op::EnterWith) {
                scope_parent[pc + usize(1)] = scope;
                scope = pc + usize(1);
                ++scope_depth;
            } else if (instruction.op == Op::ExitScope) {
                scope = scope_parent[scope];
                --scope_depth;
            } else if (instruction.op == Op::NextIteration) {
                layout.has_iterations = true;
                if (scope == usize())
                    return Err(
                        invalid(source, instruction.span, "missing bytecode loop scope"_str));
                const auto &entry = instructions[scope - usize(1)];
                if (entry.op != Op::EnterScope || entry.flags != 0 ||
                    entry.operand != instruction.operand)
                    return Err(
                        invalid(source, instruction.span, "invalid bytecode loop scope"_str));
            }
        }
        if ((instruction.op == Op::Await && !can_await) ||
            ((instruction.op == Op::AddResource || instruction.op == Op::DisposeResources) &&
             instruction.flags != 0 && !can_await) ||
            (instruction.op == Op::IteratorOpen &&
             instruction.flags == static_cast<unsigned>(IterationMode::Async) && !can_await) ||
            ((instruction.op == Op::Yield || instruction.op == Op::YieldStar) && !can_yield) ||
            (instruction.op == Op::TailCall && suspension != SuspensionMode::None))
            return Err(
                invalid(source, instruction.span, "invalid bytecode suspension instruction"_str));
        if (instruction.op == Op::EndFinally) {
            const auto *region = table.cleanup(pc);
            if (!region || region->finally_end != pc + usize(1))
                return Err(invalid(source, instruction.span, "EndFinally outside its region"_str));
        }
        if (instruction.op == Op::DisposeResources && !table.cleanup(pc))
            return Err(invalid(source, instruction.span, "DisposeResources outside cleanup"_str));
        if (instruction.op == Op::IteratorClose && !table.cleanup(pc))
            return Err(invalid(source, instruction.span, "IteratorClose outside cleanup"_str));
        if (instruction.op == Op::TailCall && table.covering(pc).is_some())
            return Err(invalid(source, instruction.span, "tail call in protected bytecode"_str));
    }
    if (scope_depth != 0)
        return Err(invalid(source, {}, "unclosed bytecode scope"_str));

    auto scope_encloses = [&](usize outer, usize inner) {
        auto depth = instructions[inner].scope_depth;
        const auto target_depth = instructions[outer].scope_depth;
        auto enclosing = scope_at[inner];
        for (; depth > target_depth; --depth)
            enclosing = scope_parent[enclosing];
        return enclosing == scope_at[outer];
    };
    if (script) {
        for (const auto &handler : table.entries) {
            if (!scope_encloses(handler.target, handler.begin) ||
                !scope_encloses(handler.target, handler.end - usize(1)) ||
                (handler.is_finally() &&
                 scope_at[handler.target] != scope_at[handler.finally_end - usize(1)]))
                return Err(invalid(source, {}, "invalid bytecode handler scope"_str));
        }
    }

    Vec<Option<StackDepth>> heights;
    heights.resize(instructions.len(), None<StackDepth>());
    Vec<usize> pending;
    heights[usize()] = Some(StackDepth{});
    pending.push(usize());
    auto &maximum = layout.maximum;
    Vec<bool> catches;
    if (!table.entries.is_empty()) {
        catches.resize(instructions.len(), false);
        for (const auto &handler : table.entries) {
            const auto height = handler.is_finally() ? StackDepth{} : StackDepth{usize(1), usize()};
            if (catches[handler.target]) {
                if (*heights[handler.target] != height)
                    return Err(invalid(source, {}, "incompatible bytecode handler entries"_str));
                continue;
            }
            catches[handler.target] = true;
            heights[handler.target] = Some(StackDepth(height));
            pending.push(usize(handler.target));
            if (!handler.is_finally())
                maximum.values = usize(1);
        }
    }
    while (!pending.is_empty()) {
        auto pc = pending.pop().unwrap();
        auto instruction = instructions[pc];
        auto before = *heights[pc];
        auto info = instruction_info[static_cast<unsigned>(instruction.op)];
        auto pop = info.pop;
        if (info.operand == Operand::ArgumentCount || info.operand == Operand::ArrayLength)
            pop += instruction.operand;
        const bool consumes_list = info.operand == Operand::ArgumentCount && instruction.flags != 0;
        const bool edits_list =
            instruction.op == Op::AppendArgument || instruction.op == Op::SpreadArguments;
        if (before.values < pop || before.references < info.reference_pop ||
            ((consumes_list || edits_list) && before.argument_lists == usize()))
            return Err(invalid(source, instruction.span, "bytecode stack underflow"_str));
        StackDepth after{before.values - pop + info.push,
                         before.references - info.reference_pop + info.reference_push,
                         before.argument_lists};
        if (consumes_list)
            --after.argument_lists;
        if (instruction.op == Op::BeginArguments)
            ++after.argument_lists;
        if (after.values > maximum.values)
            maximum.values = after.values;
        if (after.references > maximum.references)
            maximum.references = after.references;
        if (after.argument_lists > maximum.argument_lists)
            maximum.argument_lists = after.argument_lists;
        if ((info.flow == InstructionInfo::Flow::Exit || instruction.op == Op::Leave) &&
            after != StackDepth{})
            return Err(invalid(source, instruction.span, "unbalanced bytecode exit"_str));
        if (info.flow == InstructionInfo::Flow::Exit || info.flow == InstructionInfo::Flow::Abrupt)
            continue;
        auto reach = [&](usize target) -> Result<rstd::empty, Diagnostic> {
            if (target >= instructions.len())
                return Err(invalid(source, instruction.span, "bytecode falls through"_str));
            const auto *from_cleanup = table.cleanup(pc);
            const auto *to_cleanup = table.cleanup(target);
            // A loop at the start of a finally body may jump back within that same cleanup.
            if (!catches.is_empty() && catches[target] &&
                !(to_cleanup && to_cleanup->target == target && to_cleanup->in_finally(pc)))
                return Err(
                    invalid(source, instruction.span, "normal edge enters bytecode handler"_str));
            if (instruction.op == Op::Leave) {
                if (to_cleanup && !to_cleanup->in_finally(pc))
                    return Err(
                        invalid(source, instruction.span, "Leave enters a finally region"_str));
            } else if (from_cleanup != to_cleanup ||
                       table.transfer(pc, false, Some(usize(target)))) {
                return Err(
                    invalid(source, instruction.span, "normal edge crosses a finally region"_str));
            }
            if (after != StackDepth{}) {
                auto covering = table.covering(target);
                if (covering.is_some() && !protects(table.entries[*covering], pc))
                    return Err(invalid(source, instruction.span,
                                       "nonempty stack enters protected bytecode"_str));
            }
            auto &height = heights[target];
            if (height.is_some()) {
                if (*height != after)
                    return Err(invalid(source, instructions[target].span,
                                       "incompatible bytecode stack heights"_str));
            } else {
                height = Some(after);
                pending.push(rstd::move(target));
            }
            return Ok(rstd::empty{});
        };
        if (has_jump_target(info.flow)) {
            const auto target = instruction.operand;
            if (script && !scope_encloses(target, pc))
                return Err(invalid(source, instruction.span, "invalid bytecode scope edge"_str));
            if (script && instruction.op == Op::Leave) {
                auto origin = pc;
                while (const auto *handler = table.transfer(origin, false, Some(usize(target)))) {
                    if (!scope_encloses(target, handler->target))
                        return Err(invalid(source, instruction.span,
                                           "bytecode cleanup leaves target scope"_str));
                    origin = handler->finally_end - usize(1);
                }
            }
            rstd_try(reach(target));
        }
        if (info.flow != InstructionInfo::Flow::Jump)
            rstd_try(reach(pc + usize(1)));
    }
    return Ok(layout);
}

auto branch_targets(slice<Instruction> instructions) -> Vec<bool> {
    Vec<bool> targeted;
    targeted.resize(instructions.len(), false);
    for (auto instruction : instructions) {
        auto flow = instruction_info[static_cast<unsigned>(instruction.op)].flow;
        if (has_jump_target(flow))
            targeted[instruction.operand] = true;
    }
    return targeted;
}

auto optimize_instructions(Vec<Instruction> instructions, slice<Value> constants)
    -> Vec<Instruction> {
    const auto length = instructions.len();
    const auto targeted = branch_targets(instructions.as_slice());

    Vec<bool> removed;
    removed.resize(length, false);
    for (usize pc{}; pc + usize(1) < length; ++pc) {
        auto next = pc + usize(1);
        auto &instruction = instructions[pc];
        if (instruction.op != Op::Constant || targeted[next])
            continue;
        auto following = instructions[next];
        if (following.op == Op::Drop) {
            removed[pc] = true;
        } else if (following.op == Op::JumpIfFalse || following.op == Op::JumpIfNullish) {
            const auto &literal = constants[instruction.operand];
            bool taken = following.op == Op::JumpIfFalse
                             ? !literal.to_boolean()
                             : literal.is_Null() || literal.is_Undefined();
            if (taken)
                instruction = Instruction{Op::Jump, following.operand, following.span};
            else
                removed[pc] = true;
        } else {
            continue;
        }
        removed[next] = true;
        pc = next;
    }

    Vec<bool> reachable;
    reachable.resize(length, false);
    Vec<usize> pending;
    pending.push(usize());
    while (!pending.is_empty()) {
        auto pc = pending.pop().unwrap();
        if (reachable[pc])
            continue;
        reachable[pc] = true;
        if (removed[pc]) {
            pending.push(pc + usize(1));
            continue;
        }
        auto instruction = instructions[pc];
        auto flow = instruction_info[static_cast<unsigned>(instruction.op)].flow;
        if (has_jump_target(flow))
            pending.push(rstd::move(instruction.operand));
        if (flow == InstructionInfo::Flow::Next || flow == InstructionInfo::Flow::Branch)
            pending.push(pc + usize(1));
    }

    Vec<usize> next_live;
    next_live.resize(length, length);
    auto next = length;
    for (auto end = length; end > usize();) {
        auto pc = --end;
        if (reachable[pc] && !removed[pc]) {
            auto instruction = instructions[pc];
            if (instruction.op != Op::Jump || instruction.operand <= pc ||
                next_live[instruction.operand] != next)
                next = pc;
            else
                removed[pc] = true;
        }
        next_live[pc] = next;
    }

    Vec<usize> offsets;
    offsets.resize(length, usize());
    Vec<Instruction> output;
    for (usize pc{}; pc < length; ++pc) {
        offsets[pc] = output.len();
        if (reachable[pc] && !removed[pc])
            output.push(Instruction(instructions[pc]));
    }
    for (auto &instruction : output) {
        auto flow = instruction_info[static_cast<unsigned>(instruction.op)].flow;
        if (has_jump_target(flow))
            instruction.operand = offsets[instruction.operand];
    }
    return output;
}

auto is_comparison(usize operand) -> bool {
    switch (static_cast<Punctuator>(operand.to_primitive())) {
    case Punctuator::Less:
    case Punctuator::LessEqual:
    case Punctuator::Greater:
    case Punctuator::GreaterEqual:
    case Punctuator::Equal:
    case Punctuator::NotEqual:
    case Punctuator::StrictEqual:
    case Punctuator::StrictNotEqual:
        return true;
    default:
        return false;
    }
}

auto mark_dead_completions(Vec<Instruction> &instructions, slice<Slot> slots,
                           const HandlerTable &table, slice<bool> boundary) -> void {
    Vec<usize> pending;
    for (const auto &slot : slots) {
        if (slot.completion) {
            pending.resize(slots.len(), instructions.len());
            break;
        }
    }
    if (pending.is_empty())
        return;

    // Keep writes observable at control transfers, protected instructions and suspensions.
    usize begin{};
    for (usize pc{}; pc < instructions.len(); ++pc) {
        if (boundary[pc])
            begin = pc;
        const auto &instruction = instructions[pc];
        const auto &info = instruction_info[static_cast<unsigned>(instruction.op)];
        if (info.flow != InstructionInfo::Flow::Next || instruction.op == Op::Await ||
            instruction.op == Op::Yield || instruction.op == Op::YieldStar) {
            begin = pc + usize(1);
            continue;
        }
        if (info.operand != Operand::Slot && info.operand != Operand::UpdateSlot)
            continue;
        const auto index = instruction.operand;
        if (!slots[index].completion || slots[index].kind != SlotKind::Var)
            continue;
        auto &previous = pending[index];
        if (instruction.op == Op::StoreSlotDrop && table.covering(pc).is_none() &&
            !table.cleanup(pc)) {
            if (previous >= begin && previous < pc)
                instructions[previous].op = Op::DiscardCompletion;
            previous = pc;
        } else {
            previous = instructions.len();
        }
    }
}

auto mark_repeated_calls(Vec<Instruction> &instructions, slice<Value> constants,
                         slice<NamedProperty> properties, slice<bool> boundary) -> void {
    auto same_input = [&](const Instruction &a, const Instruction &b) {
        if (a.op != b.op)
            return false;
        if (a.op == Op::LoadSlot)
            return a.operand == b.operand;
        if (a.op != Op::Constant)
            return false;
        const auto &x = constants[a.operand], &y = constants[b.operand];
        return x.is_Number() && y.is_Number() &&
               f64(x.as_Number().value).to_bits() == f64(y.as_Number().value).to_bits();
    };
    auto previous = instructions.len();
    for (usize pc(4); pc < instructions.len(); ++pc) {
        auto &call = instructions[pc];
        if (call.op != Op::Call || call.flags || call.operand != usize(2))
            continue;
        auto *current = &instructions[pc - usize(4)];
        if ((current->op != Op::LoadBindingMethod && current->op != Op::LoadSlotMethod) ||
            current[1].op != Op::LoadNamedPropertyForCall || boundary[pc] ||
            boundary[pc - usize(1)] || boundary[pc - usize(2)] ||
            current[1].scope_depth != call.scope_depth ||
            current[2].scope_depth != call.scope_depth ||
            current[3].scope_depth != call.scope_depth)
            continue;
        if (previous != instructions.len()) {
            auto *prior = &instructions[previous - usize(4)];
            if (prior->op == current->op && prior->operand == current->operand &&
                properties[prior[1].operand].key == properties[current[1].operand].key &&
                same_input(prior[2], current[2]) && same_input(prior[3], current[3])) {
                // A linked method load can borrow both inputs before materializing the call.
                prior[1].flags = current[1].flags = Operation::repeated_binary_call;
                instructions[previous].op = Op::CallRepeated;
                call.op = Op::CallRepeated;
            }
        }
        previous = pc;
    }
}

auto may_capture_scope(const Instruction &instruction, const Script &script) -> bool {
    switch (instruction.op) {
    case Op::CallEval:
    case Op::CreateClosure:
    case Op::CreatePropertyClosure:
    case Op::DefineObjectMethod:
    case Op::CreateClass:
    case Op::CreateClassWithKey:
    case Op::EnterWith:
        return true;
    case Op::EnterScope:
        return !script.scope(ScopeId{instruction.operand}).functions.is_empty();
    case Op::BindPattern:
    case Op::EnterCatch:
        return !script.binding_identifier(PatternId{instruction.operand});
    default:
        return false;
    }
}

struct ScopeSlots {
    usize first;
    usize end;
    static auto supports(const ScopeInfo &scope) -> bool {
        if (!scope.functions.is_empty())
            return false;
        for (const auto &decl : scope.lexical_names)
            if (decl.kind != DeclarationKind::Let && !is_const_binding(decl.kind))
                return false;
        return true;
    }
    static auto append(Vec<Slot> &slots, const ScopeInfo &scope, usize first)
        -> Option<ScopeSlots> {
        const auto limit = usize(u32::MAX.to_primitive());
        if (slots.len() > limit || scope.lexical_names.len() > limit - slots.len())
            return None();
        for (const auto &decl : scope.lexical_names)
            slots.push(Slot{JsString(decl.name),
                            decl.kind == DeclarationKind::Let ? SlotKind::Let : SlotKind::Const});
        return Some(ScopeSlots{first, slots.len()});
    }
    auto find(const Vec<Slot> &slots, const JsString &name) const -> usize {
        for (auto i = first; i < end; ++i)
            if (slots[i].name == name)
                return i;
        return slots.len();
    }
    auto reset(Span span) const -> Operation {
        const auto count = end - first;
        if (count == usize(1))
            return {Op::ResetSlot, 0, first, span};
        return {Op::ResetScopeSlots, unsigned(count.to_primitive()), first, span};
    }
};

auto layout_iteration_block(Vec<Instruction> &body, const Script &script, const ScopeInfo &scope,
                            usize begin, usize end, Vec<Slot> &slots, slice<JsString> names)
    -> bool {
    // A forward-only leaf cannot reinitialize a binding or bypass cleanup on a back edge.
    usize initialized{};
    for (auto pc = begin + usize(1); pc < end; ++pc) {
        const auto &ins = body[pc];
        switch (ins.op) {
        case Op::BindPattern: {
            const auto *name = script.binding_identifier(PatternId{ins.operand});
            if (!ins.flags || !name || initialized == scope.lexical_names.len() ||
                scope.lexical_names[initialized].name != *name)
                return false;
            ++initialized;
            break;
        }
        case Op::LoadBinding:
        case Op::LoadBindingForCall:
            if (ins.flags)
                return false;
            break;
        case Op::Jump:
        case Op::JumpIfFalse:
        case Op::JumpIfNullish:
        case Op::JumpIfNullishCallee:
            if (ins.operand <= pc || ins.operand > end)
                return false;
            break;
        case Op::Constant:
        case Op::LoadProperty:
        case Op::LoadNamedProperty:
        case Op::LoadPropertyForCall:
        case Op::LoadNamedPropertyForCall:
        case Op::LoadSlot:
        case Op::StoreSlot:
        case Op::MakeArray:
        case Op::Call:
        case Op::Construct:
        case Op::Drop:
        case Op::Dup:
        case Op::Swap:
        case Op::Unary:
        case Op::Binary:
        case Op::Relation:
        case Op::Throw:
        case Op::Return:
            break;
        default:
            return false;
        }
    }
    auto block = ScopeSlots::append(slots, scope, slots.len());
    if (block.is_none())
        return false;
    const auto depth = body[begin].scope_depth;
    auto reset = [&](Instruction &ins) {
        const auto op = block->reset(ins.span);
        ins = Instruction{op.op, op.operand, op.span, op.flags, depth};
    };
    reset(body[begin]);
    reset(body[end]);
    auto next = block->first;
    for (auto pc = begin + usize(1); pc < end; ++pc) {
        auto &ins = body[pc];
        ins.scope_depth = depth;
        if (ins.op == Op::BindPattern) {
            ins.op = Op::InitBindingSlot;
            ins.flags = unsigned(next.to_primitive());
            ++next;
        } else if (ins.op == Op::LoadBinding || ins.op == Op::LoadBindingForCall) {
            const bool call = ins.op == Op::LoadBindingForCall;
            const auto slot = block->find(slots, names[ins.operand]);
            if (slot == slots.len()) {
                ins.op = call ? Op::LoadOuterBindingForCall : Op::LoadOuterBinding;
            } else {
                ins.op = call ? Op::LoadBindingSlotForCall : Op::LoadBindingSlot;
                ins.operand = slot;
                ins.flags = 1;
            }
        }
    }
    return true;
}

auto mark_local_iterations(Vec<Instruction> &instructions, const Script &script, Vec<Slot> &slots,
                           slice<JsString> names, bool allow_slots) -> void {
    Vec<usize> scopes;
    Vec<usize> iterations;
    usize captured_until{};
    usize last_entry{};
    for (usize pc{}; pc < instructions.len(); ++pc) {
        const auto &instruction = instructions[pc];
        if (may_capture_scope(instruction, script))
            captured_until = pc + usize(1);
        switch (instruction.op) {
        case Op::EnterScope:
        case Op::EnterWith:
        case Op::EnterCatch:
            last_entry = pc;
            scopes.push(usize(pc));
            break;
        case Op::NextIteration:
            iterations.push(usize(pc));
            break;
        case Op::ExitScope: {
            // A capture anywhere in the scope, including a nested block, needs fresh bindings.
            const auto begin = scopes.pop().unwrap();
            while (!iterations.is_empty() && iterations[iterations.len() - usize(1)] > begin) {
                auto &next = instructions[iterations.pop().unwrap()];
                if (captured_until <= begin)
                    next.flags = Operation::reuse_iteration;
            }
            auto &entry = instructions[begin];
            if (!iterations.is_empty() && captured_until <= begin && entry.op == Op::EnterScope &&
                !entry.flags) {
                const auto &scope = script.scope(ScopeId{entry.operand});
                if (scope.lexical_names.is_empty() || !ScopeSlots::supports(scope))
                    break;
                if (allow_slots && begin == last_entry &&
                    layout_iteration_block(instructions, script, scope, begin, pc, slots, names))
                    break;
                entry.flags = Operation::reuse_block;
            }
            break;
        }
        default:
            break;
        }
    }
}

template <class Adjacent>
void mark_element_accesses(Vec<Instruction> &instructions, slice<Slot> slots, Adjacent adjacent) {
    const auto length = instructions.len();
    // Keep the key expression and the access executable when a fast indexed access misses.
    for (usize pc{}; pc + usize(2) < length; ++pc) {
        auto &base = instructions[pc];
        if (base.op != Op::LoadSlot || !adjacent(pc + usize(1)))
            continue;
        const auto key = instructions[pc + usize(1)].op;
        auto access = pc + usize(2);
        if (key == Op::LoadSlotNumber) {
            access += usize(instructions[access].flags);
            if (access >= length || is_comparison(instructions[access - usize(1)].operand))
                continue;
        } else if (key != Op::LoadSlot && key != Op::Constant)
            continue;
        const auto op = instructions[access].op;
        if ((op == Op::LoadProperty || op == Op::LoadPropertyForCall ||
             op == Op::ResolveProperty) &&
            adjacent(access) && access - pc <= usize(u32::MAX.to_primitive() - 16)) {
            base.op = Op::LoadSlotElement;
            base.flags = unsigned((access - pc).to_primitive());
            const bool store = op == Op::ResolveProperty;
            if (pc < usize(store ? 4 : 5) || access + usize(6) >= length)
                continue;
            const auto body = store ? pc : pc - usize(1);
            const auto &source = instructions[access + usize(1)];
            const auto extra = store && source.op == Op::LoadSlotNumber
                                   ? instructions[access + usize(2)].flags
                                   : 0;
            const auto back = access + usize(4) + usize(extra);
            if (back + usize(2) >= length || extra > u32::MAX.to_primitive() - 16 - base.flags ||
                instructions[body - usize(1)].operand <= back + usize(2))
                continue;
            auto &update = instructions[back];
            if (update.op != Op::UpdateSlotLoop ||
                instructions[back + usize(2)].operand != body - usize(4))
                continue;
            if (store) {
                if ((!extra && instructions[access].flags != Operation::direct_element_store) ||
                    instructions[back - usize(2)].op != Op::StoreReferenceDrop)
                    continue;
            } else {
                const auto &target = instructions[body];
                const auto &write = instructions[access + usize(2)];
                if (op != Op::LoadProperty || target.op != Op::LoadSlot ||
                    instructions[access + usize(1)].op != Op::Compound ||
                    write.op != Op::StoreSlotDrop || write.operand != target.operand ||
                    slots[target.operand].kind == SlotKind::Const)
                    continue;
            }
            auto next = body;
            while (next <= back && adjacent(next))
                ++next;
            if (next > back)
                update.flags |=
                    store ? Operation::element_store_loop : Operation::element_accumulation_loop;
        }
    }
}

auto add_literal_name(Vec<JsString> &names, const JsString &name) -> bool {
    for (const auto &prior : names)
        if (prior == name)
            return false;
    names.emplace_back(name);
    return true;
}

template <class T> auto direct_named_store(const T *field) -> bool {
    return field[1].op == Op::ResolveNamedProperty &&
           (field[2].op == Op::Constant || field[2].op == Op::LoadSlot) &&
           field[3].op == Op::StoreReferenceDrop && !field[3].flags && field[4].op == Op::Drop;
}

auto mark_fusions(Vec<Instruction> &instructions, const HandlerTable &table, slice<Slot> slots,
                  slice<Value> constants, slice<NamedProperty> properties,
                  Vec<Rc<LiteralLayout>> &layouts) -> void {
    const auto length = instructions.len();
    auto boundary = branch_targets(instructions.as_slice());
    for (const auto &handler : table.entries) {
        boundary[handler.begin] = true;
        boundary[handler.target] = true;
        if (handler.end < length)
            boundary[handler.end] = true;
        if (handler.is_finally() && handler.finally_end < length)
            boundary[handler.finally_end] = true;
    }

    auto adjacent = [&](usize pc) {
        return !boundary[pc] &&
               instructions[pc].scope_depth == instructions[pc - usize(1)].scope_depth;
    };
    for (usize pc{}; pc + usize(1) < length; ++pc) {
        auto &first = instructions[pc];
        const auto &second = instructions[pc + usize(1)];
        auto last = pc + usize(1);
        Op fused;
        switch (first.op) {
        case Op::CreateObject:
            for (auto key = pc + usize(1); length - key >= usize(4); key += usize(4)) {
                const auto *field = &instructions[key];
                if (field[0].op != Op::Constant || !constants[field[0].operand].is_String() ||
                    field[1].op != Op::ToPropertyKey ||
                    (field[2].op != Op::Constant && field[2].op != Op::LoadSlot &&
                     field[2].op != Op::LoadBinding) ||
                    field[3].op != Op::DefineObjectProperty || !adjacent(key) ||
                    !adjacent(key + usize(1)) || !adjacent(key + usize(2)) ||
                    !adjacent(key + usize(3)) || first.flags == u32::MAX.to_primitive())
                    break;
                ++first.flags;
            }
            // Bound duplicate checks and preallocation for large literals.
            if (first.flags > 1 && first.flags <= LiteralLayout::limit) {
                auto names = Vec<JsString>::with_capacity(usize(first.flags));
                for (auto key = pc + usize(1); key < pc + usize(4 * first.flags); key += usize(4)) {
                    const auto &name = constants[instructions[key].operand].as_String().value;
                    if (!add_literal_name(names, name))
                        break;
                    instructions[key + usize(3)].flags = Operation::initial_field;
                }
                if (names.len() == usize(first.flags)) {
                    layouts.push(make_rc<LiteralLayout>(rstd::move(names)));
                    instructions[pc + usize(4)].operand = layouts.len();
                }
            }
            if (first.flags && first.flags <= LiteralLayout::limit) {
                const auto next = pc + usize(1 + 4 * first.flags);
                if (next < length && adjacent(next) && instructions[next].op == Op::Call &&
                    !instructions[next].flags &&
                    (first.flags == 1 ||
                     instructions[next - usize(1)].flags == Operation::initial_field))
                    first.operand = instructions[next].operand;
            }
            continue;
        case Op::LoadSlot:
            if (length - pc < usize(5) || second.op != Op::Constant)
                continue;
            if (const auto &compound = instructions[pc + usize(2)];
                compound.op != Op::Compound ||
                compound.operand != usize(static_cast<unsigned>(Punctuator::PlusAssign)))
                continue;
            if (const auto &store = instructions[pc + usize(3)];
                store.op != Op::StoreSlot || store.operand != first.operand)
                continue;
            last = pc + usize(4);
            fused = Op::AddSlotConstantDrop;
            break;
        case Op::Binary:
            if (second.op != Op::JumpIfFalse || !is_comparison(first.operand))
                continue;
            fused = Op::CompareJumpIfFalse;
            break;
        case Op::StoreSlot:
            fused = Op::StoreSlotDrop;
            break;
        case Op::StoreReference:
            fused = Op::StoreReferenceDrop;
            break;
        case Op::UpdateSlot:
            fused = Op::UpdateSlotDrop;
            break;
        case Op::ResolveBinding:
            if (length - pc < usize(3) || second.op != Op::UpdateReference)
                continue;
            last = pc + usize(2);
            fused = Op::ResolveBindingUpdateDrop;
            break;
        default:
            continue;
        }
        if (fused != Op::CompareJumpIfFalse && instructions[last].op != Op::Drop)
            continue;

        auto next = pc + usize(1);
        while (next <= last && adjacent(next))
            ++next;
        if (next > last) {
            first.op = fused;
            pc = last;
        }
    }

    mark_dead_completions(instructions, slots, table, boundary.as_slice());
    for (usize pc(1); pc < length; ++pc) {
        const auto op = instructions[pc].op;
        if (op == Op::ResolveNamedProperty && pc + usize(1) < length && adjacent(pc + usize(1))) {
            const auto next = instructions[pc + usize(1)].op;
            if (next == Op::DeleteReference)
                instructions[pc].flags = Operation::delete_named;
            else if ((next == Op::Constant || next == Op::LoadSlot) && pc + usize(2) < length &&
                     adjacent(pc + usize(2)) &&
                     (instructions[pc + usize(2)].op == Op::StoreReference ||
                      instructions[pc + usize(2)].op == Op::StoreReferenceDrop))
                instructions[pc].flags = Operation::store_named_input;
        }
        if (op == Op::StoreSlotDrop && adjacent(pc) &&
            slots[instructions[pc].operand].kind != SlotKind::Const) {
            auto &source = instructions[pc - usize(1)];
            if (source.op == Op::Constant || source.op == Op::Compound)
                source.flags = Operation::store_local;
            else if (source.op == Op::StoreReference && slots[instructions[pc].operand].completion)
                // A direct property write may skip the store but must still run the completion
                // write.
                source.flags = Operation::store_local;
            continue;
        }
        if (op == Op::LoadReference && adjacent(pc)) {
            auto &target = instructions[pc - usize(1)];
            if (target.op == Op::ResolveBinding)
                target.op = Op::LoadBindingReference;
            continue;
        }
        if (op == Op::StoreReferenceDrop && pc >= usize(2) && adjacent(pc) &&
            adjacent(pc - usize(1))) {
            auto &target = instructions[pc - usize(2)];
            const auto input = instructions[pc - usize(1)].op;
            if (input == Op::LoadSlot || input == Op::Constant) {
                if (target.op == Op::ResolveBinding)
                    target.flags = Operation::direct_binding_store;
                else if (target.op == Op::ResolveProperty)
                    target.flags = Operation::direct_element_store;
            }
            continue;
        }
        if (op == Op::Call && pc >= usize(2) && instructions[pc].operand == usize(1) &&
            !instructions[pc].flags && adjacent(pc) && adjacent(pc - usize(1))) {
            auto &callee = instructions[pc - usize(2)];
            const auto argument = instructions[pc - usize(1)].op;
            const bool direct = argument == Op::Constant || argument == Op::LoadSlot;
            const bool method = callee.op == Op::LoadNamedPropertyForCall && pc >= usize(3) &&
                                (instructions[pc - usize(3)].op == Op::LoadSlotMethod ||
                                 instructions[pc - usize(3)].op == Op::LoadBindingMethod);
            if (callee.op == Op::LoadBindingForCall && direct)
                callee.flags = Operation::unary_call;
            if (method && (direct || argument == Op::LoadBinding)) {
                const auto next = pc + usize(1);
                const bool add =
                    next < length && adjacent(next) && instructions[next].op == Op::Binary &&
                    instructions[next].operand == usize(static_cast<unsigned>(Punctuator::Plus));
                callee.flags = add ? Operation::unary_call_add : Operation::unary_call;
            }
            continue;
        }
        if (op == Op::Jump && pc >= usize(2) && adjacent(pc)) {
            auto &update = instructions[pc - usize(2)];
            const auto target = instructions[pc].operand;
            const auto &test = instructions[target];
            if (target >= pc)
                continue;
            const auto from = table.covering(pc);
            const auto to = table.covering(target);
            if (from.is_some() != to.is_some() || (from.is_some() && *from != *to) ||
                table.cleanup(pc) != table.cleanup(target))
                continue;
            if (test.op == Op::LoadBinding && pc - target >= usize(7)) {
                auto &iteration = instructions[pc - usize(4)];
                auto &binding = instructions[pc - usize(3)];
                const auto &limit = instructions[target + usize(1)];
                if (binding.op != Op::ResolveBindingUpdateDrop || binding.operand != test.operand ||
                    test.scope_depth != binding.scope_depth || limit.op != Op::Constant ||
                    !constants[limit.operand].is_Number() ||
                    instructions[target + usize(2)].op != Op::CompareJumpIfFalse ||
                    !adjacent(target + usize(1)) || !adjacent(target + usize(2)))
                    continue;
                if (iteration.op == Op::NextIteration &&
                    iteration.flags == Operation::reuse_iteration && adjacent(pc - usize(3)))
                    iteration.op = Op::AdvanceIteration;
                else
                    binding.flags = Operation::advance_binding;
                continue;
            }
            if (update.op != Op::UpdateSlotDrop || test.op != Op::CompareSlotJumpIfFalse ||
                test.operand != update.operand || test.scope_depth != update.scope_depth)
                continue;
            update.op = Op::UpdateSlotLoop;
            const auto body_pc = target + usize(4);
            const auto update_pc = pc - usize(2);
            if (body_pc + usize(4) == update_pc && instructions[body_pc].op == Op::ResolveBinding &&
                instructions[body_pc].flags == Operation::direct_binding_store)
                update.flags |= Operation::binding_store_loop;
            if (body_pc + usize(5) == update_pc) {
                const auto *body = &instructions[body_pc];
                if (body->op == Op::AddSlotConstantDrop) {
                    if (slots[body->operand].kind != SlotKind::Const &&
                        constants[body[1].operand].is_Number())
                        update.flags |= Operation::accumulation_loop;
                } else if (body->op == Op::LoadSlot &&
                           (body[1].op == Op::LoadSlot || body[1].op == Op::Constant ||
                            body[1].op == Op::LoadBinding) &&
                           body[2].op == Op::Compound && body[3].op == Op::StoreSlotDrop &&
                           body[3].operand == body->operand &&
                           slots[body->operand].kind != SlotKind::Const &&
                           adjacent(body_pc + usize(1)) && adjacent(body_pc + usize(2)) &&
                           adjacent(body_pc + usize(3))) {
                    update.flags |= Operation::accumulation_loop;
                }
            }
            continue;
        }
        if (op == Op::UpdateReference) {
            auto &binding = instructions[pc - usize(1)];
            if (binding.op == Op::ResolveBinding && adjacent(pc)) {
                const auto next = pc + usize(1);
                binding.op = next < length && instructions[next].op == Op::DiscardCompletion &&
                                     adjacent(next)
                                 ? Op::ResolveBindingUpdateDiscard
                                 : Op::ResolveBindingUpdate;
            }
            continue;
        }
        if (op == Op::LoadNamedProperty || op == Op::LoadNamedPropertyForCall) {
            if (!adjacent(pc))
                continue;
            auto &base = instructions[pc - usize(1)];
            if (base.op == Op::LoadBinding)
                base.op =
                    op == Op::LoadNamedProperty ? Op::LoadBindingProperty : Op::LoadBindingMethod;
            else if (base.op == Op::LoadSlot)
                base.op = op == Op::LoadNamedProperty ? Op::LoadSlotProperty : Op::LoadSlotMethod;
            else if (base.op == Op::Call && !base.flags && op == Op::LoadNamedProperty)
                base.op = Op::CallProperty;
            continue;
        }
        if ((op != Op::Binary && op != Op::CompareJumpIfFalse) || !adjacent(pc))
            continue;
        auto &right = instructions[pc - usize(1)];
        if (op == Op::Binary) {
            if (right.op == Op::Constant)
                right.op = Op::BinaryConstant;
        } else if (pc >= usize(2) && adjacent(pc - usize(1)) &&
                   (right.op == Op::Constant || right.op == Op::LoadSlot)) {
            auto &left = instructions[pc - usize(2)];
            if (left.op == Op::LoadSlot)
                left.op = Op::CompareSlotJumpIfFalse;
        }
    }

    for (usize pc(1); pc < length; ++pc) {
        auto &first = instructions[pc];
        if (first.op != Op::BinaryConstant)
            continue;
        auto &base = instructions[pc - usize(1)];
        if (base.op != Op::LoadBinding && base.op != Op::LoadSlot)
            continue;
        // The first constant records the number of following instructions to charge together.
        auto next = pc;
        while (next < length && instructions[next].op == Op::BinaryConstant && adjacent(next) &&
               constants[instructions[next].operand].is_Number() &&
               first.flags <= u32::MAX.to_primitive() - 2) {
            auto &operation = instructions[next + usize(1)];
            const auto op = static_cast<Punctuator>(operation.operand.to_primitive());
            if (op >= Punctuator::LeftShift && op <= Punctuator::BitXor) {
                const auto &right = constants[instructions[next].operand];
                operation.op = Op::BinaryInt32;
                operation.flags = number::to_uint32(right.as_Number().value);
            }
            first.flags += 2;
            next += usize(2);
            if (is_comparison(instructions[next - usize(1)].operand))
                break;
        }
        if (!first.flags)
            continue;
        base.op = base.op == Op::LoadSlot ? Op::LoadSlotNumber : Op::LoadBindingNumber;
    }
    for (usize pc{}; pc + usize(3) < length; ++pc) {
        auto &callee = instructions[pc];
        const auto &receiver = instructions[pc + usize(1)];
        if (callee.op != Op::LoadSlot || receiver.op != Op::Constant ||
            !constants[receiver.operand].is_Undefined() || !adjacent(pc + usize(1)))
            continue;
        auto next = pc + usize(2);
        for (unsigned argc = 1; argc <= 2; ++argc) {
            if (next >= length || !adjacent(next))
                break;
            const auto input = instructions[next++].op;
            if (input == Op::LoadSlotNumber)
                next += usize(instructions[next].flags);
            else if (input != Op::LoadSlot && input != Op::Constant)
                break;
            if (next >= length || !adjacent(next))
                break;
            const auto &call = instructions[next];
            if (call.op == Op::Call && !call.flags && call.operand == usize(argc)) {
                callee.op = Op::LoadSlotCall;
                callee.flags = argc;
                break;
            }
        }
    }
    for (usize pc(1); pc < length; ++pc) {
        const auto &init = instructions[pc];
        if (init.op != Op::InitSlot || !adjacent(pc))
            continue;
        auto &create = instructions[pc - usize(1)];
        if (create.op != Op::CreateObject || create.flags)
            continue;
        Vec<JsString> names;
        constexpr auto width = Operation::store_width;
        for (auto pos = pc + usize(1); length - pos >= usize(width); pos += usize(width)) {
            if (names.len() == usize(LiteralLayout::limit))
                break;
            const auto *field = &instructions[pos];
            if (field->op != Op::LoadSlot || field->operand != init.operand ||
                !direct_named_store(field))
                break;
            auto end = pos;
            while (end < pos + usize(width) && adjacent(end))
                ++end;
            const auto &key = properties[field[1].operand].key;
            if (end != pos + usize(width) || !key.is_string() ||
                !add_literal_name(names, key.string()))
                break;
        }
        if (names.is_empty())
            continue;
        create.op = Op::CreateObjectStores;
        create.flags = static_cast<unsigned>(names.len().to_primitive());
        if (create.flags > 1) {
            create.operand = layouts.len();
            layouts.push(make_rc<LiteralLayout>(rstd::move(names)));
        }
    }
    mark_element_accesses(instructions, slots, adjacent);
    mark_repeated_calls(instructions, constants, properties, boundary.as_slice());
    for (usize pc(1); pc < length; ++pc) {
        const auto &call = instructions[pc];
        if (call.op != Op::Call || call.flags || !adjacent(pc) || call.operand < usize(2) ||
            call.operand >= pc ||
            call.operand > usize(u32::MAX.to_primitive() - Operation::binding_arguments))
            continue;
        const auto start = pc - call.operand;
        auto &callee = instructions[start - usize(1)];
        if (callee.op != Op::LoadBindingForCall || callee.flags)
            continue;
        auto next = start;
        while (next < pc && adjacent(next) && instructions[next].op == Op::LoadBinding &&
               !instructions[next].flags)
            ++next;
        if (next == pc)
            callee.flags = Operation::binding_arguments + unsigned(call.operand.to_primitive());
    }
}

} // namespace vecjs::bytecode

export namespace vecjs::bytecode {

class Code {
    friend class Frame;
    [[gnu::always_inline]] static inline void
    evaluate_number_constants(Value &left, const Operation *first, const Value *constants) {
        for (unsigned i = 0; i < first->flags; i += 2) {
            const auto &operation = first[i + 1];
            const auto op = static_cast<Punctuator>(operation.operand.to_primitive());
            if (operation.op == Op::BinaryInt32) {
                operators::apply_bitwise(op, left.as_Number().value, operation.flags);
            } else {
                const auto &right = constants[first[i].operand.to_primitive()];
                operators::apply_number_binary(op, left, right.as_Number().value);
            }
        }
    }

    class Verified {
        Verified() = default;
        friend class Code;
    };

    static auto next_identity() -> rstd::uint64_t {
        static rstd::uint64_t next = 1;
        auto id = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
        if (!id)
            rstd::panic("bytecode identity exhausted");
        return id;
    }
    const rstd::uint64_t identity_{next_identity()};
    Source source_;
    Vec<Operation> operations_;
    Vec<unsigned> depths_;
    rstd::sync::OnceLock<Vec<Instruction>> inspection_;
    Vec<Value> constants_;
    Vec<NamedProperty> named_properties_;
    Vec<JsString> binding_names_;
    Vec<Rc<LiteralLayout>> literal_layouts_;
    Vec<Slot> slots_;
    FrameLayout layout_;
    bool needs_function_environment_;
    // A slot layout alone cannot prove the function's scope and receiver are unobservable.
    friend class BodyCompiler;
    bool stores_generator_parameters_{};
    HandlerTable handler_table_;
    SuspensionMode suspension_;
    usize iterator_slots_;
    Option<Script> script_;
    enum class ReturnKind {
        None,
        Binding,
        BindingUpdate,
        BindingBinary,
        Closure,
        InitializedClosure,
        InitializeReceiver,
        InitializeFields,
        Parameter,
        Constant,
        Field,
        Binary,
        BinaryParameters,
        NumberChain,
        UpdateNumbers,
        Arithmetic,
        CallArithmetic,
        LocalArithmetic,
        Conditional
    };
    struct ReturnPath {
        ReturnKind kind{};
        Punctuator operation{};
        usize source{};
        usize right{};
        usize instructions{};
    };
    struct ConditionalReturn {
        ReturnPath taken;
        ReturnPath alternate;
    };
    ReturnPath return_path_;
    Option<Box<ConditionalReturn>> conditional_return_;

    static constexpr unsigned numeric_slot_limit = 8;
    struct NumericUpdate {
        enum class Kind : rstd::uint8_t { Store, Guard, Return };
        Kind kind;
        Punctuator op;
        rstd::uint8_t left;
        rstd::uint8_t right;
        rstd::uint8_t output;
        rstd::uint8_t instructions;
        rstd::uint8_t folded;
        double constant;
    };
    Option<Box<Vec<NumericUpdate>>> numeric_updates_;

    struct CaptureInfo {
        Rc<CaptureLayout> layout;
        Rc<CaptureLayout> closed;
        FunctionId function{};
        Vec<FunctionId> array;
        Vec<CaptureLayout::Initializer> writes;
        usize bindings{};
        rstd::uint64_t extra_steps{};
        void project(const Script &script) {
            closed = layout->project(script, function, array.as_slice(), writes.as_slice());
        }
    };
    Option<Box<CaptureInfo>> capture_;

    // Only forward acyclic numeric expressions. A conditional can skip one write, never an
    // initialization. Every readable slot is therefore initialized on every incoming path.
    void classify_local_arithmetic(usize start) {
        if (slots_.len() > usize(numeric_slot_limit) || !has_lexical_slots())
            return;
        using Kind = NumericUpdate::Kind;
        Vec<NumericUpdate> updates;
        auto live = parameter_count();
        bool guarded = false;
        for (auto pc = start; pc + usize(3) < operations_.len();) {
            const auto begin = pc;
            const auto *group = &operations_[pc];
            if (group->operand >= live)
                return;
            NumericUpdate update{};
            update.left = unsigned(group->operand.to_primitive());
            const auto &right = group[1];
            if (right.op == Op::LoadSlot && right.operand < live) {
                update.right = unsigned(right.operand.to_primitive());
            } else if ((right.op == Op::Constant || right.op == Op::BinaryConstant) &&
                       constants_[right.operand].is_Number()) {
                update.right = numeric_slot_limit;
                update.constant = constants_[right.operand].as_Number().value;
            } else {
                return;
            }
            const auto &op = group[2];
            const auto &sink = group[3];
            update.op = static_cast<Punctuator>(op.operand.to_primitive());
            if (group->op == Op::CompareSlotJumpIfFalse) {
                if (guarded || op.op != Op::CompareJumpIfFalse || sink.op != Op::JumpIfFalse ||
                    sink.operand != pc + usize(9))
                    return;
                update.kind = Kind::Guard;
                update.folded = 1;
                guarded = true;
                pc += usize(4);
            } else {
                const bool add = group->op == Op::AddSlotConstantDrop;
                if (!add && group->op != Op::LoadSlot && group->op != Op::LoadSlotNumber)
                    return;
                if (op.op == Op::Compound)
                    update.op = operators::assignment_operation(update.op);
                else if ((op.op != Op::Binary && op.op != Op::BinaryInt32) ||
                         is_comparison(op.operand))
                    return;
                if (sink.op == Op::Return && !guarded) {
                    update.kind = Kind::Return;
                    update.instructions = 4;
                    updates.push(rstd::move(update));
                    numeric_updates_ = Some(Box<Vec<NumericUpdate>>::make(rstd::move(updates)));
                    return_path_.kind = ReturnKind::LocalArithmetic;
                    return_path_.source = start;
                    return;
                }
                update.kind = Kind::Store;
                if (sink.op == Op::InitSlot && !guarded && sink.operand == live) {
                    ++live;
                    pc += usize(4);
                } else if (sink.op == (add ? Op::StoreSlot : Op::StoreSlotDrop) &&
                           sink.operand < live && slots_[sink.operand].kind == SlotKind::Let) {
                    update.folded = add ? 4 : 1;
                    pc += usize(5);
                    guarded = false;
                } else {
                    return;
                }
                update.output = unsigned(sink.operand.to_primitive());
            }
            update.instructions = (pc - begin).to_primitive() - update.folded;
            updates.push(rstd::move(update));
        }
    }

    template <class Context>
    [[gnu::noinline]] auto try_local_arithmetic(Context &context, rstd::uint64_t steps) const
        -> bool {
        using Kind = NumericUpdate::Kind;
        double slots[numeric_slot_limit];
        const auto args = context.arguments;
        if (args.len() < parameter_count())
            return false;
        for (usize i{}; i < parameter_count(); ++i) {
            if (!args[i].is_Number())
                return false;
            slots[i.to_primitive()] = args[i].as_Number().value;
        }
        auto count = return_path_.source.to_primitive();
        bool skip = false;
        for (const auto &update : **numeric_updates_) {
            if (skip) {
                skip = false;
                continue;
            }
            const auto left = slots[update.left];
            const auto right =
                update.right == numeric_slot_limit ? update.constant : slots[update.right];
            count += update.instructions;
            steps += update.folded;
            if (update.kind == Kind::Guard) {
                skip = !operators::compare_numbers(update.op, left, right);
                continue;
            }
            auto result = Value::Number(left);
            operators::apply_number_binary(update.op, result, right);
            if (update.kind == Kind::Return) {
                if (!context.charge_return(steps, count))
                    return false;
                context.callee.replace_Number(result.as_Number().value);
                return true;
            }
            slots[update.output] = result.as_Number().value;
        }
        rstd::unreachable();
    }

    void classify_path(ReturnPath &result, usize start, usize prefix) const {
        auto pc = start;
        bool only_parameters = true;
        bool binding = false;
        bool binary = false;
        auto at = [&](Op op) { return pc < operations_.len() && operations_[pc].op == op; };
        auto input = [&](bool right) {
            if ((at(Op::LoadBinding) || at(Op::LoadBindingNumber)) && !operations_[pc].flags) {
                binding = true;
                only_parameters = false;
                ++pc;
                return true;
            }
            if (at(Op::Constant) || (right && at(Op::BinaryConstant))) {
                only_parameters = false;
                ++pc;
                return true;
            }
            if ((!at(Op::LoadSlot) && !at(Op::LoadSlotNumber) && !at(Op::LoadSlotProperty)) ||
                operations_[pc].operand >= parameter_count())
                return false;
            ++pc;
            if (at(Op::LoadNamedProperty)) {
                only_parameters = false;
                ++pc;
            }
            return true;
        };
        result.source = pc;
        if (at(Op::LoadSlotNumber) && operations_[pc].operand < parameter_count()) {
            const auto first = pc + usize(1);
            if (first >= operations_.len())
                return;
            const auto end = first + usize(operations_[first].flags);
            if (end < operations_.len() && operations_[end].op == Op::Return) {
                result.kind = ReturnKind::NumberChain;
                result.instructions = prefix + (end - start) + usize(1);
                return;
            }
        }
        if (!input(false))
            return;
        result.right = pc;
        if (input(true)) {
            if ((!at(Op::Binary) && !at(Op::BinaryInt32)) || (binding && pc != start + usize(2)))
                return;
            binary = true;
            result.operation = static_cast<Punctuator>(operations_[pc++].operand.to_primitive());
        }
        // A fresh lexical slot may copy the result once without observing or converting it.
        if (operations_.len() - pc >= usize(2) && operations_[pc].op == Op::InitSlot &&
            operations_[pc + usize(1)].op == Op::LoadSlot &&
            operations_[pc].operand == operations_[pc + usize(1)].operand)
            pc += usize(2);
        if (!at(Op::Return))
            return;
        result.instructions = prefix + (pc - start) + usize(1);
        const auto &source = operations_[result.source];
        const auto &next = operations_[result.source + usize(1)];
        if (binary && only_parameters) {
            result.kind = ReturnKind::BinaryParameters;
            result.source = source.operand;
            result.right = next.operand;
            return;
        }
        if (binary) {
            result.kind = binding ? ReturnKind::BindingBinary : ReturnKind::Binary;
            return;
        }
        if (next.op == Op::LoadNamedProperty) {
            result.kind = ReturnKind::Field;
            result.source = source.operand;
            result.right = next.operand;
            return;
        }
        result.kind = binding                     ? ReturnKind::Binding
                      : source.op == Op::Constant ? ReturnKind::Constant
                                                  : ReturnKind::Parameter;
        result.source = source.operand;
    }

    void classify_arithmetic(usize first) {
        const auto &input = operations_[first];
        auto pc = first + usize(1);
        auto parameter = [](Op op) { return op == Op::LoadSlot || op == Op::LoadSlotNumber; };
        if (input.operand >= parameter_count())
            return;
        const bool call = input.op == Op::LoadSlotCall && input.flags == 1;
        if (call) {
            if (operations_.len() - pc < usize(4) ||
                operations_[pc + usize(1)].op != Op::LoadSlot ||
                operations_[pc + usize(1)].operand >= parameter_count() ||
                operations_[pc + usize(2)].op != Op::Call)
                return;
            pc += usize(3);
        } else if (!parameter(input.op))
            return;
        auto next_local = parameter_count();
        while (pc + usize(1) < operations_.len()) {
            const auto &source = operations_[pc];
            const auto &op = operations_[pc + usize(1)];
            if (source.op == Op::InitSlot && parameter(op.op) && op.operand == source.operand &&
                op.operand >= next_local && has_lexical_slot(slots_[op.operand].kind)) {
                // The temporary is initialized once and immediately becomes the accumulator.
                next_local = op.operand + usize(1);
            } else {
                if ((op.op != Op::Binary && op.op != Op::BinaryInt32) || is_comparison(op.operand))
                    break;
                if (source.op == Op::BinaryConstant) {
                    if (!constants_[source.operand].is_Number())
                        return;
                } else if (source.op != Op::LoadSlot || source.operand >= parameter_count())
                    return;
            }
            pc += usize(2);
        }
        if (pc >= operations_.len() || operations_[pc].op != Op::Return)
            return;
        return_path_.kind = call ? ReturnKind::CallArithmetic : ReturnKind::Arithmetic;
        return_path_.source = first;
        return_path_.right = pc;
        return_path_.instructions = pc + usize(1);
    }

    auto classify_receiver() -> bool {
        constexpr auto store_width = Operation::store_width;
        const auto size = operations_.len().to_primitive();
        if (size < store_width + 2 || size > store_width * LiteralLayout::limit + 2 ||
            (size - 2) % store_width)
            return false;
        const auto *body = operations_.data();
        if (body[0].op != Op::LoadThis || body[size - 2].op != Op::Constant ||
            !constants_[body[size - 2].operand].is_Undefined() || body[size - 1].op != Op::Return)
            return false;
        const auto count = (size - 2) / store_width;
        Vec<JsString> names;
        for (unsigned i = 0; i < count; ++i) {
            const auto *field = body + i * store_width;
            if (field[0].op != Op::LoadThis || !direct_named_store(field) ||
                (field[2].op == Op::LoadSlot && field[2].operand >= parameter_count()))
                return false;
            if (count > 1) {
                const auto &key = named_property(field[1].operand).key;
                if (!key.is_string() || !add_literal_name(names, key.string()))
                    return false;
            }
        }
        return_path_.instructions = operations_.len();
        if (count == 1) {
            return_path_.kind = ReturnKind::InitializeReceiver;
        } else {
            return_path_.kind = ReturnKind::InitializeFields;
            return_path_.right = literal_layouts_.len();
            literal_layouts_.push(make_rc<LiteralLayout>(rstd::move(names)));
        }
        return true;
    }

    static void link_local_iteration(Vec<Operation> &body, usize header) {
        const auto pc = body.len();
        if (header >= pc || pc - header < usize(8))
            return;
        auto &iteration = body[pc - usize(4)];
        const auto &update = body[pc - usize(3)];
        const auto *test = &body[header];
        if (iteration.op != Op::LocalIteration || update.op != Op::UpdateBindingSlot ||
            test->op != Op::LoadBindingSlot || test->operand != update.operand ||
            (test[1].op != Op::Constant && test[1].op != Op::LoadBindingSlot) ||
            test[2].op != Op::CompareJumpIfFalse)
            return;
        // Fold the update, drop and branch, preserving all three lookup costs.
        iteration.flags = 3 + update.update_lookups() + test->flags +
                          (test[1].op == Op::Constant ? 0 : test[1].flags);
        iteration.operand = header;
    }

    auto layout_generator_scopes(const FunctionInfo &function) -> bool {
        if (!handlers().is_empty())
            return false;
        Vec<Slot> slots;
        Vec<ScopeSlots> scopes;
        for (const auto &parameter : function.parameter_names)
            slots.push(Slot{JsString(parameter.name), SlotKind::Parameter});
        auto open = [&](const ScopeInfo &scope, usize first) {
            if (!ScopeSlots::supports(scope))
                return false;
            auto block = ScopeSlots::append(slots, scope, first);
            if (block.is_none())
                return false;
            scopes.push(rstd::move(*block));
            return true;
        };
        if (!open(script().scope(function.scope), usize()))
            return false;

        // Keep the verified operations intact until every name and control edge is local.
        auto operations = Vec<Operation>::with_capacity(operations_.len());
        for (usize pc{}; pc < operations_.len(); ++pc) {
            auto ins = operations_[pc];
            switch (ins.op) {
            case Op::EnterScope: {
                const auto &scope = script().scope(ScopeId{ins.operand});
                if (scope.lexical_names.is_empty() ||
                    (ins.flags && ins.flags != Operation::reuse_block) || !open(scope, slots.len()))
                    return false;
                ins = scopes[scopes.len() - usize(1)].reset(ins.span);
                break;
            }
            case Op::ExitScope:
                ins = scopes.pop().unwrap().reset(ins.span);
                break;
            case Op::BindPattern: {
                const auto *name = script().binding_identifier(PatternId{ins.operand});
                if (!ins.flags || !name)
                    return false;
                const auto &block = scopes[scopes.len() - usize(1)];
                const auto slot = block.find(slots, *name);
                if (slot == slots.len() || !has_lexical_slot(slots[slot].kind))
                    return false;
                ins.op = Op::InitBindingSlot;
                ins.flags = unsigned(slot.to_primitive());
                break;
            }
            case Op::LoadBindingNumber:
            case Op::LoadBinding:
            case Op::ResolveBindingUpdateDrop: {
                const auto &name = binding_names_[ins.operand];
                auto index = scopes.len();
                auto slot = slots.len();
                while (index != usize() && slot == slots.len())
                    slot = scopes[--index].find(slots, name);
                const auto steps = scopes.len() - index;
                if (slot == slots.len() ||
                    steps > usize(u32::MAX.to_primitive() >> Operation::update_bits))
                    return false;
                if (ins.op != Op::ResolveBindingUpdateDrop) {
                    ins.op =
                        ins.op == Op::LoadBinding ? Op::LoadBindingSlot : Op::LoadBindingSlotNumber;
                    ins.flags = unsigned(steps.to_primitive());
                } else {
                    if (slots[slot].kind != SlotKind::Let)
                        return false;
                    ins.op = Op::UpdateBindingSlot;
                    ins.flags = (unsigned(steps.to_primitive()) << Operation::update_bits) |
                                operations_[pc + usize(1)].flags;
                }
                ins.operand = slot;
                break;
            }
            case Op::UpdateReference:
                if (pc == usize() || operations_[pc - usize(1)].op != Op::ResolveBindingUpdateDrop)
                    return false;
                break;
            case Op::NextIteration:
                if (ins.flags != Operation::reuse_iteration)
                    return false;
                [[fallthrough]];
            case Op::AdvanceIteration:
                ins = Operation{Op::LocalIteration, 0, {}, ins.span};
                break;
            case Op::Jump:
            case Op::JumpIfFalse:
                if (scope_depth_at(pc) != scope_depth_at(ins.operand))
                    return false;
                if (ins.op == Op::Jump)
                    link_local_iteration(operations, ins.operand);
                break;
            case Op::Constant:
            case Op::Drop:
            case Op::Unary:
            case Op::Binary:
            case Op::BinaryConstant:
            case Op::BinaryInt32:
            case Op::CompareJumpIfFalse:
            case Op::Yield:
            case Op::Throw:
            case Op::Return:
                break;
            default:
                return false;
            }
            operations.push(rstd::move(ins));
        }
        if (slots.len() == function.parameter_names.len())
            return false;
        operations_ = rstd::move(operations);
        slots_ = rstd::move(slots);
        layout_.parameters = function.parameter_names.len();
        layout_.lexical_slots = true;
        layout_.maximum.references = {};
        binding_names_ = Vec<JsString>{};
        depths_ = Vec<unsigned>{};
        return true;
    }

    void set_capture_layout(Rc<CaptureLayout> layout, bool allow_projection) {
        if (!layout)
            return;
        capture_ = Some(Box<CaptureInfo>::make());
        auto &entry = **capture_;
        entry.layout = rstd::move(layout);
        if (!handlers().is_empty())
            return;
        auto closure = [&](usize expression) {
            return script().expression(ExpressionId{expression}).data.as_Function().function;
        };
        if (return_path_.kind == ReturnKind::Closure) {
            entry.function = closure(return_path_.source);
            if (allow_projection)
                entry.project(script());
            return;
        }

        // Only a straight line of own binding initializers can precede closure publication.
        const auto &slots = *entry.layout;
        Vec<CaptureLayout::Initializer> writes;
        usize bindings{};
        rstd::uint64_t extra_steps{};
        usize instructions{};
        usize pc{};
        while (operations_.len() - pc >= usize(2)) {
            const auto &first = operations_[pc];
            if (first.op == Op::CreateClosure && !first.flags) {
                auto end = pc + usize(1);
                while (end < operations_.len() && operations_[end].op == Op::CreateClosure &&
                       !operations_[end].flags)
                    ++end;
                const auto count = end - pc;
                if (end < operations_.len() && count == usize(1) &&
                    operations_[end].op == Op::Return) {
                    entry.function = closure(first.operand);
                } else {
                    if (operations_.len() - end < usize(2) ||
                        operations_[end].op != Op::MakeArray || operations_[end].operand != count ||
                        operations_[end + usize(1)].op != Op::Return)
                        return;
                    entry.array.reserve(count);
                    for (auto i = pc; i < end; ++i)
                        entry.array.push(closure(operations_[i].operand));
                    ++instructions;
                }
                return_path_.kind = ReturnKind::InitializedClosure;
                return_path_.instructions = instructions + count + usize(1);
                entry.writes = rstd::move(writes);
                entry.bindings = bindings;
                entry.extra_steps = extra_steps;
                if (allow_projection)
                    entry.project(script());
                return;
            }
            const bool assignment = first.op == Op::ResolveBinding;
            if (assignment && (operations_.len() - pc < usize(4) ||
                               (first.flags && first.flags != Operation::direct_binding_store)))
                return;
            const auto &input = operations_[pc + usize(assignment ? 1 : 0)];
            const bool constant = input.op == Op::Constant;
            auto source = input.operand;
            if (!constant) {
                if (input.op != Op::LoadBinding || input.flags)
                    return;
                auto parameter = slots.find(binding_names_[source]);
                if (parameter.is_none() || *parameter >= slots.parameters())
                    return;
                source = *parameter;
                ++extra_steps;
            }
            Option<usize> destination;
            if (assignment) {
                const auto &store = operations_[pc + usize(2)];
                if (store.op != Op::StoreReferenceDrop || store.flags ||
                    operations_[pc + usize(3)].op != Op::Drop)
                    return;
                destination = slots.find(binding_names_[first.operand]);
                pc += usize(4);
                instructions += usize(3);
                extra_steps += 2; // Resolve the binding and discard the fused result.
            } else {
                const auto &bind = operations_[pc + usize(1)];
                if (bind.op != Op::BindPattern || !bind.flags)
                    return;
                const auto *name = script().binding_identifier(PatternId{bind.operand});
                if (!name)
                    return;
                destination = slots.find(*name);
                pc += usize(2);
                instructions += usize(2);
                ++bindings;
            }
            if (destination.is_none() || *destination < slots.parameters() ||
                slots.is_lexical(*destination) == assignment)
                return;
            writes.push(CaptureLayout::Initializer{*destination, source, constant});
        }
    }

    void classify_return() {
        if (suspension_ != SuspensionMode::None || !handlers().is_empty())
            return;
        if (has_binding_context() || needs_function_environment_) {
            if (needs_function_environment_ && operations_.len() >= usize(2) &&
                operations_[usize()].op == Op::CreateClosure && !operations_[usize()].flags &&
                operations_[usize(1)].op == Op::Return) {
                return_path_.kind = ReturnKind::Closure;
                return_path_.source = operations_[usize()].operand;
                return_path_.instructions = usize(2);
            }
            return;
        }
        if (classify_receiver())
            return;
        usize pc{};
        while (pc < operations_.len() && operations_[pc].op == Op::ResetSlot)
            ++pc;
        if (pc >= operations_.len())
            return;
        const auto &test = operations_[pc];
        if (test.op == Op::ResolveBindingUpdateDrop && operations_.len() - pc > usize(3) &&
            operations_[pc + usize(1)].op == Op::UpdateReference &&
            operations_[pc + usize(2)].op == Op::Drop) {
            ReturnPath path;
            classify_path(path, pc + usize(3), pc + usize(3));
            if (path.kind == ReturnKind::NumberChain &&
                !is_comparison(operations_[path.instructions - usize(2)].operand)) {
                path.kind = ReturnKind::UpdateNumbers;
                return_path_ = path;
            }
            return;
        }
        if (test.op == Op::ResolveBindingUpdate && operations_.len() - pc >= usize(3) &&
            operations_[pc + usize(1)].op == Op::UpdateReference &&
            operations_[pc + usize(2)].op == Op::Return) {
            return_path_.kind = ReturnKind::BindingUpdate;
            return_path_.source = pc;
            return_path_.instructions = pc + usize(3);
            return;
        }
        if (test.op != Op::CompareSlotJumpIfFalse) {
            classify_path(return_path_, pc, pc);
            if (return_path_.kind == ReturnKind::None)
                classify_arithmetic(pc);
            if (return_path_.kind == ReturnKind::None)
                classify_local_arithmetic(pc);
            return;
        }
        if (test.operand >= parameter_count() || operations_.len() - pc < usize(4))
            return;
        const auto &right = operations_[pc + usize(1)];
        if (right.op != Op::Constant &&
            (right.op != Op::LoadSlot || right.operand >= parameter_count()))
            return;
        const auto &jump = operations_[pc + usize(3)];
        if (operations_[pc + usize(2)].op != Op::CompareJumpIfFalse || jump.op != Op::JumpIfFalse ||
            jump.operand <= pc + usize(3))
            return;
        // The fused comparison counts three instructions and a separate branch step.
        const auto prefix = pc + usize(3);
        ConditionalReturn paths;
        classify_path(paths.taken, pc + usize(4), prefix);
        classify_path(paths.alternate, jump.operand, prefix);
        if (paths.taken.kind < ReturnKind::Parameter ||
            paths.alternate.kind < ReturnKind::Parameter)
            return;
        conditional_return_ = Some(Box<ConditionalReturn>::make(rstd::move(paths)));
        return_path_.kind = ReturnKind::Conditional;
        return_path_.source = pc;
    }

  public:
    Code(Verified, Source source, Vec<Instruction> instructions, Vec<Value> constants,
         Vec<Slot> slots, FrameLayout layout, bool needs_function_environment,
         HandlerTable handler_table, SuspensionMode suspension, usize iterator_slots,
         Option<Script> script, Vec<NamedProperty> named_properties, Vec<JsString> binding_names)
        : source_(rstd::move(source)), constants_(rstd::move(constants)),
          named_properties_(rstd::move(named_properties)),
          binding_names_(rstd::move(binding_names)), slots_(rstd::move(slots)), layout_(layout),
          needs_function_environment_(needs_function_environment),
          handler_table_(rstd::move(handler_table)), suspension_(suspension),
          iterator_slots_(iterator_slots), script_(rstd::move(script)) {
        operations_.reserve(instructions.len());
        for (const auto &instruction : instructions) {
            if (instruction.scope_depth && depths_.is_empty()) {
                depths_.reserve(instructions.len());
                depths_.resize(operations_.len(), 0u);
            }
            if (instruction.scope_depth || !depths_.is_empty())
                depths_.push(unsigned(instruction.scope_depth));
            operations_.push(Operation{instruction.op, instruction.flags, instruction.operand,
                                       instruction.span});
        }
    }
    Code(const Code &) = delete;
    auto operator=(const Code &) -> Code & = delete;

    static auto create(Source source, Vec<Instruction> instructions, Vec<Value> constants,
                       Vec<Slot> slots, bool optimize = false,
                       bool needs_function_environment = false, Vec<ExceptionHandler> handlers = {},
                       SuspensionMode suspension = SuspensionMode::None, usize iterator_slots = {},
                       Option<Script> script = None(), Vec<NamedProperty> named_properties = {},
                       Vec<JsString> binding_names = {}) -> Result<Rc<Code>, Diagnostic> {
        auto handler_table =
            rstd_try(build_handlers(source, instructions.as_slice(), rstd::move(handlers)));
        const auto *parsed = script.is_some() ? &*script : nullptr;
        auto layout = rstd_try(verify(source, instructions.as_slice(), constants.as_slice(),
                                      slots.as_slice(), handler_table, suspension, iterator_slots,
                                      parsed, named_properties.as_slice(), binding_names.len()));
        // Compaction does not yet remap protection or scope boundaries.
        if (optimize && handler_table.entries.is_empty() && !parsed) {
            instructions = optimize_instructions(rstd::move(instructions), constants.as_slice());
            layout = rstd_try(verify(source, instructions.as_slice(), constants.as_slice(),
                                     slots.as_slice(), handler_table, suspension, iterator_slots,
                                     parsed, named_properties.as_slice(), binding_names.len()));
        }
        for (auto &property : named_properties)
            property.string_kind = property.key.string_property_kind();
        if (optimize && layout.has_iterations &&
            (suspension == SuspensionMode::None || suspension == SuspensionMode::Yield)) {
            const auto count = slots.len();
            mark_local_iterations(instructions, *parsed, slots, binding_names.as_slice(),
                                  suspension == SuspensionMode::None &&
                                      handler_table.entries.is_empty());
            layout.lexical_slots |= slots.len() != count;
        }
        Vec<Rc<LiteralLayout>> layouts;
        if (optimize)
            mark_fusions(instructions, handler_table, slots.as_slice(), constants.as_slice(),
                         named_properties.as_slice(), layouts);
        auto code = make_rc<Code>(Verified{}, rstd::move(source), rstd::move(instructions),
                                  rstd::move(constants), rstd::move(slots), layout,
                                  needs_function_environment, rstd::move(handler_table), suspension,
                                  iterator_slots, rstd::move(script), rstd::move(named_properties),
                                  rstd::move(binding_names));
        code.get()->literal_layouts_ = rstd::move(layouts);
        if (optimize)
            code.get()->classify_return();
        return Ok(rstd::move(code));
    }

    template <class Context>
    auto try_forward_numeric_leaf(Context &context, rstd::uint64_t steps) const -> bool {
        const auto &path = return_path_;
        if (path.kind == ReturnKind::LocalArithmetic)
            return try_local_arithmetic(context, steps);
        if (path.kind == ReturnKind::Arithmetic)
            return try_forward_arithmetic(context, path, steps);
        if (path.kind == ReturnKind::UpdateNumbers ||
            (path.kind == ReturnKind::NumberChain &&
             !is_comparison(operations_[path.instructions - usize(2)].operand)))
            return try_forward_numbers(context, path, steps);
        if (path.kind == ReturnKind::BinaryParameters &&
            !is_comparison(usize(static_cast<unsigned>(path.operation))))
            return try_forward_expression(context, path, steps);
        return false;
    }

    inline auto requires_forwarded_call() const -> bool {
        return return_path_.kind == ReturnKind::CallArithmetic;
    }
    inline auto can_forward_return() const -> bool {
        return return_path_.kind >= ReturnKind::Parameter;
    }

    template <class Charge> inline auto try_forward_capture(Charge charge) const -> bool {
        const auto &path = return_path_;
        if (capture_.is_none() ||
            (path.kind != ReturnKind::InitializedClosure && path.kind != ReturnKind::Closure))
            return false;
        const auto &entry = **capture_;
        return charge(entry.bindings, path.instructions.to_primitive(), entry.extra_steps);
    }
    auto capture_initialization() const -> CaptureLayout::Initialization {
        if (return_path_.kind != ReturnKind::InitializedClosure)
            return {};
        return {(**capture_).writes.as_slice(), constants()};
    }

    template <class Charge>
    inline auto forward_closure(Charge charge) const -> Option<ExpressionId> {
        if (return_path_.kind == ReturnKind::Closure &&
            charge(return_path_.instructions.to_primitive()))
            return Some(ExpressionId{return_path_.source});
        return None();
    }

  private:
    template <class Read, class Store, class Initialize>
    auto try_initialize_stores(const Operation *first, unsigned count, usize layout_index,
                               rstd::uint64_t instructions, Read read, Store store,
                               Initialize initialize) const -> bool {
        auto input = [&](const Operation &source) {
            return source.op == Op::Constant ? &constants_[source.operand] : read(source.operand);
        };
        if (count == 1) {
            const auto *value = input(first[2]);
            return value && store(first[1].operand, *value, instructions, 1u);
        }
        const Value *values[LiteralLayout::limit];
        for (unsigned i = 0; i < count; ++i) {
            values[i] = input(first[i * Operation::store_width + 2]);
            if (!values[i])
                return false;
        }
        auto field = [&](usize i) {
            return first[i.to_primitive() * Operation::store_width + 1].operand;
        };
        return initialize(literal_layouts_[layout_index],
                          slice<const Value *>::from_raw_parts(values, usize(count)), field,
                          instructions, count);
    }

  public:
    template <class Read, class Store, class Initialize>
    auto try_initialize_object(usize site, Read read, Store store, Initialize initialize) const
        -> usize {
        const auto &create = operations_[site];
        rstd_assert(create.op == Op::CreateObjectStores);
        // Each named resolution adds one instruction and each folded drop costs one operation.
        const auto width = create.flags * Operation::store_width;
        return try_initialize_stores(&operations_[site + usize(2)], create.flags, create.operand,
                                     width, read, store, initialize)
                   ? usize(width)
                   : usize();
    }

    template <class Store, class Initialize>
    auto try_initialize_receiver(slice<Value> arguments, Store store, Initialize initialize) const
        -> bool {
        const auto &path = return_path_;
        if (path.kind != ReturnKind::InitializeReceiver &&
            path.kind != ReturnKind::InitializeFields)
            return false;
        const Value missing;
        auto input = [&](usize index) {
            return index < arguments.len() ? &arguments[index] : &missing;
        };
        const auto count = (operations_.len().to_primitive() - 2) / Operation::store_width;
        return try_initialize_stores(operations_.data(), static_cast<unsigned>(count), path.right,
                                     path.instructions.to_primitive(), input, store, initialize);
    }

    static inline auto update_binding_number(double &number, unsigned flags) -> double {
        const auto previous = number;
        number = operators::update_number(previous, (flags & 1u) != 0);
        return (flags & 2u) != 0 ? number : previous;
    }
    template <class Update> inline auto try_forward_binding_update(Update update) const -> bool {
        if (return_path_.kind != ReturnKind::BindingUpdate)
            return false;
        const auto *source = &operations_[return_path_.source];
        return update(
            binding_names_[source->operand], return_path_.instructions.to_primitive(),
            [&](double &number) { return update_binding_number(number, source[1].flags); });
    }

    auto can_forward_binding() const -> bool {
        return return_path_.kind == ReturnKind::Binding ||
               return_path_.kind == ReturnKind::BindingBinary;
    }

    template <class Read, class Charge>
    [[gnu::always_inline]] auto try_forward_binding(slice<Value> arguments, Value &result,
                                                    Read read, Charge charge) const -> bool {
        const auto &path = return_path_;
        if (path.kind == ReturnKind::Binding) {
            const auto *value = read(binding_names_[path.source], false);
            if (!value || !charge(path.instructions.to_primitive()))
                return false;
            result = *value;
            return true;
        }
        if (path.kind != ReturnKind::BindingBinary)
            return false;
        auto input = [&](const Operation &op, bool right) -> const Value * {
            if (op.op == Op::LoadBinding || op.op == Op::LoadBindingNumber)
                return read(binding_names_[op.operand], right);
            if (op.op == Op::Constant || op.op == Op::BinaryConstant)
                return &constants_[op.operand];
            return op.operand < arguments.len() ? &arguments[op.operand] : nullptr;
        };
        const auto *left = input(operations_[path.source], false);
        if (!left || !left->is_Number())
            return false;
        const auto *right = input(operations_[path.right], true);
        if (!right || !right->is_Number() || !charge(path.instructions.to_primitive()))
            return false;
        const auto rhs = right->as_Number().value;
        result.replace_Number(left->as_Number().value);
        operators::apply_number_binary(path.operation, result, rhs);
        return true;
    }

    template <class Read> auto try_forward_argument_field(usize argument, Read read) const -> bool {
        if (return_path_.kind != ReturnKind::Field || return_path_.source != argument)
            return false;
        return read(named_property(return_path_.right).key,
                    return_path_.instructions.to_primitive());
    }

    template <class Context>
    [[gnu::always_inline]] auto try_forward_numeric_pair(Context &context, double first,
                                                         double second) const -> bool {
        const auto &path = return_path_;
        if (path.kind != ReturnKind::BinaryParameters)
            return try_forward_return(context);
        if (path.source >= usize(2) || path.right >= usize(2) ||
            !context.charge_return(1, path.instructions.to_primitive()))
            return false;
        context.return_number_binary(path.operation, path.source == usize() ? first : second,
                                     path.right == usize() ? first : second);
        return true;
    }

    template <class Context>
    [[gnu::always_inline]] auto try_forward_return(Context &context) const -> bool {
        if (!can_forward_return())
            return false;
        if (return_path_.kind == ReturnKind::Conditional)
            return try_forward_condition(context);
        if (return_path_.kind == ReturnKind::LocalArithmetic)
            return try_local_arithmetic(context, 1);
        return try_forward_path(context, return_path_, 1);
    }

  private:
    template <class Context>
    [[gnu::noinline]] auto try_forward_condition(Context &context) const -> bool {
        const auto *test = &operations_[return_path_.source];
        const auto args = context.arguments;
        if (test->operand >= args.len() || !args[test->operand].is_Number())
            return false;
        const auto &right = test[1];
        if (right.op != Op::Constant && right.operand >= args.len())
            return false;
        const auto &rhs =
            right.op == Op::Constant ? constants_[right.operand] : args[right.operand];
        if (!rhs.is_Number())
            return false;
        const auto op = static_cast<Punctuator>(test[2].operand.to_primitive());
        const bool taken = operators::compare_numbers(op, args[test->operand].as_Number().value,
                                                      rhs.as_Number().value);
        const auto &paths = **conditional_return_;
        return try_forward_path(context, taken ? paths.taken : paths.alternate, 2);
    }
    template <class Context>
    [[gnu::always_inline]] auto try_forward_path(Context &context, const ReturnPath &path,
                                                 rstd::uint64_t steps) const -> bool {
        if (path.kind == ReturnKind::Arithmetic || path.kind == ReturnKind::CallArithmetic)
            return try_forward_arithmetic(context, path, steps);
        if (path.kind >= ReturnKind::Field)
            return try_forward_expression(context, path, steps);
        if (!context.charge_return(steps, path.instructions.to_primitive()))
            return false;
        if (path.kind == ReturnKind::Constant)
            context.callee = constants_[path.source];
        else if (path.source < context.arguments.len())
            context.callee = context.arguments[path.source];
        else
            context.callee.replace_Undefined();
        return true;
    }

    template <class Context>
    [[gnu::noinline]] auto try_forward_arithmetic(Context &context, const ReturnPath &path,
                                                  rstd::uint64_t steps) const -> bool {
        const auto args = context.arguments;
        const auto *input = &operations_[path.source];
        if (input->operand >= args.len())
            return false;
        const auto &left = args[input->operand];
        const auto *end = &operations_[path.right];
        const auto *first = input + 1 + (path.kind == ReturnKind::CallArithmetic ? 3 : 0);
        // With a single parameter all right operands are constants or the checked input.
        if (path.kind == ReturnKind::CallArithmetic || parameter_count() != usize(1)) {
            for (auto *source = first; source < end; source += 2) {
                if (source->op == Op::LoadSlot &&
                    (source->operand >= args.len() || !args[source->operand].is_Number()))
                    return false;
            }
        }
        const auto count = path.instructions.to_primitive();
        if (path.kind == ReturnKind::CallArithmetic) {
            if (input[2].operand >= args.len() ||
                !context.return_call(left, constants_[input[1].operand], args[input[2].operand],
                                     count, steps))
                return false;
        } else {
            if (!left.is_Number() || !context.charge_return(steps, count))
                return false;
            context.callee.replace_Number(left.as_Number().value);
        }
        for (auto *source = first; source < end; source += 2) {
            if (source->op == Op::InitSlot)
                continue;
            const auto &right =
                source->op == Op::LoadSlot ? args[source->operand] : constants_[source->operand];
            operators::apply_number_binary(
                static_cast<Punctuator>(source[1].operand.to_primitive()), context.callee,
                right.as_Number().value);
        }
        return true;
    }

    template <class Context>
    [[gnu::noinline]] auto try_forward_numbers(Context &context, const ReturnPath &path,
                                               rstd::uint64_t steps) const -> bool {
        const auto slot = operations_[path.source].operand;
        if (slot >= context.arguments.len() || !context.arguments[slot].is_Number())
            return false;
        const auto input = context.arguments[slot].as_Number().value;
        const auto count = path.instructions.to_primitive();
        if (path.kind == ReturnKind::UpdateNumbers) {
            // UpdateReference and Drop are fused operations. Nothing after the write can fail.
            const auto &binding = operations_[path.source - usize(3)];
            const auto flags = operations_[path.source - usize(2)].flags;
            if (!context.update_before_return(binding.operand, flags, steps + 2, count - 2))
                return false;
        } else if (!context.charge_return(steps, count))
            return false;
        context.callee.replace_Number(input);
        evaluate_number_constants(context.callee, &operations_[path.source + usize(1)],
                                  constants_.as_slice().as_raw_ptr());
        return true;
    }
    template <class Context>
    auto try_forward_expression(Context &context, const ReturnPath &path,
                                rstd::uint64_t steps) const -> bool {
        if (path.kind == ReturnKind::NumberChain || path.kind == ReturnKind::UpdateNumbers)
            return try_forward_numbers(context, path, steps);
        const auto count = path.instructions.to_primitive();
        const auto arguments = context.arguments;
        if (path.kind == ReturnKind::BinaryParameters) {
            if (path.source >= arguments.len() || path.right >= arguments.len())
                return false;
            const auto &left = arguments[path.source], &right = arguments[path.right];
            if (!left.is_Number() || !right.is_Number() || !context.charge_return(steps, count))
                return false;
            context.return_number_binary(path.operation, left.as_Number().value,
                                         right.as_Number().value);
            return true;
        }
        if (path.kind == ReturnKind::Field)
            return path.source < arguments.len() &&
                   context.return_field(arguments[path.source], path.right, count, steps);
        auto input = [&](usize index) [[gnu::always_inline]] -> const Value * {
            const auto *source = &operations_[index];
            if (source->op == Op::Constant || source->op == Op::BinaryConstant)
                return &constants_[source->operand];
            if (source->operand >= arguments.len())
                return nullptr;
            const auto &value = arguments[source->operand];
            if (source[1].op == Op::LoadNamedProperty)
                return context.borrow_return_field(value, source[1].operand, steps);
            return &value;
        };
        const auto *left = input(path.source);
        if (!left || !left->is_Number())
            return false;
        const auto *right = input(path.right);
        if (!right || !right->is_Number() || !context.charge_return(steps, count))
            return false;
        context.return_number_binary(path.operation, left->as_Number().value,
                                     right->as_Number().value);
        return true;
    }

  public:
    inline auto identity() const -> rstd::uint64_t { return identity_; }
    auto source() const -> const Source & { return source_; }
    inline auto operations() const -> slice<Operation> { return operations_.as_slice(); }
    inline auto scope_depth_at(usize pc) const -> unsigned {
        return depths_.is_empty() ? 0 : depths_[pc];
    }
    auto instruction_at(usize pc) const -> Instruction {
        const auto &operation = operations_[pc];
        return {operation.op, operation.operand, operation.span, operation.flags,
                scope_depth_at(pc)};
    }
    auto instructions() const -> slice<Instruction> {
        return inspection_
            .get_or_init([&] {
                auto result = Vec<Instruction>::with_capacity(operations_.len());
                for (usize pc{}; pc < operations_.len(); ++pc)
                    result.push(instruction_at(pc));
                return result;
            })
            ->as_slice();
    }
    inline auto constants() const -> slice<Value> { return constants_.as_slice(); }
    auto named_property_count() const -> usize { return named_properties_.len(); }
    inline auto named_property(usize index) const -> const NamedProperty & {
        return named_properties_[index];
    }
    inline auto binding_names() const -> slice<JsString> { return binding_names_.as_slice(); }
    inline auto slots() const -> slice<Slot> { return slots_.as_slice(); }
    auto has_only_values() const -> bool {
        return max_references() == usize() && !has_lexical_slots() && has_reusable_slot_layout();
    }
    auto has_reusable_slot_layout() const -> bool {
        return layout_.maximum.argument_lists == usize() && iterator_slots_ == usize() &&
               suspension_ == SuspensionMode::None && script_.is_none() &&
               handler_table_.entries.is_empty();
    }
    inline auto parameter_count() const -> usize { return layout_.parameters; }
    auto stores_generator_parameters() const -> bool { return stores_generator_parameters_; }
    inline auto read_only_parameters() const -> usize { return layout_.read_only_parameters; }
    auto has_lexical_slots() const -> bool { return layout_.lexical_slots; }
    auto max_stack() const -> usize { return layout_.maximum.values; }
    auto max_references() const -> usize { return layout_.maximum.references; }
    auto iterator_slots() const -> usize { return iterator_slots_; }
    auto script() const -> const Script & { return *script_; }
    inline auto has_binding_context() const -> bool { return script_.is_some(); }
    auto needs_function_environment() const -> bool { return needs_function_environment_; }
    auto capture_for_publication(FunctionId child) const -> const Rc<CaptureLayout> * {
        const auto *entry = capture_info();
        if (!entry || !entry->closed)
            return nullptr;
        const auto first = entry->array.is_empty() ? entry->function : entry->array[usize()];
        return child.index == first.index ? &entry->closed : nullptr;
    }
    auto capture_info() const -> const CaptureInfo * {
        return capture_.is_some() ? &**capture_ : nullptr;
    }
    auto suspension_mode() const -> SuspensionMode { return suspension_; }
    inline auto handlers() const -> slice<ExceptionHandler> {
        return handler_table_.entries.as_slice();
    }
    auto handler_at(usize pc) const -> Option<usize> {
        auto index = handler_table_.covering(pc);
        if (index.is_none())
            return None();
        return Some(usize(handler_table_.entries[*index].target));
    }
    auto transfer_handler(usize pc, bool can_catch, Option<usize> target) const
        -> const ExceptionHandler * {
        return handler_table_.transfer(pc, can_catch, target);
    }
};

auto disassemble(const Code &code) -> String {
    auto output = rstd::format("slots: {}, max stack: {}, max references: {}\n", code.slots().len(),
                               code.max_stack(), code.max_references());
    for (const auto &handler : code.handlers()) {
        if (handler.is_finally())
            output.push_str(rstd::format("finally [{}:{}) -> [{}:{})\n", handler.begin, handler.end,
                                         handler.target, handler.finally_end)
                                .as_str());
        else
            output.push_str(
                rstd::format("handler [{}:{}) -> {}\n", handler.begin, handler.end, handler.target)
                    .as_str());
    }
    for (usize pc{}; pc < code.operations().len(); ++pc) {
        const auto instruction = code.instruction_at(pc);
        auto info = instruction_info[static_cast<unsigned>(instruction.op)];
        output.push_str(rstd::format("{}  {}", pc, info.name).as_str());
        switch (info.operand) {
        case Operand::None:
            if (instruction.op == Op::LocalIteration && instruction.flags)
                output.push_str(rstd::format(" test={}", instruction.operand).as_str());
            if (instruction.op == Op::CreateObjectStores)
                output.push_str(rstd::format(" fields={}", u32(instruction.flags)).as_str());
            break;
        case Operand::Unary:
        case Operand::Binary:
        case Operand::Relation:
        case Operand::Compound:
            output.push_str(
                rstd::format(" {}", *operator_name(info.operand, instruction.operand)).as_str());
            break;
        case Operand::Slot:
        case Operand::LexicalSlot:
        case Operand::UpdateSlot: {
            const auto &slot = code.slots()[instruction.operand];
            output.push_str(
                rstd::format(" {} ({})", instruction.operand, slot.name.to_utf8_lossy().as_str())
                    .as_str());
            if (info.operand == Operand::UpdateSlot)
                output.push_str(rstd::format(" flags={}", u32(instruction.flags)).as_str());
            if (instruction.op == Op::ResetScopeSlots)
                output.push_str(rstd::format(" count={}", u32(instruction.flags)).as_str());
            if (instruction.op == Op::LoadBindingSlotForCall ||
                instruction.op == Op::LoadBindingSlot ||
                instruction.op == Op::LoadBindingSlotNumber)
                output.push_str(rstd::format(" lookups={}", u32(instruction.flags)).as_str());
            break;
        }
        case Operand::Target:
        case Operand::Constant:
            output.push_str(rstd::format(" {}", instruction.operand).as_str());
            break;
        case Operand::LeaveTarget:
            output.push_str(rstd::format(" {}", instruction.operand).as_str());
            if (instruction.flags != 0)
                output.push_str(rstd::format(" slot={}", u32(instruction.flags - 1)).as_str());
            break;
        case Operand::IteratorSlot:
            output.push_str(rstd::format(" iterator={}", instruction.operand).as_str());
            if (instruction.op == Op::IteratorOpen) {
                const auto mode = static_cast<IterationMode>(instruction.flags);
                if (mode == IterationMode::Async)
                    output.push_str(" async"_str);
                else if (mode == IterationMode::PropertyNames)
                    output.push_str(" keys"_str);
            }
            break;
        case Operand::IteratorStep:
            output.push_str(
                rstd::format(" iterator={} done={}", u32(instruction.flags), instruction.operand)
                    .as_str());
            break;
        case Operand::Scope:
            output.push_str(rstd::format(" scope={}", instruction.operand).as_str());
            if (instruction.op == Op::EnterScope && instruction.flags == 1)
                output.push_str(" head"_str);
            break;
        case Operand::Pattern:
            output.push_str(rstd::format(" pattern={}", instruction.operand).as_str());
            if (instruction.op == Op::BindPattern && instruction.flags != 0)
                output.push_str(" init"_str);
            if (instruction.op == Op::InitBindingSlot)
                output.push_str(rstd::format(" slot={}", u32(instruction.flags)).as_str());
            break;
        case Operand::Closure:
        case Operand::RegExpSite:
        case Operand::TemplateSite:
            output.push_str(rstd::format(" expression={}", instruction.operand).as_str());
            if (instruction.flags != 0) {
                const auto &name = code.constants()[usize(instruction.flags - 1)].as_String().value;
                output.push_str(rstd::format(" ({})", name.to_utf8_lossy().as_str()).as_str());
            }
            break;
        case Operand::Class:
            output.push_str(rstd::format(" definition={}", instruction.operand).as_str());
            if (instruction.flags != 0) {
                const auto &name = code.constants()[usize(instruction.flags - 1)].as_String().value;
                output.push_str(rstd::format(" ({})", name.to_utf8_lossy().as_str()).as_str());
            }
            break;
        case Operand::NameConstant: {
            const auto &name = code.constants()[instruction.operand].as_String().value;
            output.push_str(
                rstd::format(" {} ({})", instruction.operand, name.to_utf8_lossy().as_str())
                    .as_str());
            break;
        }
        case Operand::Binding: {
            const auto &name = code.binding_names()[instruction.operand];
            output.push_str(
                rstd::format(" {} ({})", instruction.operand, name.to_utf8_lossy().as_str())
                    .as_str());
            break;
        }
        case Operand::NamedProperty: {
            const auto &property = code.named_property(instruction.operand);
            output.push_str(rstd::format(" {} ({}) access={}:{}", instruction.operand,
                                         property.key.string().to_utf8_lossy().as_str(),
                                         property.access_span.begin, property.access_span.end)
                                .as_str());
            break;
        }
        case Operand::ArgumentCount:
            if (instruction.flags == 0)
                output.push_str(rstd::format(" argc={}", instruction.operand).as_str());
            else
                output.push_str(" spread"_str);
            break;
        case Operand::ArrayLength:
            output.push_str(rstd::format(" length={}", instruction.operand).as_str());
            break;
        case Operand::UpdateReference:
            output.push_str(rstd::format(" flags={}", u32(instruction.flags)).as_str());
            break;
        }
        output.push_str(
            rstd::format(" @{}:{}\n", instruction.span.begin, instruction.span.end).as_str());
    }
    return output;
}

} // namespace vecjs::bytecode
