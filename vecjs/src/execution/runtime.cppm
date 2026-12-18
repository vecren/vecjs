module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.runtime;
export import :parse.ast;
export import :execution.modules.graph;
export import :execution.realm.record;
export import :execution.completion;
export import :execution.context.rooted;
export import :execution.interpreter.driver;
export import :execution.agent.control;
export import :execution.bytecode.image;
import :core.value.number;
import :execution.operators;
import :execution.bytecode.code;
import :execution.bytecode.compiler;
import :execution.bytecode.vm;
import :builtins.dispatch;
import :builtins.date;
import :core.date;
import :builtins.object.core;
import :builtins.global.uri;
import :builtins.math;
import :builtins.json;
import :builtins.array.typed;
import :builtins.array.core;
import :execution.enumeration.core;
import :core.array.iterator.core;
import :execution.object.operations;
import :execution.object.result;
import :execution.object.proxy;
import rstd;

using ::alloc::boxed::Box;
using ::alloc::collections::VecDeque;
using rstd::collections::HashMap;
using rstd::hash::RandomState;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using rstd::time::Duration;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {

enum class JobCollection { Always, IfNeeded };

struct RunOptions {
    unsigned max_depth{256};
    rstd::uint64_t max_steps{1000000};
    bool bytecode{true};
    bool optimize_bytecode{true};
    // Disable when creating closures to let the host inspect uncaptured bindings.
    bool compact_closures{true};
    rstd::uint64_t max_regexp_steps{100000};
    usize max_regexp_states{4096};
    usize max_json_nodes{1000000};
    bool allow_bytecode_fallback{true};
};
struct BytecodeStats {
    rstd::uint64_t compiled{};
    rstd::uint64_t calls{};
    rstd::uint64_t instructions{};
    rstd::uint64_t fallbacks{};
    rstd::uint64_t script_calls{};
    rstd::uint64_t resumptions{};
    rstd::uint64_t restored{};
    rstd::uint64_t indexed{};
    rstd::uint64_t steps{};
};
struct AgentOptions {
    bool can_suspend{true};
    Option<AgentControl> control{};
    usize max_host_tasks{256};
    // Bytes from the outermost entry, excluding the host's own stack. Zero disables the quota.
    rstd::size_t native_stack_quota{};
    // Optional headroom to unwind a JS RangeError before the hard host quota.
    rstd::size_t stack_unwind_reserve{};
};

class InvocationError {
    RSTD_ENUM(InvocationError, (Storage, (HeapError error;)),
              (Diagnostic, (vecjs::Diagnostic error;)))
};
class EnumerationError {
    RSTD_ENUM(EnumerationError, (Abrupt, (Completion value;)),
              (Diagnostic, (vecjs::Diagnostic value;)))
};
class Runtime;

class Execution {
    Root root_;
    Completion completion_;

    friend class Runtime;
    Execution(Root root, Completion completion)
        : root_(rstd::move(root)), completion_(rstd::move(completion)) {}

  public:
    auto completion() const -> const Completion & { return completion_; }
    auto take_completion() && -> Completion { return rstd::move(completion_); }
};

class ModuleInstance {
    Option<ScriptOrModule> script_;
    Rc<ScriptBytecode> bytecode_;
    Option<Root> json_value_;
    Vec<HostModuleExport> host_values_;
    EnvironmentRoot environment_;
    Root namespace_object_;
    RealmId realm_;
    bool evaluated_{};
    Option<Root> error_;
    Option<Diagnostic> failure_;

    friend class Runtime;
    ModuleInstance(ScriptOrModule record, EnvironmentRoot environment, Root namespace_object)
        : script_(Some(rstd::move(record))), environment_(rstd::move(environment)),
          namespace_object_(rstd::move(namespace_object)), realm_(script_->realm_id()) {}
    ModuleInstance(Root json_value, EnvironmentRoot environment, Root namespace_object,
                   RealmId realm)
        : json_value_(Some(rstd::move(json_value))), environment_(rstd::move(environment)),
          namespace_object_(rstd::move(namespace_object)), realm_(realm) {}
    ModuleInstance(Vec<HostModuleExport> exports, EnvironmentRoot environment,
                   Root namespace_object, RealmId realm)
        : host_values_(rstd::move(exports)), environment_(rstd::move(environment)),
          namespace_object_(rstd::move(namespace_object)), realm_(realm) {}

  public:
    ModuleInstance(const ModuleInstance &) = delete;
    ModuleInstance(ModuleInstance &&) = default;
    auto operator=(const ModuleInstance &) -> ModuleInstance & = delete;
    auto operator=(ModuleInstance &&) -> ModuleInstance & = default;
    auto realm_id() const -> RealmId { return realm_; }
    auto script() const -> const Script & { return script_->script(); }
    auto script_or_module() const -> const ScriptOrModule & { return *script_; }
    auto is_json() const -> bool { return json_value_.is_some(); }
    auto is_host() const -> bool { return script_.is_none() && json_value_.is_none(); }
    auto has_source_text() const -> bool { return script_.is_some(); }
    auto has_top_level_await() const -> bool {
        return script_.is_some() && script_->script().has_top_level_await();
    }
};

class LinkedModuleGraph {
    enum class EvaluationStatus { Linked, Evaluating, EvaluatingAsync, Evaluated };
    struct Record {
        ModuleInstance instance;
        struct Request {
            usize target;
            bool defer;
        };
        Vec<Request> requests;
        EvaluationStatus status{EvaluationStatus::Linked};
        usize dfs_index{};
        usize ancestor_index{};
        usize cycle_root{};
        Option<usize> async_order;
        usize pending_async_dependencies{};
        Vec<usize> async_parents;
        Option<PromiseCapability> top_level_capability;
        Vec<Root> capability_roots;
        Option<Root> deferred_namespace;
    };
    struct Storage {
        Vec<Record> records;
        Vec<ModuleId> ids;
        usize root{};
        Option<RealmId> realm;
    };
    Rc<Storage> storage_{make_rc<Storage>()};

    auto records() -> Vec<Record> & { return storage_.get()->records; }
    auto records() const -> const Vec<Record> & { return storage_.get()->records; }
    auto ids() -> Vec<ModuleId> & { return storage_.get()->ids; }
    auto ids() const -> const Vec<ModuleId> & { return storage_.get()->ids; }
    auto root() const -> usize { return storage_.get()->root; }
    void set_root(usize value) { storage_.get()->root = value; }

    friend class Runtime;
    LinkedModuleGraph() = default;

  public:
    auto realm_id() const -> Option<RealmId> { return storage_->realm; }
    auto size() const -> usize { return records().len(); }
    auto module_at(usize index) const -> const ModuleInstance & {
        return records()[index].instance;
    }
    auto id_at(usize index) const -> ModuleId { return ids()[index]; }
    LinkedModuleGraph(const LinkedModuleGraph &) = delete;
    LinkedModuleGraph(LinkedModuleGraph &&) = default;
    auto operator=(const LinkedModuleGraph &) -> LinkedModuleGraph & = delete;
    auto operator=(LinkedModuleGraph &&) -> LinkedModuleGraph & = default;
};

struct ImportResult {
    Completion completion;
    Option<Value> evaluation;
};

class Runtime {
  public:
    using ImportHook = Result<ImportResult, Diagnostic> (*)(Runtime &, void *,
                                                            const Option<ScriptOrModule> &,
                                                            const JsString &,
                                                            slice<ModuleAttribute>);
    using PhaseImportHook = Result<ImportResult, Diagnostic> (*)(Runtime &, void *,
                                                                 const Option<ScriptOrModule> &,
                                                                 const JsString &,
                                                                 slice<ModuleAttribute>,
                                                                 ImportPhase);
    using AsyncImportHook = Result<rstd::empty, Diagnostic> (*)(Runtime &, void *, HostTaskId,
                                                                const Option<ScriptOrModule> &,
                                                                const JsString &,
                                                                slice<ModuleAttribute>);

  private:
    PropertyKey function_prototype_key_{JsString::from_utf8("prototype"_str)};
    struct GeneratorLink {
        Heap::FunctionLink target;
        Rc<GeneratorEntry> entry;
    };
    Option<GeneratorLink> generator_link_;
    Option<OrdinaryDataSlot> generator_prototype_slot_;
    Option<OrdinaryDataSlot> constructor_prototype_slot_;
    SymbolRegistry symbols_;
    AgentOptions agent_;
    Heap heap_;
    struct HostTask {
        HostTaskId id;
        Root resolve;
        Root reject;
    };
    Vec<HostTask> host_tasks_;
    rstd::uint64_t next_host_task_{};
    using RealmStorage = Box<RealmRecord>;
    Vec<RealmStorage> realms_;
    RootedExecutionContext initial_context_;
    RootedExecutionContext *context_{&initial_context_};
    const ScriptOrModule *caller_script_{};
    static auto initial_realms(Heap &heap) -> Vec<RealmStorage> {
        Vec<RealmStorage> result;
        result.push(RealmStorage::make(heap, usize()));
        return result;
    }
    auto owns_realm(RealmId identity) const -> bool {
        // Realms are appended in slot order and live for the lifetime of this heap.
        return identity.heap == heap_.identity() && identity.slot < realms_.len();
    }
    auto realm(RealmId identity) -> RealmRecord & {
        rstd_assert(owns_realm(identity));
        return *realms_[identity.slot].as_mut_ptr().as_raw_ptr();
    }
    auto global_context(RealmId identity) -> RootedExecutionContext {
        auto lexical = heap_.root(realm(identity).environment().lexical()).unwrap();
        return RootedExecutionContext(rstd::move(lexical), Some(RealmId(identity)));
    }
    auto realm() -> RealmRecord & {
        rstd_assert(context_->realm().is_some());
        return realm(*context_->realm());
    }
    auto realm() const -> const RealmRecord & {
        rstd_assert(context_->realm().is_some() && owns_realm(*context_->realm()));
        return *realms_[context_->realm()->slot].as_ptr().as_raw_ptr();
    }
    RunOptions options_;
    RandomState random_state_;
    rstd::uint64_t random_counter_{};
    struct QueuedJob {
        Option<PromiseJob> job;
        struct Import {
            Option<ScriptOrModule> referrer;
            JsString specifier;
            Vec<ModuleAttribute> attributes;
            PromiseCapability capability;
            ImportPhase phase{};
            Option<Box<Result<ImportResult, Diagnostic>>> result;
        };
        Option<Import> imported;
        Vec<Root> roots;
        Option<RealmId> realm;
        RealmId origin;
        Option<ScriptOrModule> active_script;
    };
    VecDeque<QueuedJob> jobs_;
    struct PendingImport {
        HostTaskId id;
        QueuedJob job;
    };
    Vec<PendingImport> pending_imports_;

    auto allocate_host_task() -> Result<HostTaskId, Diagnostic> {
        if (host_tasks_.len() + pending_imports_.len() >= agent_.max_host_tasks ||
            next_host_task_ == static_cast<rstd::uint64_t>(-1))
            return Err(
                Diagnostic{DiagnosticKind::ResourceLimit, {}, "host task limit exceeded"_str});
        return Ok(HostTaskId{global_object().as_Object().id.heap, ++next_host_task_});
    }
    AgentEventQueue job_events_;
    struct PendingAtomicWait {
        usize token;
        SharedArrayBufferData::WaitHandle handle;
        PromiseCapability capability;
        Vec<Root> roots;
        Option<AgentControl::WaitRegistration> registration;
    };
    Vec<PendingAtomicWait> atomic_waits_;
    usize next_atomic_wait_token_{};
    void enqueue_job(QueuedJob job) {
        jobs_.push_back(rstd::move(job));
        (void)job_events_.enqueue(AgentEvent::LocalJob(usize()));
    }
    struct ModuleJob {
        Rc<LinkedModuleGraph::Storage> storage;
        usize index;
        Root execution;
    };
    Vec<Option<ModuleJob>> module_jobs_;
    struct DeferredNamespace {
        ObjectId object;
        rstd::rc::Weak<LinkedModuleGraph::Storage> graph;
        usize index;
    };
    HashMap<usize, DeferredNamespace> deferred_namespaces_;
    usize next_module_async_order_{};
    unsigned active_module_evaluations_{};
    ImportHook import_hook_{};
    PhaseImportHook phase_import_hook_{};
    AsyncImportHook async_import_hook_{};
    void *import_state_{};
    Vec<JsString> supported_import_attributes_;
    bool running_jobs_{};
    bool running_checkpoint_{};
    unsigned active_entries_{};
    slice<JsString> blocked_block_functions_{};
    rstd::size_t stack_base_{};
    Vec<Root> kept_objects_;
    unsigned depth_{};
    rstd::uint64_t remaining_steps_{options_.max_steps};
    // Only one counter holds the balance. Zero on the fast path forces agent and depth checks.
    rstd::uint64_t paused_steps_{};
    rstd::uint64_t non_instruction_steps_{};
    enum class StepKind { Operation, Instruction };
    struct BytecodeEntry {
        Script script;
        Option<FunctionId> function;
        Option<Rc<bytecode::Code>> code;
        Rc<ScriptBytecode> top_level;
        Option<bool> image_mode{};
    };
    HashMap<usize, rstd::rc::Weak<ScriptBytecode>> script_bytecode_;
    usize next_bytecode_prune_{64};
    Vec<BytecodeEntry> recent_bytecode_;
    BytecodeStats bytecode_stats_;
    static constexpr rstd::size_t frame_buffer_limit = 8;
    struct OrdinaryLink {
        Heap::FunctionLink target;
        ScriptBytecode::PreparedCall call{};
        RealmId realm{};
        bool optimized{};
        rstd::uint64_t call_scope{};
        Rc<RealmRecord::BytecodeLinks> sites{};
        GlobalEnvironment *environment{};
        EnvironmentId start{};
        GlobalEnvironment::BindingScope scope{};
        struct Captures {
            Heap::CaptureRead inputs[2];
        };
        Option<Box<Captures>> captures{};

        [[gnu::always_inline]] auto accepts(const Runtime &runtime, const Value &callee,
                                            const Value &receiver) const -> bool {
            return runtime.heap_.matches_function(callee, target) && runtime.options_.bytecode &&
                   optimized == runtime.options_.optimize_bytecode &&
                   ScriptBytecode::accepts_receiver(call.strict, call.lexical_this, receiver);
        }
    };
    struct CallLinks {
        Option<OrdinaryLink> first;
        Option<OrdinaryLink> second;

        auto may_forward_return() const -> bool {
            auto eligible = [](const Option<OrdinaryLink> &entry) {
                return entry.is_some() && entry->call.body->can_forward_return();
            };
            return eligible(first) || eligible(second);
        }
    };
    struct CallCursor {
        Option<OrdinaryLink> *last;
        Option<OrdinaryLink> *other;
        CallCursor(CallLinks &links) : last(&links.first), other(&links.second) {}

        [[gnu::always_inline]] auto lookup(const Runtime &runtime, const Value &callee,
                                           const Value &receiver) -> OrdinaryLink * {
            if (last->is_some() && (*last)->accepts(runtime, callee, receiver)) [[likely]]
                return &**last;
            if (other->is_some() && (*other)->accepts(runtime, callee, receiver)) {
                rstd::swap(last, other);
                return &**last;
            }
            return nullptr;
        }
        auto replacement() -> Option<OrdinaryLink> & {
            if (last->is_some())
                rstd::swap(last, other);
            return *last;
        }
    };
    struct FrameStack {
        bytecode::Frame::Buffer buffers[frame_buffer_limit];
        CallLinks links[frame_buffer_limit];
        rstd::size_t count{};

        template <class V, class E> void trace(V &value, E &environment) const {
            for (rstd::size_t i = 0; i < count && i < frame_buffer_limit; ++i)
                buffers[i].trace(value, environment);
        }
    } frame_stack_;

    // Borrow the active argument window only for the lifetime of a synchronous JS call.
    struct ActiveFunction {
        ActiveFunction *&head;
        ActiveFunction *previous;
        const Value &callee;
        slice<Value> arguments;
        RealmId owner;
        bool strict;
        ActiveFunction(Runtime &rt, const Value &function, slice<Value> args, RealmId realm,
                       bool is_strict)
            : head(rt.active_function_), previous(head), callee(function), arguments(args),
              owner(realm), strict(is_strict) {
            head = this;
        }
        ~ActiveFunction() { head = previous; }
    };
    ActiveFunction *active_function_{};

    auto legacy_function_property(const Value &receiver, bool caller) -> Completion {
        if (!receiver.is_Object())
            return type_error("invalid function receiver"_str);
        auto target = heap_.callable(receiver.as_Object().id).unwrap();
        if (!target || !target->is_ECMAScript())
            return type_error("invalid function receiver"_str);
        const auto &code = target->as_ECMAScript().code;
        const auto &info = code.script.function(code.function);
        if (info.kind != FunctionKind::Ordinary || info.strict)
            return type_error("restricted function property"_str);
        for (auto *entry = active_function_; entry; entry = entry->previous) {
            if (!same_value(entry->callee, receiver))
                continue;
            if (entry->owner != realm_id())
                break;
            if (caller) {
                auto *parent = entry->previous;
                if (!parent || parent->strict || parent->owner != entry->owner)
                    break;
                return Completion::normal(parent->callee);
            }
            auto snapshot =
                heap_
                    .make_arguments(entry->arguments, {}, None(), receiver,
                                    realm().throw_type_error().value(),
                                    id(realm().object_prototype()), realm().array_values().value())
                    .unwrap();
            return Completion::normal(snapshot.value());
        }
        return Completion::normal(Value::Null());
    }

    void initialize_realm() {
        OperationContext context{*this};
        realm().initialize(context);
    }

    struct CounterGuard {
        unsigned &count;
        explicit CounterGuard(unsigned &value) : count(value) { ++count; }
        ~CounterGuard() { --count; }
    };
    static auto stack_position() -> rstd::size_t {
        return reinterpret_cast<rstd::size_t>(__builtin_frame_address(0));
    }
    struct EntryGuard : CounterGuard {
        Runtime &runtime;
        explicit EntryGuard(Runtime &rt) : CounterGuard(rt.active_entries_), runtime(rt) {
            if (count == 1 && runtime.agent_.native_stack_quota)
                runtime.stack_base_ = stack_position();
        }
        ~EntryGuard() {
            if (count == 1)
                runtime.stack_base_ = 0;
        }
    };
    auto stack_exhausted(rstd::size_t reserve = 0) const -> bool {
        if (!stack_base_)
            return false;
        const auto here = stack_position();
        const auto used = here < stack_base_ ? stack_base_ - here : here - stack_base_;
        return used >= agent_.native_stack_quota || reserve >= agent_.native_stack_quota - used;
    }
    auto call_stack_full() const -> bool {
        return agent_.stack_unwind_reserve && stack_exhausted(agent_.stack_unwind_reserve);
    }
    auto call_stack_error() -> Completion {
        return range_error("maximum call stack size exceeded"_str);
    }
    void set_depth(unsigned depth) {
        if ((depth >= options_.max_depth) != (depth_ >= options_.max_depth)) [[unlikely]] {
            if (agent_.control.is_none())
                rstd::swap(remaining_steps_, paused_steps_);
        }
        depth_ = depth;
    }
    void initialize_limits(const RunOptions &options) {
        bytecode_stats_ = bytecode_stats();
        non_instruction_steps_ = 0;
        options_ = options;
        depth_ = 0;
        const bool fast = agent_.control.is_none() && options.max_depth != 0;
        remaining_steps_ = fast ? options.max_steps : 0;
        paused_steps_ = fast ? 0 : options.max_steps;
    }
    struct DepthGuard {
        Runtime &runtime;
        explicit DepthGuard(Runtime &rt) : runtime(rt) { rt.set_depth(rt.depth_ + 1); }
        ~DepthGuard() { runtime.set_depth(runtime.depth_ - 1); }
    };
    static auto id(const Root &root) -> ObjectId { return root.value().as_Object().id; }
    static auto string(ref<str> text) -> JsString { return JsString::from_utf8(text); }
    struct EnvironmentGuard {
        RootedExecutionContext &context;
        EnvironmentRoot previous;
        explicit EnvironmentGuard(RootedExecutionContext &value)
            : context(value), previous(value.lexical()) {}
        ~EnvironmentGuard() { context.set_lexical(rstd::move(previous)).unwrap(); }
    };
    // A suspended caller owns its script until the callee restores it.
    auto suspend_script(const Option<ScriptOrModule> &script) -> const ScriptOrModule * {
        auto previous = caller_script_;
        if (script.is_some())
            caller_script_ = &*script;
        return previous;
    }
    void activate_context(RootedExecutionContext &context) {
        context_ = &context;
        if (context.realm())
            heap_.allocation_realm_ = context.realm()->slot;
    }
    void set_current_realm(RealmId identity) {
        context_->set_realm(identity).unwrap();
        heap_.allocation_realm_ = identity.slot;
    }
    struct ContextGuard {
        Runtime *runtime;
        RootedExecutionContext *previous;
        const ScriptOrModule *caller;
        RootedExecutionContext current;

        explicit ContextGuard(Runtime &rt, Option<RootedExecutionContext> next = None())
            : runtime(&rt), previous(rt.context_),
              caller(rt.suspend_script(previous->active_script())),
              current(next.is_some() ? rstd::move(*next) : previous->duplicate()) {
            rt.activate_context(current);
        }
        ContextGuard(Runtime &rt, const bytecode::Execution &state)
            : runtime(&rt), previous(rt.context_),
              caller(rt.suspend_script(previous->active_script())),
              current(rt.heap_, state.context(), state.active_lexical()) {
            rt.activate_context(current);
        }
        ContextGuard(ContextGuard &&other)
            : runtime(other.runtime), previous(other.previous), caller(other.caller),
              current(rstd::move(other.current)) {
            if (runtime) {
                rstd_assert(runtime->context_ == &other.current);
                runtime->activate_context(current);
                other.runtime = nullptr;
            }
        }
        void restore_context() {
            if (runtime) {
                rstd_assert(runtime->context_ == &current);
                runtime->activate_context(*previous);
                runtime->caller_script_ = caller;
                runtime = nullptr;
            }
        }
        ~ContextGuard() { restore_context(); }
    };
    struct NativeContextGuard {
        Runtime &runtime;
        RealmId previous_realm;
        Option<ScriptOrModule> script;
        const ScriptOrModule *caller;

        NativeContextGuard(Runtime &rt, RealmId realm)
            : runtime(rt), previous_realm(rt.realm_id()), script(rt.context_->take_active_script()),
              caller(rt.suspend_script(script)) {
            runtime.set_current_realm(realm);
        }
        NativeContextGuard(const NativeContextGuard &) = delete;
        ~NativeContextGuard() {
            runtime.caller_script_ = caller;
            runtime.set_current_realm(previous_realm);
            runtime.context_->set_active_script(rstd::move(script)).unwrap();
        }
    };
    auto enter_call_realm(RealmId identity, Span span) -> Result<rstd::empty, Diagnostic> {
        if (!owns_realm(identity))
            return Err(Diagnostic{DiagnosticKind::HostError, span,
                                  "function Realm does not belong to this Runtime"_str});
        set_current_realm(identity);
        return Ok(rstd::empty{});
    }
    auto enter_function_realm(ObjectId function, Span span) -> Result<rstd::empty, Diagnostic> {
        auto identity = heap_.function_realm(function, realm().identity());
        if (identity.is_err())
            return Err(Diagnostic{DiagnosticKind::HostError, span,
                                  "function Realm does not belong to this Runtime"_str});
        return enter_call_realm(identity.unwrap(), span);
    }
    auto owns_function_script(const FunctionCode &code) const -> bool {
        return code.script_or_module.is_none() || owns_realm(code.script_or_module->realm_id());
    }
    auto validate_function_script(const FunctionCode &code) const
        -> Result<rstd::empty, Diagnostic> {
        if (!owns_function_script(code))
            return Err(Diagnostic{DiagnosticKind::HostError,
                                  {},
                                  "script or module Realm does not belong to this Runtime"_str});
        return Ok(rstd::empty{});
    }
    auto enter_function_script(const FunctionCode &code) -> Result<rstd::empty, Diagnostic> {
        rstd_try(validate_function_script(code));
        context_
            ->set_active_script(code.script_or_module.is_some()
                                    ? Some(ScriptOrModule(*code.script_or_module))
                                    : None<ScriptOrModule>())
            .unwrap();
        return Ok(rstd::empty{});
    }
    auto set_function_context(const FunctionCode &code, const FunctionInfo &function)
        -> Result<rstd::empty, Diagnostic> {
        rstd_try(enter_function_script(code));
        context_->set_strict(function.strict);
        context_->set_generator_kind(function.kind == FunctionKind::AsyncGenerator ||
                                             function.kind == FunctionKind::AsyncGeneratorMethod
                                         ? GeneratorKind::Async
                                     : function.kind == FunctionKind::Generator ||
                                             function.kind == FunctionKind::GeneratorMethod
                                         ? GeneratorKind::Sync
                                         : GeneratorKind::None);
        context_->set_private_environment(code.private_environment);
        return Ok(rstd::empty{});
    }
    auto binding_error(const BindingFailure &failure) -> Completion {
        const auto &prototype =
            failure.kind == BindingFailureKind::ReferenceError ? realm().reference_error_prototype()
            : failure.kind == BindingFailureKind::TypeError    ? realm().type_error_prototype()
            : failure.kind == BindingFailureKind::RangeError   ? realm().range_error_prototype()
                                                               : realm().syntax_error_prototype();
        auto error = heap_.make_error(id(prototype)).unwrap();
        auto message = failure.name.concat(string(" "_str)).concat(string(failure.message));
        (void)heap_
            .define_data_property(
                id(error),
                {string("message"_str), Value::String(rstd::move(message)), true, false, true})
            .unwrap();
        return Completion::throw_(error.value());
    }
    auto this_binding_error(const EnvironmentError &error) -> Completion {
        rstd_assert(error.is_Binding());
        return binding_error(
            {BindingFailureKind::ReferenceError, JsString{}, "this is not initialized"_str});
    }
    auto get_this_binding(EnvironmentId environment) -> Completion {
        auto value = heap_.get_this_binding(environment);
        return value.is_ok() ? Completion::normal(value.unwrap())
                             : this_binding_error(value.unwrap_err());
    }
    auto this_value() -> Completion {
        auto found = heap_.resolve_this_binding(context_->lexical().value());
        if (found.is_err())
            return this_binding_error(found.unwrap_err());
        auto binding = found.unwrap();
        return Completion::normal(binding.is_some() ? binding.unwrap() : realm().global().value());
    }
    auto current_new_target() -> Value {
        auto bindings = heap_.function_bindings(context_->lexical().value()).unwrap();
        return bindings.is_some() ? bindings->new_target : Value{};
    }
    auto private_reference(Value base, const JsString &name) -> Reference {
        return Reference{
            ReferenceBase::Private(rstd::move(base),
                                   context_->private_environment().resolve(name).unwrap()),
            JsString{}, true};
    }
    auto private_in(const JsString &name, Value value) -> Completion {
        if (!value.is_Object())
            return type_error("private in requires an object"_str);
        const auto identity = context_->private_environment().resolve(name).unwrap();
        return Completion::normal(
            Value::Boolean(heap_.private_has(value.as_Object().id, identity).unwrap()));
    }
    auto super_reference(Value receiver, Value key) -> Reference {
        const auto bindings = heap_.function_bindings(context_->lexical().value()).unwrap();
        const auto prototype = heap_.prototype(*bindings->home_object).unwrap();
        return Reference::super_property(prototype.is_some() ? Value::Object(*prototype)
                                                             : Value::Null(),
                                         rstd::move(key), rstd::move(receiver), context_->strict());
    }
    auto prepare_super_call() -> Value {
        const auto bindings =
            heap_.function_bindings(context_->lexical().value()).unwrap().unwrap();
        rstd_assert(bindings.super_call_allowed && bindings.function_object.is_some());
        const auto parent = heap_.prototype(*bindings.function_object).unwrap();
        return parent.is_some() ? Value::Object(*parent) : Value::Null();
    }
    auto super_call(Value callee, slice<Value> arguments, Span span)
        -> Result<Completion, Diagnostic> {
        const auto environment =
            heap_.function_environment(context_->lexical().value()).unwrap().unwrap();
        const auto bindings = heap_.function_bindings(environment).unwrap().unwrap();
        rstd_assert(bindings.super_call_allowed && bindings.function_object.is_some());
        auto result = rstd_try(invoke_constructor(callee, bindings.new_target, arguments, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        auto bound = heap_.bind_this_value(environment, *result.value());
        if (bound.is_err()) {
            rstd_assert(bound.unwrap_err().is_Binding());
            return Ok(binding_error({BindingFailureKind::ReferenceError, JsString{},
                                     "this is already initialized"_str}));
        }
        return initialize_instance_elements(bound.unwrap(), *bindings.function_object, span);
    }
    auto check_tail_call(const Value &callee) -> Completion {
        return heap_.is_callable(callee).unwrap() ? Completion::normal()
                                                  : type_error("value is not callable"_str);
    }
    auto is_realm_eval(const Value &callee) -> bool {
        return strict_equal(callee, realm().eval().value());
    }
    auto relation(RelationalOperator op, Value left, Value right, Span span)
        -> Result<Completion, Diagnostic> {
        if (!right.is_Object())
            return Ok(type_error("right operand is not an object"_str));
        if (op == RelationalOperator::InstanceOf)
            return instance_of(right, left, span);
        auto converted = rstd_try(to_property_key(left, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        OperationContext context{*this};
        return context.has(right, PropertyKey::from_value(*converted.value()), span);
    }
    auto make_array_literal() -> Root {
        return heap_.make_array(0, Some(id(realm().array_prototype()))).unwrap();
    }
    auto make_object_literal() -> Root {
        return heap_.make_object(Some(id(realm().object_prototype()))).unwrap();
    }
    auto array_literal_length(Value array) -> rstd::uint64_t {
        auto length =
            heap_.own_data_property(array.as_Object().id, string("length"_str)).unwrap().unwrap();
        return static_cast<rstd::uint64_t>(length.value.as_Number().value);
    }
    void append_array_literal(Value array, rstd::uint64_t index, Value value) {
        (void)heap_
            .define_data_property(
                array.as_Object().id,
                {number::to_string(static_cast<double>(index)), rstd::move(value)})
            .unwrap();
    }
    auto set_array_literal_length(Value array, rstd::uint64_t length) -> Completion {
        if (length > 0xffffffffu)
            return range_error("invalid array length"_str);
        (void)heap_
            .define_own_property(array.as_Object().id, string("length"_str),
                                 {.value = Some(Value::Number(static_cast<double>(length)))})
            .unwrap();
        return Completion::normal();
    }
    auto copy_literal_properties(Value target, Value source, Span span)
        -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return object_operations::copy_data_properties(context, target.as_Object().id, source, {},
                                                       span);
    }
    void define_literal_property(const Value &object, const Value &key, Value value,
                                 bool prototype) {
        if (prototype) {
            if (value.is_Null() || value.is_Object())
                (void)heap_
                    .set_prototype(object.as_Object().id, value.is_Object()
                                                              ? Some(ObjectId(value.as_Object().id))
                                                              : None())
                    .unwrap();
        } else {
            (void)heap_
                .define_data_property(object.as_Object().id,
                                      {PropertyKey::from_value(key), rstd::move(value)})
                .unwrap();
        }
    }
    auto type_error(ref<str> message) -> Completion {
        return intrinsic_error(realm().type_error_prototype(), message);
    }
    auto range_error(ref<str> message) -> Completion {
        return intrinsic_error(realm().range_error_prototype(), message);
    }
    auto uri_error(ref<str> message) -> Completion {
        return intrinsic_error(realm().uri_error_prototype(), message);
    }
    auto intrinsic_error(const Root &prototype, ref<str> message) -> Completion {
        auto error = heap_.make_error(id(prototype)).unwrap();
        (void)heap_
            .define_data_property(id(error), {string("message"_str), Value::String(string(message)),
                                              true, false, true})
            .unwrap();
        return Completion::throw_(error.value());
    }
    auto set_typed_array_index(ObjectId object, double index, Value value, Span span)
        -> Result<Completion, Diagnostic> {
        auto view = heap_.typed_array_snapshot(object).unwrap().unwrap();
        if (heap_.is_immutable(view.buffer))
            return Ok(Completion::normal(Value::Boolean(false)));
        if (binary_numeric::bigint(view.type) ? value.is_BigInt() : value.is_Number()) {
            (void)heap_.write_typed_array_index(object, index, value).unwrap();
            return Ok(Completion::normal(Value::Boolean(true)));
        }
        auto object_root = heap_.root(Value::Object(object)).unwrap();
        auto value_root = heap_.root(value).unwrap();
        OperationContext context{*this};
        auto converted = binary_numeric::bigint(view.type)
                             ? rstd_try(coercion::to_bigint(context, value, span))
                             : rstd_try(coercion::to_number(context, value, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        (void)heap_.write_typed_array_index(object, index, *converted.value()).unwrap();
        return Ok(Completion::normal(Value::Boolean(true)));
    }
    auto finish_array_length(ObjectId object, const PropertyDescriptor &descriptor, Span span)
        -> Result<Completion, Diagnostic> {
        auto first = rstd_try(to_number(*descriptor.value, span));
        if (first.abrupt())
            return Ok(rstd::move(first));
        auto second = rstd_try(to_number(*descriptor.value, span));
        if (second.abrupt())
            return Ok(rstd::move(second));
        auto defined =
            heap_.finish_array_length(object, descriptor, first.value()->as_Number().value,
                                      second.value()->as_Number().value);
        if (defined.is_err()) {
            if (defined.unwrap_err() == HeapError::InvalidArrayLength)
                return Ok(range_error("invalid array length"_str));
            rstd::panic("invalid array handle");
        }
        return Ok(Completion::normal(Value::Boolean(defined.unwrap())));
    }
    auto define_property(ObjectId object, const PropertyKey &key,
                         const PropertyDescriptor &descriptor, Span span)
        -> Result<Completion, Diagnostic> {
        auto snapshot = heap_.proxy(object).unwrap();
        if (snapshot.is_some()) {
            rstd_try(tick(span));
            DepthGuard depth(*this);
            OperationContext context{*this};
            return proxy_operations::define(context, *snapshot, key, descriptor, span);
        }
        if (heap_.is_module_namespace(object).unwrap() && key.is_string()) {
            auto ready = rstd_try(prepare_namespace(object, &key));
            if (ready.abrupt())
                return Ok(rstd::move(ready));
            auto entry = heap_.module_namespace_export(object, key).unwrap();
            if (entry.is_none())
                return Ok(Completion::normal(Value::Boolean(false)));
            auto current = namespace_export_value(*entry);
            if (current.abrupt())
                return Ok(rstd::move(current));
            bool allowed =
                (descriptor.configurable.is_none() || !*descriptor.configurable) &&
                (descriptor.enumerable.is_none() || *descriptor.enumerable) &&
                !descriptor.is_accessor() &&
                (descriptor.writable.is_none() || *descriptor.writable) &&
                (descriptor.value.is_none() || same_value(*descriptor.value, *current.value()));
            return Ok(Completion::normal(Value::Boolean(allowed)));
        }
        auto defined = heap_.define_property(object, key, descriptor);
        if (defined.is_err()) {
            if (defined.unwrap_err() == HeapError::InvalidArrayLength)
                return Ok(range_error("invalid array length"_str));
            rstd::panic("invalid property definition handle");
        }
        auto result = defined.unwrap();
        if (result.is_Defined())
            return Ok(Completion::normal(Value::Boolean(result.as_Defined().success)));
        if (result.is_TypedArrayElement()) {
            auto &request = result.as_TypedArrayElement();
            return set_typed_array_index(request.object, request.index, request.value, span);
        }
        auto &request = result.as_ArrayLength();
        return finish_array_length(request.object, request.descriptor, span);
    }
    auto reference(const Script &script, ExpressionId target)
        -> Result<ReferenceResult, Diagnostic> {
        auto result = rstd_try(evaluate_operand(script, target));
        if (result.is_Abrupt())
            return Ok(ReferenceResult::Abrupt(rstd::move(result.as_Abrupt().completion)));
        return Ok(ReferenceResult::Reference(rstd::move(result.as_Reference().value)));
    }
    auto evaluate_operand(const Script &script, ExpressionId expression)
        -> Result<OperandResult, Diagnostic> {
        return drive_expressions(
            ExpressionExecution(script, expression, context_->snapshot(), ExpressionMode::Operand));
    }
    auto get_operand(OperandResult &operand, Span span) -> Result<Completion, Diagnostic> {
        if (operand.is_Abrupt())
            return Ok(rstd::move(operand.as_Abrupt().completion));
        if (operand.is_Reference())
            return get_reference(operand.as_Reference().value, span);
        return Ok(Completion::normal(operand.as_Value().value));
    }
    auto call_receiver(const Reference &reference) const -> Value {
        if (reference.property_reference())
            return reference_receiver(reference);
        return reference.with_base();
    }
    auto delete_reference(Reference &reference, Span span) -> Result<Completion, Diagnostic> {
        auto roots = heap_.retain_scoped(reference);
        rstd_assert(!reference.base.is_Private());
        Value lookup;
        if (reference.base.is_Property()) {
            if (reference.base.as_Property().super_reference)
                return Ok(binding_error({BindingFailureKind::ReferenceError, JsString{},
                                         "cannot delete a super property"_str}));
            auto prepared = rstd_try(prepare_property(reference, span));
            if (prepared.abrupt())
                return Ok(rstd::move(prepared));
            lookup = *prepared.value();
        }
        bool removed;
        if (reference.base.is_Property()) {
            OperationContext context{*this};
            auto result = rstd_try(context.delete_property(
                lookup, PropertyKey::from_value(reference.base.as_Property().key), span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            removed = result.value()->as_Boolean().value;
        } else {
            OperationContext context{*this};
            auto result =
                rstd_try(realm().environment().delete_reference(context, reference, span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            removed = result.value()->as_Boolean().value;
        }
        if (!removed && reference.strict)
            return Ok(type_error("cannot delete property"_str));
        return Ok(Completion::normal(Value::Boolean(removed)));
    }
    auto prepare_property_key(Value &key, Span span) -> Result<Completion, Diagnostic> {
        auto converted = rstd_try(to_property_key(key, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        key = *converted.value();
        return Ok(Completion::normal());
    }
    auto prepare_property(Reference &reference, Span span) -> Result<Completion, Diagnostic> {
        auto &property = reference.base.as_Property();
        auto object = rstd_try(to_object(property.base, span));
        if (object.abrupt() || PropertyKey::accepts(property.key))
            return Ok(rstd::move(object));
        auto wrapper_root =
            property.base.is_Object() ? None<Root>() : Some(heap_.root(*object.value()).unwrap());
        auto converted = rstd_try(prepare_property_key(property.key, span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        return Ok(rstd::move(object));
    }
    auto instance_of(Value target, Value value, Span span) -> Result<Completion, Diagnostic> {
        if (depth_ >= options_.max_depth)
            return Err(
                Diagnostic{DiagnosticKind::ResourceLimit, span, "execution depth exceeded"_str});
        DepthGuard guard(*this);
        rstd_try(tick(span));
        if (!target.is_Object())
            return Ok(type_error("right operand is not an object"_str));
        auto method = rstd_try(get_reference(
            Reference::property(target,
                                Value::Symbol(symbols_.well_known(WellKnownSymbol::HasInstance))),
            span));
        if (method.abrupt())
            return Ok(rstd::move(method));
        if (!method.value()->is_Undefined() && !method.value()->is_Null()) {
            if (!heap_.is_callable(*method.value()).unwrap())
                return Ok(type_error("Symbol.hasInstance is not callable"_str));
            Vec<Value> arguments;
            arguments.push(Value(value));
            auto result = rstd_try(invoke(*method.value(), target, arguments.as_slice(), span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            return Ok(Completion::normal(Value::Boolean(result.value()->to_boolean())));
        }
        if (!heap_.is_callable(target).unwrap())
            return Ok(type_error("right operand is not callable"_str));
        return ordinary_has_instance(target, value, span);
    }
    auto ordinary_has_instance(Value target, Value value, Span span)
        -> Result<Completion, Diagnostic> {
        if (!heap_.is_callable(target).unwrap())
            return Ok(Completion::normal(Value::Boolean(false)));
        auto function = heap_.callable(target.as_Object().id).unwrap();
        if (function.is_some() && function->is_Bound())
            return instance_of(function->as_Bound().code.target(), value, span);
        if (!value.is_Object())
            return Ok(Completion::normal(Value::Boolean(false)));
        auto prototype = rstd_try(get_reference(
            Reference::property(target, Value::String(string("prototype"_str))), span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        if (!prototype.value()->is_Object())
            return Ok(type_error("constructor prototype is not an object"_str));
        auto prototype_root = heap_.root(*prototype.value()).unwrap();
        auto current = heap_.root(value).unwrap();
        OperationContext context{*this};
        for (;;) {
            rstd_try(tick(span));
            auto ancestor = rstd_try(context.get_prototype(current.value(), span));
            if (ancestor.abrupt())
                return Ok(rstd::move(ancestor));
            if (ancestor.value()->is_Null())
                return Ok(Completion::normal(Value::Boolean(false)));
            if (same_value(*ancestor.value(), prototype_root.value()))
                return Ok(Completion::normal(Value::Boolean(true)));
            current = heap_.root(*ancestor.value()).unwrap();
        }
    }

    auto reference_receiver(const Reference &reference) const -> Value {
        if (reference.base.is_Private())
            return reference.base.as_Private().base;
        if (reference.base.is_Property()) {
            const auto &property = reference.base.as_Property();
            return property.super_reference ? property.this_value : property.base;
        }
        if (reference.base.is_ObjectEnvironment())
            return Value::Object(reference.base.as_ObjectEnvironment().object);
        return realm().global().value();
    }
    auto finish_property_read(PropertyRead access, Value receiver, Span span)
        -> Result<ValueResult, Diagnostic> {
        if (access.is_Value())
            return Ok(ValueResult::normal(rstd::move(access.as_Value().value)));
        auto getter = rstd::move(access.as_Getter().function);
        if (getter.is_Undefined())
            return Ok(ValueResult::normal(Value{}));
        auto result = rstd_try(invoke(rstd::move(getter), rstd::move(receiver), {}, span));
        return Ok(ValueResult::from_completion(rstd::move(result)));
    }
    auto deferred_namespace(LinkedModuleGraph &graph, usize index, bool linked) -> Value {
        auto &record = graph.records()[index];
        if (!record.deferred_namespace) {
            auto root = heap_.make_module_namespace(true).unwrap();
            if (linked)
                heap_.copy_deferred_exports(id(record.instance.namespace_object_), id(root))
                    .unwrap();
            (void)deferred_namespaces_.insert(
                id(root).slot, DeferredNamespace{id(root), graph.storage_.downgrade(), index});
            record.deferred_namespace = Some(rstd::move(root));
        }
        return record.deferred_namespace->value();
    }
    auto prepare_namespace(ObjectId object, const PropertyKey *key = nullptr)
        -> Result<Completion, Diagnostic> {
        if (deferred_namespaces_.is_empty() ||
            (key && (!key->is_string() || key->string().equals_ascii("then"_str))))
            return Ok(Completion::normal());
        auto entry = deferred_namespaces_.get(object.slot);
        if (!entry || (**entry).object != object)
            return Ok(Completion::normal());
        auto storage = (**entry).graph.upgrade();
        if (!storage)
            return Ok(type_error("deferred module graph was released"_str));
        LinkedModuleGraph graph;
        graph.storage_ = storage.unwrap();
        auto result = rstd_try(evaluate_deferred(graph, (**entry).index));
        if (!result.abrupt())
            (void)deferred_namespaces_.remove(object.slot);
        return Ok(rstd::move(result));
    }
    auto namespace_export_value(const ModuleNamespaceExport &entry) -> Completion {
        if (entry.namespace_object.is_some())
            return Completion::normal(Value::Object(*entry.namespace_object));
        auto reference =
            Reference{ReferenceBase::Declarative(entry.environment), JsString(entry.binding), true};
        auto value = realm().environment().get(reference);
        return value.is_err() ? binding_error(value.unwrap_err())
                              : Completion::normal(value.unwrap().as_Value().value);
    }
    auto finish_property_lookup(ObjectId object, PropertyLookup &lookup, const PropertyKey &key,
                                const Value &receiver, Span span)
        -> Result<ValueResult, Diagnostic> {
        switch (lookup.tag()) {
        case PropertyLookup::Tag::Value:
            return Ok(ValueResult::normal(rstd::move(lookup.as_Value().value)));
        case PropertyLookup::Tag::Getter: {
            auto current_root = heap_.root(Value::Object(object)).unwrap();
            return finish_property_read(
                PropertyRead::Getter(rstd::move(lookup.as_Getter().function)), receiver, span);
        }
        case PropertyLookup::Tag::Proxy: {
            auto current_root = heap_.root(Value::Object(object)).unwrap();
            DepthGuard depth(*this);
            OperationContext context{*this};
            auto result = rstd_try(
                proxy_operations::get(context, lookup.as_Proxy().snapshot, key, receiver, span));
            return Ok(ValueResult::from_completion(rstd::move(result)));
        }
        case PropertyLookup::Tag::ModuleNamespace: {
            auto current_root = heap_.root(Value::Object(object)).unwrap();
            auto receiver_root = heap_.root_if_traced(receiver).unwrap();
            auto ready = rstd_try(prepare_namespace(object, &key));
            if (ready.abrupt())
                return Ok(ValueResult::from_completion(rstd::move(ready)));
            auto entry = heap_.module_namespace_export(object, key).unwrap();
            return Ok(entry.is_some() ? ValueResult::from_completion(namespace_export_value(*entry))
                                      : ValueResult::normal(Value{}));
        }
        case PropertyLookup::Tag::Prototype:
        case PropertyLookup::Tag::Presence:
            rstd::unreachable();
        }
        rstd::unreachable();
    }
    auto read_property(ObjectId object, const PropertyKey &key, const Value &receiver, Span span)
        -> Result<ValueResult, Diagnostic> {
        // Ticking and inspecting the prototype chain do not collect the heap.
        for (;;) {
            rstd_try(tick(span));
            auto lookup = heap_.lookup_property(object, key, PropertyQuery::Read).unwrap();
            if (!lookup.is_Prototype())
                return finish_property_lookup(object, lookup, key, receiver, span);
            if (lookup.as_Prototype().object.is_none())
                return Ok(ValueResult::normal(Value{}));
            object = *lookup.as_Prototype().object;
        }
    }
    auto finish_property_write(PropertyWrite access, Value value, Value receiver, Span span)
        -> Result<Completion, Diagnostic> {
        if (access.is_ArrayLength()) {
            auto &request = access.as_ArrayLength();
            return finish_array_length(request.object, request.descriptor, span);
        }
        if (access.is_TypedArrayElement()) {
            auto &request = access.as_TypedArrayElement();
            return set_typed_array_index(request.object, request.index, value, span);
        }
        if (access.is_Stored())
            return Ok(Completion::normal(Value::Boolean(access.as_Stored().success)));
        auto setter = access.as_Setter().function;
        if (setter.is_Undefined())
            return Ok(Completion::normal(Value::Boolean(false)));
        Vec<Value> arguments;
        arguments.push(rstd::move(value));
        auto called = rstd_try(invoke(setter, receiver, arguments.as_slice(), span));
        if (called.abrupt())
            return Ok(rstd::move(called));
        return Ok(Completion::normal(Value::Boolean(true)));
    }
    auto set_property(ObjectId object, const PropertyKey &key, Value value, Value receiver,
                      Span span) -> Result<Completion, Diagnostic> {
        rstd_try(tick(span));
        if (receiver.is_Object() && receiver.as_Object().id == object &&
            heap_.write_own_ordinary_data_value(object, key, value).unwrap())
            return Ok(Completion::normal(Value::Boolean(true)));
        auto current = heap_.root(Value::Object(object)).unwrap();
        auto receiver_root = heap_.root(receiver).unwrap();
        auto value_root = heap_.root(value).unwrap();
        OperationContext context{*this};
        for (;;) {
            auto id = current.value().as_Object().id;
            auto snapshot = heap_.proxy(id).unwrap();
            if (snapshot.is_some()) {
                DepthGuard depth(*this);
                return proxy_operations::set(context, *snapshot, key, value, receiver, span);
            }
            if (heap_.is_module_namespace(id).unwrap())
                return Ok(Completion::normal(Value::Boolean(false)));
            if (auto numeric = heap_.typed_array_numeric_index(id, key).unwrap();
                numeric.is_some()) {
                if (receiver.is_Object() && receiver.as_Object().id == id)
                    return set_typed_array_index(id, *numeric, value, span);
                if (heap_.typed_array_integer_index(id, *numeric).unwrap().is_none())
                    return Ok(Completion::normal(Value::Boolean(true)));
            }
            auto property = heap_.own_property(id, key).unwrap();
            if (property.is_some()) {
                if (property->accessor)
                    return finish_property_write(PropertyWrite::Setter(property->setter), value,
                                                 receiver, span);
                if (!property->writable)
                    return Ok(Completion::normal(Value::Boolean(false)));
                break;
            }
            auto prototype = heap_.prototype(id).unwrap();
            if (prototype.is_none())
                break;
            current = heap_.root(Value::Object(*prototype)).unwrap();
            rstd_try(tick(span));
        }
        if (!receiver.is_Object())
            return Ok(Completion::normal(Value::Boolean(false)));
        auto own = rstd_try(context.own_property(receiver, key, span));
        if (own.is_Abrupt())
            return Ok(rstd::move(own.as_Abrupt().value));
        const auto &property = own.as_Property().value;
        PropertyDescriptor descriptor;
        descriptor.value = Some(Value(value));
        if (property.is_some()) {
            if (property->accessor || !property->writable)
                return Ok(Completion::normal(Value::Boolean(false)));
        } else {
            descriptor.writable = Some(true);
            descriptor.enumerable = Some(true);
            descriptor.configurable = Some(true);
        }
        return define_property(receiver.as_Object().id, key, descriptor, span);
    }

    auto get_primitive_property(const Value &base, const PropertyKey &key, const Value &receiver,
                                Span span) -> Result<ValueResult, Diagnostic> {
        rstd_try(tick(span));
        if (base.is_String()) {
            auto own = Heap::primitive_string_property(base.as_String().value, key);
            if (own.is_some())
                return Ok(ValueResult::normal(rstd::move(*own)));
        }
        return read_property(realm().primitive_prototype(base.tag()), key, receiver, span);
    }
    auto get_value_property(const Value &base, const PropertyKey &key, const Value &receiver,
                            Span span) -> Result<ValueResult, Diagnostic> {
        if (base.is_Object())
            return read_property(base.as_Object().id, key, receiver, span);
        if (base.is_Null() || base.is_Undefined()) {
            auto result = rstd_try(to_object(base, span));
            return Ok(ValueResult::from_completion(rstd::move(result)));
        }
        return get_primitive_property(base, key, receiver, span);
    }
    static auto property_destination(Value &base, Value *receiver) {
        return [&base, receiver](auto &&value) {
            if (receiver)
                *receiver = rstd::move(base);
            base = rstd::forward<decltype(value)>(value);
        };
    }
    template <class Store>
    static auto finish_property_load(Value &base, ValueResult &&result, Store store) -> bool {
        const bool abrupt = result.abrupt();
        if (abrupt)
            base = rstd::move(result).take_value();
        else
            store(rstd::move(result).take_value());
        return abrupt;
    }
    template <class Store>
    auto lookup_named_property(Heap::NamedPropertyRead &path, const PropertyKey &key, Value &base,
                               Span span, Store store) -> Result<bool, Diagnostic> {
        for (;;) {
            rstd_try(tick(span));
            auto lookup = heap_.load_named_property(path, store).unwrap();
            if (lookup.is_none())
                return Ok(false);
            if (!lookup->is_Prototype()) {
                auto result =
                    rstd_try(finish_property_lookup(path.object(), *lookup, key, base, span));
                return Ok(finish_property_load(base, rstd::move(result), store));
            }
            if (lookup->as_Prototype().object.is_none()) {
                store(Value{});
                return Ok(false);
            }
        }
    }
    auto named_property_target(const Value &base, const bytecode::NamedProperty &property,
                               ObjectId &prototype, rstd::uint64_t &steps) -> const ObjectId * {
        // The literal key is charged separately from the property access.
        steps = 1;
        if (base.is_Object())
            return &base.as_Object().id;
        if (base.is_Null() || base.is_Undefined())
            return nullptr;
        ++steps;
        if (base.is_String() && property.string_kind != PropertyKey::StringPropertyKind::Ordinary)
            return nullptr;
        prototype = realm().primitive_prototype(base.tag());
        return &prototype;
    }
    auto read_named_property(Value &base, const bytecode::NamedProperty &property, Value *receiver,
                             Heap::NamedPropertyLink &link) -> Result<bool, Diagnostic> {
        const auto &key = link.key();
        const auto span = property.access_span;
        auto store = property_destination(base, receiver);
        rstd::uint64_t steps;
        ObjectId prototype;
        auto *object = named_property_target(base, property, prototype, steps);
        if (!object) {
            rstd_try(tick_many(span, steps));
            if (!base.is_String()) {
                auto result = rstd_try(get_value_property(base, key, base, span));
                return Ok(finish_property_load(base, rstd::move(result), store));
            }
            auto own =
                Heap::primitive_string_property(base.as_String().value, key, property.string_kind);
            if (own.is_some()) {
                store(rstd::move(*own));
                return Ok(false);
            }
            steps = 0;
            prototype = realm().primitive_prototype(base.tag());
            object = &prototype;
        }
        auto try_store = [this, steps, store](const Value &value, auto depth) {
            if (!try_charge_steps(steps + depth))
                return false;
            store(value);
            return true;
        };
        if (heap_.try_load_named_property(*object, link, try_store)) [[likely]]
            return Ok(false);
        rstd_try(tick_many(span, steps));
        Heap::NamedPropertyRead path(*object, link);
        return lookup_named_property(path, key, base, span, store);
    }
    auto typed_index(const Reference &reference) const -> Option<double> {
        const auto &property = reference.base.as_Property();
        if (property.super_reference || !property.base.is_Object() || !property.key.is_Number() ||
            heap_.typed_array_snapshot(property.base.as_Object().id).unwrap().is_none())
            return None();
        // Numeric -0 becomes the property key "0". String "-0" takes the normal path.
        double index = property.key.as_Number().value;
        return Some(index == 0 ? 0.0 : index);
    }
    auto read_reference(Reference &reference, Span span) -> Result<ValueResult, Diagnostic> {
        auto roots = heap_.retain_scoped(reference);
        if (reference.base.is_Private()) {
            const auto &member = reference.base.as_Private();
            if (!member.base.is_Object())
                return Ok(ValueResult::from_completion(
                    type_error("private receiver is not an object"_str)));
            auto access = heap_.private_get_access(member.base.as_Object().id, member.name);
            if (access.is_err()) {
                auto error = access.unwrap_err();
                rstd_assert(error == HeapError::MissingPrivateElement ||
                            error == HeapError::MissingPrivateGetter);
                return Ok(
                    ValueResult::from_completion(type_error("private element cannot be read"_str)));
            }
            return finish_property_read(access.unwrap(), member.base, span);
        }
        if (reference.base.is_Property()) {
            auto &property = reference.base.as_Property();
            if (!property.key.is_String() && !property.key.is_Symbol()) {
                if (auto index = typed_index(reference); index.is_some()) {
                    rstd_try(tick(span));
                    auto item =
                        heap_.read_typed_array_index(property.base.as_Object().id, *index).unwrap();
                    return Ok(ValueResult::normal(item.is_some() ? rstd::move(*item) : Value{}));
                }
                if (property.base.is_Null() || property.base.is_Undefined()) {
                    auto result = rstd_try(to_object(property.base, span));
                    return Ok(ValueResult::from_completion(rstd::move(result)));
                }
                auto converted = rstd_try(prepare_property_key(property.key, span));
                if (converted.abrupt())
                    return Ok(ValueResult::from_completion(rstd::move(converted)));
            }
            auto key = PropertyKey::from_value(property.key);
            return get_value_property(property.base, key, reference_receiver(reference), span);
        }
        OperationContext context{*this};
        return realm().environment().get_value(context, reference, span);
    }
    auto get_reference(Reference &reference, Span span = {}) -> Result<Completion, Diagnostic> {
        auto result = rstd_try(read_reference(reference, span));
        return Ok(rstd::move(result).into_completion());
    }
    auto get_reference(Reference &&reference, Span span = {}) -> Result<Completion, Diagnostic> {
        return get_reference(reference, span);
    }
    auto finish_reference_write(const Reference &reference, Completion result) -> Completion {
        if (result.abrupt())
            return result;
        if (reference.strict && !result.value()->as_Boolean().value)
            return type_error("property is not writable"_str);
        return Completion::normal();
    }
    auto put_reference(Reference &reference, Value value, Span span = {})
        -> Result<Completion, Diagnostic> {
        auto roots = heap_.retain_scoped(reference);
        auto value_root = heap_.root_if_traced(value).unwrap();
        auto write = [&]() -> Result<Completion, Diagnostic> {
            if (reference.base.is_Private()) {
                const auto &member = reference.base.as_Private();
                if (!member.base.is_Object())
                    return Ok(type_error("private receiver is not an object"_str));
                auto access =
                    heap_.private_set_access(member.base.as_Object().id, member.name, value);
                if (access.is_err()) {
                    auto error = access.unwrap_err();
                    rstd_assert(error == HeapError::MissingPrivateElement ||
                                error == HeapError::PrivateElementNotWritable);
                    return Ok(type_error("private element cannot be written"_str));
                }
                return finish_property_write(access.unwrap(), value, member.base, span);
            }
            if (reference.base.is_Property()) {
                if (auto index = typed_index(reference); index.is_some()) {
                    rstd_try(tick(span));
                    return set_typed_array_index(reference.base.as_Property().base.as_Object().id,
                                                 *index, value, span);
                }
                auto prepared = rstd_try(prepare_property(reference, span));
                if (prepared.abrupt())
                    return Ok(rstd::move(prepared));
                auto &property = reference.base.as_Property();
                return set_property(prepared.value()->as_Object().id,
                                    PropertyKey::from_value(property.key), value,
                                    reference_receiver(reference), span);
            }
            OperationContext context{*this};
            return realm().environment().put(context, reference, value, span);
        };
        auto result = finish_reference_write(reference, rstd_try(write()));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return Ok(Completion::normal(rstd::move(value)));
    }
    struct OperationContext {
        Runtime &runtime;
        auto run_options() const -> const RunOptions & { return runtime.options_; }
        auto error_stack(Span span) const -> JsString {
            auto script = runtime.active_script();
            if (!script)
                return {};
            const auto &source = script->source();
            if (span.begin > source.text().length())
                return {};
            auto position = source.position(span.begin);
            return string(rstd::format("at {}:{}:{}", source.name(), position.line, position.column)
                              .as_str());
        }
        auto realm_id() const -> RealmId { return runtime.realm().identity(); }
        auto random() -> double {
            auto hasher = runtime.random_state_.build_hasher();
            hasher.write_value(runtime.random_counter_++);
            return double(hasher.finish().to_primitive() >> 11) * 0x1p-53;
        }
        auto get(Value value, PropertyKey key, Span span) -> Result<Completion, Diagnostic> {
            return runtime.get_reference(Reference::property(value, key.value()), span);
        }
        auto get(Value object, const PropertyKey &key, Value receiver, Span span)
            -> Result<Completion, Diagnostic> {
            auto result = rstd_try(
                runtime.read_property(object.as_Object().id, key, rstd::move(receiver), span));
            return Ok(rstd::move(result).into_completion());
        }
        auto set(Value object, const PropertyKey &key, Value value, Value receiver, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.set_property(object.as_Object().id, key, rstd::move(value), receiver,
                                        span);
        }
        auto construct(Value function, slice<Value> arguments, Value new_target, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.invoke_constructor(function, new_target, arguments, span);
        }
        auto constructor_intrinsic(Value function, builtins::PrototypeIntrinsic intrinsic,
                                   Span span) -> Result<Completion, Diagnostic> {
            auto identity =
                runtime.heap_.function_realm(function.as_Object().id, runtime.realm().identity());
            if (identity.is_err()) {
                if (identity.unwrap_err() == HeapError::RevokedProxy)
                    return Ok(runtime.type_error("proxy is revoked"_str));
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "cannot resolve constructor Realm"_str});
            }
            if (!runtime.owns_realm(identity.unwrap()))
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "constructor Realm does not belong to this Runtime"_str});
            auto prototype =
                runtime.realms_[identity.unwrap().slot].as_ptr().as_raw_ptr()->prototype(intrinsic);
            return Ok(Completion::normal(Value::Object(prototype)));
        }
        auto is_foreign_intrinsic_array(Value function, Span span)
            -> Result<Completion, Diagnostic> {
            auto result = runtime.is_foreign_intrinsic_array(function);
            if (result.is_ok())
                return Ok(Completion::normal(Value::Boolean(result.unwrap())));
            if (result.unwrap_err() == HeapError::RevokedProxy)
                return Ok(runtime.type_error("proxy is revoked"_str));
            return Err(Diagnostic{DiagnosticKind::HostError, span,
                                  "cannot resolve Array constructor Realm"_str});
        }
        auto is_constructor(const Value &value) -> bool {
            return runtime.heap_.is_constructor(value).unwrap();
        }
        auto call(Value function, Value receiver, slice<Value> arguments, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.invoke(function, receiver, arguments, span);
        }
        auto set(Value object, PropertyKey key, Value value, Span span)
            -> Result<Completion, Diagnostic> {
            auto reference = Reference::property(object, key.value(), true);
            return runtime.put_reference(reference, rstd::move(value), span);
        }
        auto set_typed_array_element(const Value &view, usize index, const Value &value, Span span)
            -> Result<Completion, Diagnostic> {
            rstd_try(runtime.tick(span));
            auto written = rstd_try(runtime.set_typed_array_index(
                view.as_Object().id, double(index.to_primitive()), value, span));
            if (!written.abrupt() && !written.value()->as_Boolean().value)
                return Ok(runtime.type_error("property is not writable"_str));
            return Ok(rstd::move(written));
        }
        auto try_step_array_values(const iteration::Record &record) -> Option<Value> {
            // Call next, read length and element, then read done and value.
            constexpr auto steps = 5;
            if (runtime.agent_.control.is_some() || runtime.remaining_steps_ < steps ||
                runtime.depth_ + 1 >= runtime.options_.max_depth || runtime.call_stack_full() ||
                runtime.heap_.collection_due())
                return None();
            auto value = runtime.heap_.try_step_array_values(
                record.iterator.value(), record.next_method.value(), runtime.realm_id());
            if (value.is_some())
                (void)runtime.try_charge_steps(steps);
            return value;
        }
        auto try_move_array_element(ObjectId id, double from, double to) -> bool {
            // HasProperty, Get and Set each cost one lookup for an existing own element.
            constexpr auto steps = 3;
            if (runtime.agent_.control.is_some() || runtime.remaining_steps_ < steps ||
                !runtime.heap_.borrow_dense_array_element(id, to))
                return false;
            const auto *value = runtime.heap_.borrow_dense_array_element(id, from);
            if (!value || !runtime.heap_.try_store_array_element(id, to, *value, 1))
                return false;
            if (!runtime.try_charge_steps(steps))
                rstd::panic("array move exceeded available steps");
            return true;
        }
        auto own_property(Value object, const PropertyKey &key, Span span)
            -> Result<OwnPropertyResult, Diagnostic> {
            auto snapshot = runtime.heap_.proxy(object.as_Object().id).unwrap();
            if (snapshot.is_some()) {
                rstd_try(runtime.tick(span));
                DepthGuard depth(runtime);
                return proxy_operations::own_property(*this, *snapshot, key, span);
            }
            auto id = object.as_Object().id;
            if (runtime.heap_.is_module_namespace(id).unwrap() && key.is_string()) {
                auto ready = rstd_try(runtime.prepare_namespace(id, &key));
                if (ready.abrupt())
                    return Ok(OwnPropertyResult::Abrupt(rstd::move(ready)));
                auto entry = runtime.heap_.module_namespace_export(id, key).unwrap();
                if (entry.is_none())
                    return Ok(OwnPropertyResult::property(runtime.heap_, None<Property>()));
                auto value = runtime.namespace_export_value(*entry);
                if (value.abrupt())
                    return Ok(OwnPropertyResult::Abrupt(rstd::move(value)));
                return Ok(OwnPropertyResult::property(
                    runtime.heap_,
                    Some(Property(DataProperty{key, *value.value(), true, true, false}))));
            }

            return Ok(OwnPropertyResult::property(
                runtime.heap_, runtime.heap_.own_property(object.as_Object().id, key).unwrap()));
        }
        auto own_keys(Value object, Span span) -> Result<OwnKeysResult, Diagnostic> {
            auto snapshot = runtime.heap_.proxy(object.as_Object().id).unwrap();
            if (snapshot.is_some()) {
                rstd_try(runtime.tick(span));
                DepthGuard depth(runtime);
                return proxy_operations::own_keys(*this, *snapshot, span);
            }

            if (!runtime.deferred_namespaces_.is_empty() &&
                runtime.heap_.is_module_namespace(object.as_Object().id).unwrap()) {
                auto ready = rstd_try(runtime.prepare_namespace(object.as_Object().id));
                if (ready.abrupt())
                    return Ok(OwnKeysResult::Abrupt(rstd::move(ready)));
            }
            return Ok(OwnKeysResult::Keys(runtime.heap_.own_keys(object.as_Object().id).unwrap()));
        }
        auto get_prototype(Value object, Span span) -> Result<Completion, Diagnostic> {
            auto snapshot = runtime.heap_.proxy(object.as_Object().id).unwrap();
            if (snapshot.is_some()) {
                rstd_try(runtime.tick(span));
                DepthGuard depth(runtime);
                return proxy_operations::get_prototype(*this, *snapshot, span);
            }

            auto prototype = runtime.heap_.prototype(object.as_Object().id).unwrap();
            return Ok(Completion::normal(prototype.is_some() ? Value::Object(*prototype)
                                                             : Value::Null()));
        }
        auto set_prototype(Value object, Value prototype, Span span)
            -> Result<Completion, Diagnostic> {
            auto snapshot = runtime.heap_.proxy(object.as_Object().id).unwrap();
            if (snapshot.is_some()) {
                rstd_try(runtime.tick(span));
                DepthGuard depth(runtime);
                return proxy_operations::set_prototype(*this, *snapshot, prototype, span);
            }

            return Ok(Completion::normal(Value::Boolean(
                runtime.heap_
                    .set_prototype(object.as_Object().id,
                                   prototype.is_Object() ? Some(prototype.as_Object().id) : None())
                    .unwrap())));
        }
        auto is_extensible(Value object, Span span) -> Result<Completion, Diagnostic> {
            auto snapshot = runtime.heap_.proxy(object.as_Object().id).unwrap();
            if (snapshot.is_some()) {
                rstd_try(runtime.tick(span));
                DepthGuard depth(runtime);
                return proxy_operations::extensibility(*this, *snapshot, false, span);
            }

            return Ok(Completion::normal(
                Value::Boolean(runtime.heap_.extensible(object.as_Object().id).unwrap())));
        }
        auto prevent_extensions(Value object, Span span) -> Result<Completion, Diagnostic> {
            auto snapshot = runtime.heap_.proxy(object.as_Object().id).unwrap();
            if (snapshot.is_some()) {
                rstd_try(runtime.tick(span));
                DepthGuard depth(runtime);
                return proxy_operations::extensibility(*this, *snapshot, true, span);
            }

            return Ok(Completion::normal(
                Value::Boolean(runtime.heap_.prevent_extensions(object.as_Object().id).unwrap())));
        }
        auto delete_property(Value object, const PropertyKey &key, Span span)
            -> Result<Completion, Diagnostic> {
            auto snapshot = runtime.heap_.proxy(object.as_Object().id).unwrap();
            if (snapshot.is_some()) {
                rstd_try(runtime.tick(span));
                DepthGuard depth(runtime);
                return proxy_operations::has_or_delete(*this, *snapshot, key, true, span);
            }

            if (!runtime.deferred_namespaces_.is_empty() &&
                runtime.heap_.is_module_namespace(object.as_Object().id).unwrap()) {
                auto ready = rstd_try(runtime.prepare_namespace(object.as_Object().id, &key));
                if (ready.abrupt())
                    return Ok(rstd::move(ready));
            }
            return Ok(Completion::normal(Value::Boolean(
                runtime.heap_.delete_property(object.as_Object().id, key).unwrap())));
        }
        auto remove(Value object, const PropertyKey &key, Span span)
            -> Result<Completion, Diagnostic> {
            auto deleted = rstd_try(delete_property(object, key, span));
            if (deleted.abrupt())
                return Ok(rstd::move(deleted));
            if (!deleted.value()->as_Boolean().value)
                return Ok(runtime.type_error("cannot delete property"_str));
            return Ok(Completion::normal());
        }
        auto has(Value object, const PropertyKey &key, Span span)
            -> Result<Completion, Diagnostic> {
            auto id = object.as_Object().id;
            for (;;) {
                rstd_try(runtime.tick(span));
                if (!runtime.deferred_namespaces_.is_empty() &&
                    runtime.heap_.is_module_namespace(id).unwrap()) {
                    auto ready = rstd_try(runtime.prepare_namespace(id, &key));
                    if (ready.abrupt())
                        return Ok(rstd::move(ready));
                }
                auto lookup = runtime.heap_.lookup_property(id, key, PropertyQuery::Has).unwrap();
                if (lookup.is_Presence())
                    return Ok(Completion::normal(Value::Boolean(lookup.as_Presence().found)));
                if (lookup.is_Proxy()) {
                    auto current_root = runtime.heap_.root(Value::Object(id)).unwrap();
                    DepthGuard depth(runtime);
                    return proxy_operations::has_or_delete(*this, lookup.as_Proxy().snapshot, key,
                                                           false, span);
                }
                const auto &prototype = lookup.as_Prototype().object;
                if (prototype.is_none())
                    return Ok(Completion::normal(Value::Boolean(false)));
                id = *prototype;
            }
        }
        auto is_array(Value value, Span) -> Result<Completion, Diagnostic> {
            auto array = runtime.heap_.is_array(value);
            if (array.is_err()) {
                rstd_assert(array.unwrap_err() == HeapError::RevokedProxy);
                return Ok(runtime.type_error("proxy has been revoked"_str));
            }
            return Ok(Completion::normal(Value::Boolean(array.unwrap())));
        }
        auto is_callable(const Value &value) -> bool {
            return runtime.heap_.is_callable(value).unwrap();
        }
        auto binding_error(const BindingFailure &failure) -> Completion {
            return runtime.binding_error(failure);
        }
        auto type_error(ref<str> message) -> Completion { return runtime.type_error(message); }
        auto range_error(ref<str> message) -> Completion { return runtime.range_error(message); }
        auto uri_error(ref<str> message) -> Completion { return runtime.uri_error(message); }
        auto syntax_error(ref<str> message) -> Completion {
            return runtime.binding_error({BindingFailureKind::SyntaxError, JsString{}, message});
        }
        auto ordinary_has_instance(Value target, Value value, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.ordinary_has_instance(target, value, span);
        }
        auto symbols() -> SymbolRegistry & { return runtime.symbols_; }
        auto heap() -> Heap & { return runtime.heap_; }
        auto agent_can_suspend() const -> bool { return runtime.agent_.can_suspend; }
        auto wait_atomic(const SharedArrayBufferData::WaitHandle &handle, Span span)
            -> Result<AtomicWaitStatus, Diagnostic> {
            rstd_try(runtime.check_agent(span));
            auto status = runtime.agent_.control.is_some() ? runtime.agent_.control->wait(handle)
                                                           : handle.wait();
            rstd_try(runtime.check_agent(span));
            if (status == AtomicWaitStatus::Cancelled)
                return Err(
                    Diagnostic{DiagnosticKind::HostError, span, "atomic wait was cancelled"_str});
            return Ok(status);
        }
        auto atomic_wait_async(ObjectId buffer, usize offset, unsigned width,
                               rstd::uint64_t expected, Option<Duration> timeout, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.atomic_wait_async(buffer, offset, width, expected, timeout, span);
        }
        auto notify_atomic_waiters(ObjectId buffer, usize offset, usize count, Span span)
            -> Result<Completion, Diagnostic> {
            auto notified =
                runtime.heap_.notify_atomic_waiters(buffer, offset, count, runtime.job_events_)
                    .unwrap();
            for (usize i{}; i < notified.local.len(); ++i) {
                auto result = runtime.resolve_atomic_wait(notified.local[i], span);
                if (result.is_err()) {
                    for (usize j = i; j < notified.local.len(); ++j)
                        (void)runtime.job_events_.enqueue(AgentEvent(notified.local[j]));
                    return Err(result.unwrap_err());
                }
                auto completion = result.unwrap();
                if (completion.abrupt())
                    return Ok(rstd::move(completion));
            }
            return Ok(Completion::normal(Value::Number(double(notified.count.to_primitive()))));
        }
        auto intrinsics() -> builtins::Intrinsics { return runtime.realm().intrinsics(); }
        auto &regexp_statics() { return runtime.realm().regexp_statics(); }
        auto create_realm() -> RealmId { return runtime.create_realm(); }
        auto make_wrapped_function(RealmId realm, Value target) -> Root {
            return runtime.realm(realm).make_builtin(NativeFunction::Closure, ""_str, 0,
                                                     NativeClosure::ShadowCall(rstd::move(target)));
        }
        auto shadow_eval(RealmId target, Value source, Span span)
            -> Result<Completion, Diagnostic> {
            bool syntax_error{};
            ContextGuard guard(runtime, Some(runtime.global_context(target)));
            runtime.caller_script_ = nullptr;
            auto result =
                rstd_try(runtime.perform_eval(rstd::move(source), false, span, &syntax_error));
            guard.restore_context();
            if (syntax_error)
                return Ok(this->syntax_error("invalid ShadowRealm source"_str));
            if (result.abrupt())
                return Ok(type_error("ShadowRealm evaluation threw"_str));
            return Ok(rstd::move(result));
        }
        auto shadow_import(RealmId target, Value specifier, Span span)
            -> Result<Completion, Diagnostic> {
            auto referrer = runtime.active_script_or_module();
            ContextGuard guard(runtime, Some(runtime.global_context(target)));
            runtime.caller_script_ = nullptr;
            if (referrer)
                runtime.context_
                    ->set_active_script(Some(ScriptOrModule(referrer->script(), target)))
                    .unwrap();
            return runtime.dynamic_import(rstd::move(specifier), Value{}, span,
                                          ImportPhase::Evaluation);
        }
        auto make_closure(NativeClosure closure, unsigned length) -> Root {
            return runtime.make_builtin(NativeFunction::Closure, ""_str, length,
                                        rstd::move(closure));
        }
        void add_to_kept_objects(Value value) {
            for (const auto &root : runtime.kept_objects_)
                if (same_value(root.value(), value))
                    return;
            runtime.kept_objects_.push(runtime.heap_.root(rstd::move(value)).unwrap());
        }
        void enqueue_job(PromiseJob job) {
            Vec<Root> roots;
            auto visit = [&](Value value) { roots.push(runtime.heap_.root(value).unwrap()); };
            job.trace(visit);
            auto origin = runtime.realm().identity();
            auto identity = job.realm(origin, [&](Value callback) {
                return runtime.heap_.function_realm(callback.as_Object().id, origin);
            });
            runtime.enqueue_job(QueuedJob{Some(rstd::move(job)), None<QueuedJob::Import>(),
                                          rstd::move(roots), identity, origin,
                                          runtime.active_script_or_module()});
        }
        auto make_function(NativeFunction function, ref<str> name, unsigned length) -> Root {
            return runtime.make_builtin(function, name, length);
        }
        auto to_object(Value value, Span span) -> Result<Completion, Diagnostic> {
            return builtins::to_object(*this, value, span);
        }
        auto define(ObjectId object, const PropertyKey &key, const PropertyDescriptor &desc,
                    Span span) -> Result<Completion, Diagnostic> {
            return runtime.define_property(object, key, desc, span);
        }
        auto tick(Span span) -> Result<rstd::empty, Diagnostic> { return runtime.tick(span); }
        auto tick_many(Span span, rstd::uint64_t count) -> Result<rstd::empty, Diagnostic> {
            return runtime.tick_many(span, count);
        }
        auto dynamic_function(JsString parameters, JsString body, Value target, Span span,
                              DynamicFunctionKind kind) -> Result<Completion, Diagnostic> {
            return runtime.make_dynamic_function(rstd::move(parameters), rstd::move(body), target,
                                                 span, kind);
        }
    };
    auto atomic_wait_async(ObjectId buffer, usize offset, unsigned width, rstd::uint64_t expected,
                           Option<Duration> timeout, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        auto created = rstd_try(
            builtins::promise::capability(context, realm().promise_constructor().value(), span));
        if (created.is_Abrupt())
            return Ok(rstd::move(created.as_Abrupt().completion));
        auto capability = rstd::move(created.as_Capability().value);
        Vec<Root> roots;
        roots.push(heap_.root(capability.promise).unwrap());
        roots.push(heap_.root(capability.resolve).unwrap());
        roots.push(heap_.root(capability.reject).unwrap());
        auto object = heap_.make_object(Some(id(realm().object_prototype()))).unwrap();
        if (next_atomic_wait_token_ == usize::MAX)
            return Err(Diagnostic{DiagnosticKind::ResourceLimit, span,
                                  "atomic wait token limit exceeded"_str});
        auto token = next_atomic_wait_token_++;
        auto handle = heap_
                          .prepare_atomic_wait(buffer, offset, width, expected, timeout,
                                               Some(AtomicWaitTarget{job_events_.share(), token}))
                          .unwrap()
                          .unwrap();
        bool asynchronous = handle.was_enqueued();
        Value value = asynchronous
                          ? capability.promise
                          : Value::String(string(handle.poll() == AtomicWaitStatus::NotEqual
                                                     ? "not-equal"_str
                                                     : "timed-out"_str));
        if (asynchronous) {
            Option<AgentControl::WaitRegistration> registration;
            if (agent_.control.is_some())
                registration = Some(agent_.control->register_wait(handle));
            rstd_try(check_agent(span));
            atomic_waits_.push(PendingAtomicWait{token, rstd::move(handle), capability,
                                                 rstd::move(roots), rstd::move(registration)});
        }
        (void)heap_
            .define_data_property(id(object), {string("async"_str), Value::Boolean(asynchronous)})
            .unwrap();
        (void)heap_.define_data_property(id(object), {string("value"_str), value}).unwrap();
        return Ok(Completion::normal(object.value()));
    }
    auto resolve_atomic_wait(const AgentEvent &event, Span span) -> Result<Completion, Diagnostic> {
        const auto &resolved = event.as_WaitResolved();
        for (usize i{}; i < atomic_waits_.len(); ++i) {
            if (atomic_waits_[i].token != resolved.token)
                continue;
            OperationContext context{*this};
            auto result = rstd_try(builtins::promise::call_one(
                context, atomic_waits_[i].capability.resolve,
                Value::String(
                    string(resolved.status == AtomicWaitStatus::Ok ? "ok"_str : "timed-out"_str)),
                span));
            (void)atomic_waits_.remove(i);
            return Ok(rstd::move(result));
        }
        return Ok(Completion::normal(Value{}));
    }
    void poll_atomic_waits() {
        for (const auto &pending : atomic_waits_)
            (void)pending.handle.poll();
    }
    auto to_object(Value value, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return context.to_object(value, span);
    }
    auto to_number(Value value, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return coercion::to_number(context, rstd::move(value), span);
    }
    auto to_numeric(Value value, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return coercion::to_numeric(context, rstd::move(value), span);
    }
    auto to_property_key(Value value, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return coercion::to_property_key(context, rstd::move(value), span);
    }
    auto to_string(Value value, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return coercion::to_string(context, rstd::move(value), span);
    }
    auto dynamic_import(Value specifier, Value options, Span span, ImportPhase phase)
        -> Result<Completion, Diagnostic> {
        auto referrer = active_script_or_module();
        OperationContext context{*this};
        auto specifier_root = heap_.root(specifier).unwrap();
        auto options_root = heap_.root(options).unwrap();
        auto created = rstd_try(
            builtins::promise::capability(context, realm().promise_constructor().value(), span));
        rstd_assert(created.is_Capability());
        auto capability = rstd::move(created.as_Capability().value);
        auto roots = builtins::promise::retain(context, capability);
        auto converted = rstd_try(coercion::to_string(context, specifier, span));
        if (converted.abrupt())
            return builtins::promise::reject_abrupt(context, capability, rstd::move(converted),
                                                    span);
        if (!options.is_Undefined() && !options.is_Object())
            return builtins::promise::reject_abrupt(
                context, capability, type_error("dynamic import options must be an object"_str),
                span);
        Vec<ModuleAttribute> import_attributes;
        if (options.is_Object()) {
            auto attributes = rstd_try(context.get(options, PropertyKey(string("with"_str)), span));
            if (attributes.abrupt())
                return builtins::promise::reject_abrupt(context, capability, rstd::move(attributes),
                                                        span);
            if (!attributes.value()->is_Undefined() && !attributes.value()->is_Object())
                return builtins::promise::reject_abrupt(
                    context, capability,
                    type_error("dynamic import attributes must be an object"_str), span);
            if (attributes.value()->is_Object()) {
                auto object = heap_.root(*attributes.value()).unwrap();
                auto keys = rstd_try(context.own_keys(object.value(), span));
                if (keys.is_Abrupt())
                    return builtins::promise::reject_abrupt(
                        context, capability, rstd::move(keys.as_Abrupt().value), span);
                for (const auto &key : keys.as_Keys().values) {
                    rstd_try(tick(span));
                    if (!key.is_string())
                        continue;
                    auto property = rstd_try(context.own_property(object.value(), key, span));
                    if (property.is_Abrupt())
                        return builtins::promise::reject_abrupt(
                            context, capability, rstd::move(property.as_Abrupt().value), span);
                    if (property.as_Property().value.is_none() ||
                        !property.as_Property().value->enumerable)
                        continue;
                    auto value = rstd_try(context.get(object.value(), key, span));
                    if (value.abrupt())
                        return builtins::promise::reject_abrupt(context, capability,
                                                                rstd::move(value), span);
                    if (!value.value()->is_String())
                        return builtins::promise::reject_abrupt(
                            context, capability,
                            type_error("dynamic import attribute must be a string"_str), span);
                    import_attributes.push(ModuleAttribute{
                        JsString(key.string()), JsString(value.value()->as_String().value)});
                }
            }
        }
        for (const auto &attribute : import_attributes) {
            bool supported = false;
            for (const auto &key : supported_import_attributes_)
                supported |= key == attribute.key;
            if (!supported)
                return builtins::promise::reject_abrupt(
                    context, capability,
                    type_error("dynamic import attribute is not supported"_str), span);
        }
        for (usize i{1}; i < import_attributes.len(); ++i)
            for (usize j{i};
                 j > usize() && import_attributes[j].key < import_attributes[j - usize(1)].key; --j)
                rstd::swap(import_attributes[j], import_attributes[j - usize(1)]);
        if (!phase_import_hook_ &&
            (phase != ImportPhase::Evaluation || (!import_hook_ && !async_import_hook_)))
            return builtins::promise::reject_abrupt(
                context, capability, type_error("dynamic module loading is not configured"_str),
                span);
        QueuedJob job{
            None<PromiseJob>(),
            Some(QueuedJob::Import{rstd::move(referrer), converted.value()->as_String().value,
                                   rstd::move(import_attributes), capability, phase}),
            rstd::move(roots),
            Some(realm().identity()),
            realm().identity(),
            active_script_or_module()};
        if (async_import_hook_) {
            auto task = rstd_try(allocate_host_task());
            auto &request = *job.imported;
            auto started = async_import_hook_(*this, import_state_, task, request.referrer,
                                              request.specifier, request.attributes.as_slice());
            if (!started) {
                auto error = started.unwrap_err();
                if (error.kind == DiagnosticKind::ResourceLimit)
                    return Err(rstd::move(error));
                auto exception = import_error(error);
                return builtins::promise::reject_abrupt(
                    context, capability, Completion::throw_(exception.value()), span);
            }
            pending_imports_.push(PendingImport{task, rstd::move(job)});
        } else {
            enqueue_job(rstd::move(job));
        }
        return Ok(Completion::normal(capability.promise));
    }
    auto load_import(QueuedJob::Import &request) -> Result<ImportResult, Diagnostic> {
        if (request.result)
            return rstd::move(**request.result);
        if (phase_import_hook_)
            return phase_import_hook_(*this, import_state_, request.referrer, request.specifier,
                                      request.attributes.as_slice(), request.phase);
        if (import_hook_)
            return import_hook_(*this, import_state_, request.referrer, request.specifier,
                                request.attributes.as_slice());
        return Err(Diagnostic{
            DiagnosticKind::HostError, {}, "dynamic module loading is not configured"_str});
    }
    auto import_meta(Span span) -> Result<Completion, Diagnostic> {
        auto metadata = heap_.module_import_meta(context_->lexical().value());
        if (metadata.is_err())
            return Err(Diagnostic{DiagnosticKind::HostError, span,
                                  "import.meta requires a module environment"_str});
        return Ok(Completion::normal(metadata.unwrap().value()));
    }
    auto binary(Punctuator op, Value left, Value right, Span span)
        -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return operators::binary(context, op, rstd::move(left), rstd::move(right), span);
    }

    auto make_builtin(NativeFunction function, ref<str> name, unsigned length,
                      NativeClosure closure = NativeClosure::Empty()) -> Root {
        return realm().make_builtin(function, name, length, rstd::move(closure));
    }
    struct ClosureScope {
        RealmRecord &owner;
        const PrivateEnvironment &private_environment;
        Option<ScriptOrModule> script_or_module;
        Rc<ScriptBytecode> bytecode;
    };
    auto make_function_expression(Value *destination, Rc<ScriptBytecode> table, FunctionId function,
                                  const Option<JsString> &name) -> Option<Root> {
        const bool inferred = name.is_some() && table->script().function(function).name.is_none();
        ClosureScope scope{realm(), context_->private_environment(), active_script_or_module(),
                           rstd::move(table)};
        return make_function(rstd::move(scope), destination, function, context_->lexical().value(),
                             inferred ? Some(JsString(*name)) : None(), !inferred);
    }
    auto make_function(const Script &script, FunctionId function, EnvironmentId capture,
                       Option<JsString> inferred_name = None(), bool named_expression = false,
                       Option<ObjectId> home_object = None(),
                       ConstructorKind constructor_kind = ConstructorKind::Base,
                       Option<Span> class_source = None(),
                       Option<JsString> field_initializer_name = None()) -> Root {
        ClosureScope scope{realm(), context_->private_environment(), active_script_or_module(),
                           script_bytecode(script)};
        return make_function(rstd::move(scope), nullptr, function, capture,
                             rstd::move(inferred_name), named_expression, home_object,
                             constructor_kind, class_source, rstd::move(field_initializer_name))
            .unwrap();
    }
    auto make_function(ClosureScope scope, Value *destination, FunctionId function,
                       EnvironmentId capture, Option<JsString> inferred_name = None(),
                       bool named_expression = false, Option<ObjectId> home_object = None(),
                       ConstructorKind constructor_kind = ConstructorKind::Base,
                       Option<Span> class_source = None(),
                       Option<JsString> field_initializer_name = None()) -> Option<Root> {
        const auto &script = scope.bytecode->script();
        const auto &info = script.function(function);
        bool async_generator = info.kind == FunctionKind::AsyncGenerator ||
                               info.kind == FunctionKind::AsyncGeneratorMethod;
        bool generator = async_generator || info.kind == FunctionKind::Generator ||
                         info.kind == FunctionKind::GeneratorMethod;
        Option<EnvironmentRoot> self;
        if (named_expression && info.name.is_some()) {
            self = Some(heap_.make_environment(Some(capture)).unwrap());
            capture = self->value();
            heap_.create_binding(capture, JsString(*info.name), false, false).unwrap();
        }
        JsString name = info.name.is_some()       ? *info.name
                        : inferred_name.is_some() ? rstd::move(*inferred_name)
                                                  : JsString{};
        usize length;
        for (const auto &parameter : info.parameters) {
            if (parameter.initializer.is_some() || parameter.rest)
                break;
            ++length;
        }
        FunctionCode code{
            script,
            function,
            capture,
            info.kind == FunctionKind::Ordinary || info.kind == FunctionKind::ClassConstructor ||
                info.kind == FunctionKind::DefaultClassConstructor,
            home_object,
            constructor_kind,
            class_source,
            field_initializer_name.is_some() ? rstd::move(*field_initializer_name) : JsString{},
            scope.private_environment,
            Some(scope.owner.identity()),
            rstd::move(scope.script_or_module),
            rstd::move(scope.bytecode)};
        auto prototype_id =
            id(async_generator ? scope.owner.async_generator_function_prototype()
               : generator     ? scope.owner.generator_function_prototype()
               : (info.kind == FunctionKind::Async || info.kind == FunctionKind::AsyncMethod ||
                  info.kind == FunctionKind::AsyncArrow)
                   ? scope.owner.async_function_prototype()
                   : scope.owner.function_prototype());
        if (destination && self.is_none() && !generator && info.kind != FunctionKind::Ordinary) {
            heap_
                .make_script_function_into(*destination, rstd::move(code), prototype_id,
                                           rstd::move(name), length)
                .unwrap();
            return None();
        }
        auto root =
            heap_.make_script_function(rstd::move(code), prototype_id, rstd::move(name), length)
                .unwrap();
        if (info.kind == FunctionKind::Ordinary && !info.strict) {
            (void)heap_
                .define_accessor_property(id(root), {string("caller"_str),
                                                     scope.owner.legacy_caller().value(), Value{},
                                                     false, false})
                .unwrap();
            (void)heap_
                .define_accessor_property(id(root), {string("arguments"_str),
                                                     scope.owner.legacy_arguments().value(),
                                                     Value{}, false, false})
                .unwrap();
        }
        if (info.kind == FunctionKind::Ordinary || generator) {
            auto prototype =
                heap_
                    .make_object(Some(id(async_generator ? scope.owner.async_generator_prototype()
                                         : generator     ? scope.owner.generator_prototype()
                                                         : scope.owner.object_prototype())))
                    .unwrap();
            if (!generator)
                (void)heap_
                    .define_data_property(
                        id(prototype), {string("constructor"_str), root.value(), true, false, true})
                    .unwrap();
            (void)heap_
                .define_data_property(
                    id(root), {function_prototype_key_, prototype.value(), true, false, false})
                .unwrap();
        }
        if (self.is_some())
            heap_.initialize_binding(capture, *info.name, root.value()).unwrap();
        if (!destination)
            return Some(rstd::move(root));
        *destination = root.value();
        return None();
    }
    auto make_method(const Script &script, FunctionId function, ObjectId object, JsString name)
        -> Root {
        auto kind = script.function(function).kind;
        if (kind == FunctionKind::Getter)
            name = string("get "_str).concat(name);
        else if (kind == FunctionKind::Setter)
            name = string("set "_str).concat(name);
        return make_function(script, function, context_->lexical().value(), Some(rstd::move(name)),
                             false, Some(object));
    }
    auto define_method(const Script &script, FunctionId function, ObjectId object,
                       const PropertyKey &key, bool enumerable) -> Completion {
        auto kind = script.function(function).kind;
        auto method = make_method(script, function, object, key.function_name());
        PropertyDescriptor descriptor;
        descriptor.enumerable = Some(enumerable);
        descriptor.configurable = Some(true);
        if (kind == FunctionKind::Getter)
            descriptor.getter = Some(method.value());
        else if (kind == FunctionKind::Setter)
            descriptor.setter = Some(method.value());
        else {
            descriptor.value = Some(method.value());
            descriptor.writable = Some(true);
        }
        if (!heap_.define_own_property(object, key, descriptor).unwrap())
            return type_error("cannot define method"_str);
        return Completion::normal();
    }
    auto add_private(ObjectId object, PrivateElement element) -> Completion {
        // Proxies have no [[Extensible]] slot. Private fields must not invoke proxy traps.
        auto extensible = heap_.extensible(object);
        if (extensible && !*extensible)
            return type_error("cannot add a private element to a non-extensible object"_str);
        auto result = heap_.private_add(object, rstd::move(element));
        if (result.is_err()) {
            rstd_assert(result.unwrap_err() == HeapError::DuplicatePrivateElement);
            return type_error("private element already exists"_str);
        }
        return Completion::normal();
    }
    auto run_initializers(slice<Value> initializers, Value receiver, Span span)
        -> Result<Completion, Diagnostic> {
        for (const auto &function : initializers) {
            auto result = rstd_try(invoke(function, receiver, {}, span));
            if (result.abrupt())
                return Ok(rstd::move(result));
        }
        return Ok(Completion::normal());
    }
    auto apply_decorators(slice<Decorator> decorators, ref<str> kind, Value name, bool is_static,
                          const Option<ClassFieldName> &key, Decoration &target, Span span)
        -> Result<Completion, Diagnostic> {
        auto define = [&](const Root &object, ref<str> property, Value value) {
            (void)heap_
                .define_data_property(id(object),
                                      {string(property), rstd::move(value), true, true, true})
                .unwrap();
        };
        auto callable = [&](const Value &fn) { return heap_.is_callable(fn).unwrap(); };
        for (auto i = decorators.len(); i != usize();) {
            const auto &decorator = decorators[--i];
            auto context = make_object_literal();
            define(context, "kind"_str, Value::String(string(kind)));
            define(context, "name"_str, name);
            if (key) {
                define(context, "static"_str, Value::Boolean(is_static));
                define(context, "private"_str, Value::Boolean(key->is_Private()));
                auto access = make_object_literal();
                auto add = [&](ref<str> label, ClassAccess operation, unsigned arity) {
                    auto fn = make_builtin(NativeFunction::Closure, label, arity,
                                           NativeClosure::ClassMember(*key, operation));
                    define(access, label, fn.value());
                };
                add("has"_str, ClassAccess::Has, 1);
                if (kind != "setter"_str)
                    add("get"_str, ClassAccess::Get, 1);
                if (kind != "getter"_str && kind != "method"_str)
                    add("set"_str, ClassAccess::Set, 2);
                define(context, "access"_str, access.value());
            }
            auto list = make_rc<DecoratorInitializers>();
            auto add = make_builtin(NativeFunction::Closure, "addInitializer"_str, 1,
                                    NativeClosure::AddInitializer(list));
            define(context, "addInitializer"_str, add.value());
            auto input = target.value;
            if (kind == "accessor"_str) {
                auto pair = make_object_literal();
                define(pair, "get"_str, target.value);
                define(pair, "set"_str, target.setter);
                input = pair.value();
            }
            Value arguments[] = {input, context.value()};
            auto result = invoke(decorator.function, decorator.receiver,
                                 slice<Value>::from_array(arguments), span);
            list.get()->closed = true;
            auto completion = rstd_try(rstd::move(result));
            if (completion.abrupt())
                return Ok(rstd::move(completion));
            for (auto &fn : list.get()->items)
                target.extra.push(rstd::move(fn));
            list.get()->items = {};
            auto value = *completion.value();
            if (value.is_Undefined())
                continue;
            if (kind == "accessor"_str) {
                if (!value.is_Object())
                    return Ok(type_error("accessor decorator must return an object"_str));
                auto root = heap_.root(value).unwrap();
                constexpr ref<str> keys[] = {"get"_str, "set"_str, "init"_str};
                for (auto k : keys) {
                    auto member = rstd_try(
                        get_reference(Reference::property(value, Value::String(string(k))), span));
                    if (member.abrupt())
                        return Ok(rstd::move(member));
                    auto fn = *member.value();
                    if (fn.is_Undefined())
                        continue;
                    if (!callable(fn))
                        return Ok(type_error("invalid decorated accessor"_str));
                    if (k == "get"_str)
                        target.value = fn;
                    else if (k == "set"_str)
                        target.setter = fn;
                    else
                        target.initializers.push(rstd::move(fn));
                }
            } else if (!callable(value))
                return Ok(type_error("decorator must return a function or undefined"_str));
            else if (kind == "field"_str)
                target.initializers.push(rstd::move(value));
            else
                target.value = rstd::move(value);
        }
        return Ok(Completion::normal());
    }
    auto define_field(Value receiver, const ClassFieldDefinition &field, Span span)
        -> Result<Completion, Diagnostic> {
        auto receiver_root = heap_.root(receiver).unwrap();
        Value value;
        if (field.initializer.is_some()) {
            auto function_root = heap_.root(*field.initializer).unwrap();
            auto result = rstd_try(invoke(*field.initializer, receiver, {}, span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            value = *result.value();
        }
        for (auto i = field.transforms.len(); i != usize();) {
            auto result = rstd_try(invoke(field.transforms[--i], receiver,
                                          slice<Value>::from_raw_parts(&value, usize(1)), span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            value = *result.value();
        }
        auto value_root = heap_.root(value).unwrap();
        if (field.name.is_Private()) {
            auto added = add_private(receiver.as_Object().id,
                                     PrivateElement{field.name.as_Private().name,
                                                    PrivateElementData::Field(rstd::move(value))});
            if (added.abrupt())
                return Ok(rstd::move(added));
            return run_initializers(field.extra.as_slice(), receiver, span);
        }
        PropertyDescriptor descriptor;
        descriptor.value = Some(Value(value));
        descriptor.writable = Some(true);
        descriptor.enumerable = Some(true);
        descriptor.configurable = Some(true);
        auto result = rstd_try(
            define_property(receiver.as_Object().id, field.name.as_Public().key, descriptor, span));
        if (result.abrupt())
            return Ok(rstd::move(result));
        if (!result.value()->as_Boolean().value)
            return Ok(type_error("cannot define class field"_str));
        return run_initializers(field.extra.as_slice(), receiver, span);
    }
    auto initialize_instance_elements(Value receiver, ObjectId constructor, Span span)
        -> Result<Completion, Diagnostic> {
        auto receiver_root = heap_.root(receiver).unwrap();
        auto constructor_root = heap_.root(Value::Object(constructor)).unwrap();
        auto elements = heap_.instance_elements(constructor).unwrap();
        if (elements.is_some()) {
            for (const auto &method : elements->private_methods()) {
                rstd_try(tick(span));
                auto result = add_private(receiver.as_Object().id, PrivateElement(method));
                if (result.abrupt())
                    return Ok(rstd::move(result));
            }
            if (!elements->initializers().is_empty()) {
                auto result = rstd_try(run_initializers(elements->initializers(), receiver, span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
            }
            for (const auto &field : elements->fields()) {
                rstd_try(tick(span));
                auto result = rstd_try(define_field(receiver, field, span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
            }
        }
        return Ok(Completion::normal(receiver));
    }
    auto make_dynamic_function(JsString parameters, JsString body, Value target, Span span,
                               DynamicFunctionKind kind) -> Result<Completion, Diagnostic> {
        auto parsed = parse_dynamic_function(rstd::move(parameters), rstd::move(body), {}, kind);
        if (parsed.is_err()) {
            auto error = parsed.unwrap_err();
            if (error.kind != DiagnosticKind::SyntaxError)
                return Err(rstd::move(error));
            return Ok(binding_error({BindingFailureKind::SyntaxError, JsString{}, error.message}));
        }
        auto function = parsed.unwrap();
        OperationContext operations{*this};
        auto prototype = rstd_try(builtins::prototype_from_constructor(
            operations, target,
            kind == DynamicFunctionKind::AsyncGenerator
                ? builtins::PrototypeIntrinsic::AsyncGeneratorFunction
            : kind == DynamicFunctionKind::Async ? builtins::PrototypeIntrinsic::AsyncFunction
            : kind == DynamicFunctionKind::Generator
                ? builtins::PrototypeIntrinsic::GeneratorFunction
                : builtins::PrototypeIntrinsic::Function,
            span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        auto proto = prototype.value()->as_Object().id;
        ContextGuard restore(*this);
        context_->set_private_environment(PrivateEnvironment{});
        auto result =
            make_function(function.script, function.function, realm().environment().lexical());
        (void)heap_.set_prototype(id(result), Some(proto)).unwrap();
        return Ok(Completion::normal(result.value()));
    }
    static auto bound_arguments(const BoundFunctionCode &code, slice<Value> arguments)
        -> Vec<Value> {
        Vec<Value> combined;
        for (const auto &value : code.arguments())
            combined.push(Value(value));
        for (const auto &value : arguments)
            combined.push(Value(value));
        return combined;
    }
    static auto copy_arguments(slice<Value> arguments) -> Vec<Value> {
        auto owned = Vec<Value>::with_capacity(arguments.len());
        for (const auto &argument : arguments)
            owned.push(Value(argument));
        return owned;
    }
    auto evaluate_named(const Script &script, ExpressionId expression, const JsString &name)
        -> Result<Completion, Diagnostic> {
        auto result = rstd_try(
            drive_expressions(ExpressionExecution(script, expression, context_->snapshot(),
                                                  ExpressionMode::Value, Some(JsString(name)))));
        return get_operand(result, script.expression(expression).span);
    }
    auto instantiate_functions(const Script &script, const ScopeInfo &scope,
                               EnvironmentId variable_environment, bool global = false,
                               bool eval = false, bool module = false)
        -> Result<rstd::empty, BindingFailure> {
        for (usize i{}; i < scope.functions.len(); ++i) {
            const auto &declaration = scope.functions[i];
            bool last = true;
            for (usize j = i + usize(1); j < scope.functions.len(); ++j)
                if (scope.functions[j].name == declaration.name)
                    last = false;
            if (!last)
                continue;
            auto function = make_function(script, declaration.function, context_->lexical().value(),
                                          declaration.default_export ? Some(string("default"_str))
                                                                     : None<JsString>());
            if (eval) {
                auto bound = realm().environment().bind_eval_function(
                    global ? None<EnvironmentId>() : Some(variable_environment), declaration.name,
                    function.value());
                if (bound.is_err())
                    return Err(bound.unwrap_err());
            } else if (global)
                realm().environment().bind_function(declaration.name, function.value());
            else if (scope.var_scope && !module)
                heap_.set_binding(variable_environment, declaration.name, function.value(), false)
                    .unwrap();
            else
                heap_.initialize_binding(variable_environment, declaration.name, function.value())
                    .unwrap();
        }
        return Ok(rstd::empty{});
    }
    void activate_module(EnvironmentId environment, RealmId identity) {
        rstd_assert(owns_realm(identity));
        set_current_realm(identity);
        context_->set_lexical(heap_.root(environment).unwrap()).unwrap();
        context_->set_variable(Some(heap_.root(environment).unwrap())).unwrap();
        context_->set_private_environment(PrivateEnvironment{});
        context_->set_strict(true);
        context_->set_generator_kind(GeneratorKind::None);
    }
    auto perform_eval(Value value, bool direct, Span span, bool *parse_failed = nullptr)
        -> Result<Completion, Diagnostic> {
        rstd_try(tick(span));
        DepthGuard depth(*this);
        if (!value.is_String())
            return Ok(Completion::normal(rstd::move(value)));
        auto input = heap_.root(value).unwrap();
        bool strict_caller = direct && context_->strict();
        auto bindings = heap_.function_bindings(context_->lexical().value()).unwrap();
        bool in_function = direct && bindings.is_some();
        bool super_property = in_function && bindings->home_object.is_some();
        bool super_call = in_function && bindings->super_call_allowed;
        bool arguments_allowed = true;
        if (in_function && bindings->function_object.is_some()) {
            auto function = heap_.callable(*bindings->function_object).unwrap().unwrap();
            if (function.is_ECMAScript())
                arguments_allowed =
                    function.as_ECMAScript()
                        .code.script.function(function.as_ECMAScript().code.function)
                        .kind != FunctionKind::FieldInitializer;
        }
        auto private_names =
            direct ? context_->private_environment().visible_identifiers() : Vec<JsString>{};
        auto parsed = parse_eval(Source(value.as_String().value, rstd::format("<eval>")),
                                 {strict_caller, in_function, super_property, super_call,
                                  arguments_allowed, private_names.as_slice()});
        if (parsed.is_err()) {
            auto error = parsed.unwrap_err();
            if (error.kind != DiagnosticKind::SyntaxError)
                return Err(rstd::move(error));
            if (parse_failed)
                *parse_failed = true;
            return Ok(binding_error({BindingFailureKind::SyntaxError, JsString{}, error.message}));
        }
        auto script = parsed.unwrap();
        ContextGuard restore(*this);
        context_
            ->set_lexical(heap_
                              .make_environment(Some(direct ? context_->lexical().value()
                                                            : realm().environment().lexical()))
                              .unwrap())
            .unwrap();
        if (!direct) {
            context_->set_variable(None()).unwrap();
            context_->set_private_environment(PrivateEnvironment{});
        }
        context_->set_strict(script.strict());
        context_->set_generator_kind(GeneratorKind::None);
        if (context_->strict())
            context_->set_variable(Some(EnvironmentRoot(context_->lexical()))).unwrap();
        auto variable = context_->variable().is_some() ? Some(context_->variable()->value())
                                                       : None<EnvironmentId>();
        auto declarations = realm().environment().instantiate_eval(
            script.global_scope(), context_->lexical().value(), variable, context_->strict());
        if (declarations.is_err())
            return Ok(binding_error(declarations.unwrap_err()));
        auto functions =
            instantiate_functions(script, script.global_scope(),
                                  variable.is_some() ? *variable : realm().environment().lexical(),
                                  variable.is_none(), true);
        if (functions.is_err())
            return Ok(binding_error(functions.unwrap_err()));
        realm().environment().instantiate_eval_variables(script.global_scope(), variable);
        auto result = rstd_try(evaluate_script_body(script, true));
        return Ok(rstd::move(result).update_empty(Value{}));
    }
    struct HostAdapter {
        Runtime &runtime;
        Span span;
        Vec<Root> roots;
        Option<Diagnostic> failure;
        auto fail(ref<str> message) -> Diagnostic {
            Diagnostic error{DiagnosticKind::HostError, span, message};
            failure = Some(Diagnostic(error));
            return error;
        }
        auto tick() -> Result<rstd::empty, Diagnostic> {
            if (failure.is_some())
                return Err(Diagnostic(*failure));
            auto result = runtime.tick(span);
            if (result.is_err()) {
                auto error = result.unwrap_err();
                failure = Some(Diagnostic(error));
                return Err(rstd::move(error));
            }
            return Ok(rstd::empty{});
        }
        auto retain(Value value) -> Result<rstd::empty, Diagnostic> {
            if (failure.is_some())
                return Err(Diagnostic(*failure));
            auto root = runtime.heap_.root_if_traced(value);
            if (root.is_err())
                return Err(fail("host supplied an invalid value handle"_str));
            if (root->is_some())
                roots.push(root.unwrap().unwrap());
            return Ok(rstd::empty{});
        }
        auto completed(Result<Completion, Diagnostic> result) -> Result<Completion, Diagnostic> {
            if (failure.is_some())
                return Err(Diagnostic(*failure));
            if (result.is_err()) {
                auto error = result.unwrap_err();
                failure = Some(Diagnostic(error));
                return Err(rstd::move(error));
            }
            auto completion = result.unwrap();
            if (completion.kind() != CompletionKind::Normal &&
                completion.kind() != CompletionKind::Throw)
                return Err(fail("host function returned an invalid completion kind"_str));
            completion = rstd::move(completion).update_empty(Value{});
            rstd_try(retain(*completion.value()));
            return Ok(rstd::move(completion));
        }
        auto get(Value object, PropertyKey key) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(object));
            OperationContext context{runtime};
            return completed(context.get(object, rstd::move(key), span));
        }
        auto call(Value function, Value receiver, slice<Value> arguments)
            -> Result<Completion, Diagnostic> {
            rstd_try(retain(function));
            rstd_try(retain(receiver));
            for (const auto &value : arguments)
                rstd_try(retain(value));
            auto owned = copy_arguments(arguments);
            return completed(runtime.invoke(function, receiver, owned.as_slice(), span));
        }
        auto construct(Value function, Value new_target, slice<Value> arguments)
            -> Result<Completion, Diagnostic> {
            rstd_try(retain(function));
            rstd_try(retain(new_target));
            for (const auto &value : arguments)
                rstd_try(retain(value));
            return completed(runtime.invoke_constructor(function, new_target, arguments, span));
        }
        auto to_string(Value value) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(value));
            OperationContext context{runtime};
            return completed(coercion::to_string(context, value, span));
        }
        auto to_number(Value value) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(value));
            return completed(runtime.to_number(value, span));
        }
        auto to_numeric(Value value) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(value));
            return completed(runtime.to_numeric(value, span));
        }
        auto make_object() -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            auto object = runtime.make_object_literal();
            return completed(Ok(Completion::normal(object.value())));
        }
        auto make_array() -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            auto array = runtime.make_array_literal();
            return completed(Ok(Completion::normal(array.value())));
        }
        auto is_array(Value value) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(value));
            OperationContext context{runtime};
            return completed(context.is_array(value, span));
        }
        auto object_keys(Value value) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(value));
            OperationContext context{runtime};
            return completed(
                builtins::object::enumerate(context, NativeFunction::ObjectKeys, value, span));
        }
        auto define(Value object, PropertyKey key, const PropertyDescriptor &descriptor)
            -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(object));
            if (!object.is_Object())
                return completed(Ok(type_error("property target is not an object"_str)));
            if (descriptor.value.is_some())
                rstd_try(retain(*descriptor.value));
            if (descriptor.getter.is_some())
                rstd_try(retain(*descriptor.getter));
            if (descriptor.setter.is_some())
                rstd_try(retain(*descriptor.setter));
            if (descriptor.is_data() && descriptor.is_accessor())
                return completed(Ok(type_error("invalid property descriptor"_str)));
            if ((descriptor.getter.is_some() && !descriptor.getter->is_Undefined() &&
                 !runtime.heap_.is_callable(*descriptor.getter).unwrap()) ||
                (descriptor.setter.is_some() && !descriptor.setter->is_Undefined() &&
                 !runtime.heap_.is_callable(*descriptor.setter).unwrap()))
                return completed(Ok(type_error("accessor is not callable"_str)));
            return completed(runtime.define_property(object.as_Object().id, key, descriptor, span));
        }
        auto detach_array_buffer(Value buffer, Value key) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(buffer));
            rstd_try(retain(key));
            if (!buffer.is_Object() ||
                runtime.heap_.array_buffer_snapshot(buffer.as_Object().id).unwrap().is_none())
                return completed(Ok(type_error("detach requires an ArrayBuffer"_str)));
            if (!key.is_Undefined())
                return completed(Ok(type_error("ArrayBuffer detach key does not match"_str)));
            (void)runtime.heap_.detach_array_buffer(buffer.as_Object().id).unwrap();
            return completed(Ok(Completion::normal(Value{})));
        }
        auto shared_array_buffer(Value buffer)
            -> Result<Option<SharedArrayBufferData>, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(buffer));
            if (!buffer.is_Object())
                return Ok(None<SharedArrayBufferData>());
            return Ok(runtime.heap_.shared_array_buffer_data(buffer.as_Object().id).unwrap());
        }
        auto import_shared_array_buffer(SharedArrayBufferData data)
            -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            auto buffer =
                runtime.heap_
                    .make_shared_array_buffer(
                        rstd::move(data), Some(id(runtime.realm().shared_array_buffer_prototype())))
                    .unwrap();
            return completed(Ok(Completion::normal(buffer.value())));
        }
        auto start_task(Value resolve, Value reject) -> Result<HostTaskId, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(resolve));
            rstd_try(retain(reject));
            return runtime.start_host_task(resolve, reject);
        }
        auto copy_bytes(Value value, usize maximum) -> Result<Option<Vec<u8>>, Diagnostic> {
            rstd_try(tick());
            rstd_try(retain(value));
            if (!value.is_Object())
                return Ok(None<Vec<u8>>());
            auto bytes = runtime.heap_.copy_bytes(value.as_Object().id, maximum);
            if (bytes.is_err()) {
                auto limited = bytes.unwrap_err() == HeapError::ByteLimit;
                return Err(Diagnostic{
                    limited ? DiagnosticKind::ResourceLimit : DiagnosticKind::HostError, span,
                    limited ? "host byte limit exceeded"_str : "invalid host byte view"_str});
            }
            return Ok(bytes.unwrap());
        }
        auto make_bytes(slice<u8> bytes) -> Result<Completion, Diagnostic> {
            rstd_try(tick());
            auto buffer = runtime.make_host_bytes(bytes);
            if (buffer.is_err())
                return Err(fail("host byte allocation failed"_str));
            return completed(Ok(Completion::normal(buffer.unwrap().value())));
        }
        void collect() { runtime.heap_.collect(); }
        auto type_error(ref<str> message) -> Completion {
            auto result = runtime.type_error(message);
            roots.push(runtime.heap_.root(*result.value()).unwrap());
            return result;
        }
    };
    struct PrimitiveNativeContext {
        Runtime &runtime;
        RealmId realm;
        Value &destination;

        auto tick(Span span) -> Result<rstd::empty, Diagnostic> { return runtime.tick(span); }
        auto uri_error(ref<str> message) -> bool {
            NativeContextGuard restore(runtime, realm);
            destination = runtime.uri_error(message).take_value();
            return true;
        }
    };
    inline auto try_charge_bytecode_call(RealmId realm, rstd::uint64_t instructions = 0) -> bool {
        return owns_realm(realm) && try_charge_steps(1, instructions);
    }
    inline auto check_bytecode_call(RealmId realm, Span span) -> Result<rstd::empty, Diagnostic> {
        if (try_charge_bytecode_call(realm))
            return Ok(rstd::empty{});
        return check_bytecode_call_slow(realm, span);
    }
    auto check_bytecode_call_slow(RealmId realm, Span span) -> Result<rstd::empty, Diagnostic> {
        rstd_try(tick(span));
        if (!owns_realm(realm)) [[unlikely]]
            return Err(Diagnostic{DiagnosticKind::HostError, span,
                                  "function Realm does not belong to this Runtime"_str});
        return Ok(rstd::empty{});
    }
    static auto finish_bytecode_call(Value &destination, Completion &&result) -> bool {
        const bool thrown = result.kind() == CompletionKind::Throw;
        rstd_assert(thrown || result.kind() == CompletionKind::Return || !result.abrupt());
        destination = result.value().is_some() ? rstd::move(result).take_value() : Value{};
        return thrown;
    }
    auto call_bytecode_fallback(Value &callee, const Value &receiver, slice<Value> arguments,
                                Span span, CallTarget *target = nullptr)
        -> Result<bool, Diagnostic> {
        auto result = rstd_try(invoke(callee, receiver, arguments, span, {}, target));
        return Ok(finish_bytecode_call(callee, rstd::move(result)));
    }
    struct BinaryInputs {
        const Value *values[2];
        auto len() const -> usize { return usize(2); }
        auto operator[](usize index) const -> const Value & {
            return *values[index.to_primitive()];
        }
    };
    template <class Inputs = slice<Value>> struct DirectReturn {
        Runtime &runtime;
        Value &callee;
        Inputs arguments;
        OrdinaryLink &link;
        unsigned skipped{};

        auto return_field(const Value &base, usize field, rstd::uint64_t instructions,
                          rstd::uint64_t extra) -> bool {
            return base.is_Object() && runtime.heap_.read_named_or_own_data(
                                           base.as_Object().id, link.sites.get()->field(field),
                                           [&](const Value &value, rstd::uint64_t steps) {
                                               if (steps >= ~rstd::uint64_t(0) - extra ||
                                                   !charge_return(extra + 1 + steps, instructions))
                                                   return false;
                                               callee = value;
                                               return true;
                                           });
        }
        auto borrow_return_field(const Value &base, usize field, rstd::uint64_t &steps) const
            -> const Value * {
            if (!base.is_Object())
                return nullptr;
            const auto property = runtime.heap_.borrow_named_or_own_data(
                base.as_Object().id, link.sites.get()->field(field));
            if (property.steps >= ~rstd::uint64_t(0) - steps)
                return nullptr;
            steps += 1 + property.steps;
            return property.value;
        }
        [[gnu::always_inline]] auto charge_return(rstd::uint64_t steps,
                                                  rstd::uint64_t instructions) const -> bool {
            // No re-entry until the result is stored. Check both the call and body depth.
            const auto limit = runtime.options_.max_depth;
            return runtime.depth_ < limit && limit - runtime.depth_ > 1 &&
                   runtime.owns_realm(link.realm) && instructions <= ~rstd::uint64_t(0) - skipped &&
                   runtime.try_charge_steps(steps, instructions + skipped);
        }
        auto update_before_return(usize index, unsigned flags, rstd::uint64_t steps,
                                  rstd::uint64_t instructions) -> bool {
            auto apply = [&](double &number, rstd::uint64_t lookup) {
                if (lookup > ~rstd::uint64_t(0) - steps ||
                    !charge_return(steps + lookup, instructions))
                    return false;
                bytecode::Code::update_binding_number(number, flags);
                return true;
            };
            return link.environment->try_update_in_scope(link.scope,
                                                         link.sites.get()->binding(index), apply);
        }
        auto return_call(const Value &target, const Value &receiver, const Value &input,
                         rstd::uint64_t count, rstd::uint64_t steps) -> bool {
            const auto depth = runtime.frame_stack_.count;
            const auto limit = runtime.options_.max_depth;
            if (depth >= frame_buffer_limit || runtime.depth_ >= limit ||
                limit - runtime.depth_ <= 2 ||
                !runtime.context_->shares_call_scope(link.call_scope) ||
                !runtime.owns_realm(link.realm) || runtime.heap_.collection_due() ||
                count > u32::MAX.to_primitive() - skipped)
                return false;
            CallCursor calls(runtime.frame_stack_.links[depth]);
            auto *inner = calls.lookup(runtime, target, receiver);
            if (!inner)
                return false;
            // The leaf admits both calls together, before either one writes its result.
            DirectReturn<> leaf{runtime, callee, slice<Value>::from_raw_parts(&input, usize(1)),
                                *inner, skipped + unsigned(count)};
            if (!inner->call.body->try_forward_numeric_leaf(leaf, steps + 1))
                return false;
            ++runtime.bytecode_stats_.calls;
            return true;
        }
        inline void return_number_binary(Punctuator op, double left, double right) {
            callee.replace_Number(left);
            operators::apply_number_binary(op, callee, right);
        }
        auto deliver_binding() -> bool {
            if (!link.call.body->can_forward_binding() || link.call_scope ||
                runtime.heap_.collection_due() || !runtime.forward_linked_binding(*this))
                return false;
            ++runtime.bytecode_stats_.calls;
            return true;
        }
        [[gnu::always_inline]] auto deliver() -> bool {
            if (!link.call.body->try_forward_return(*this))
                return false;
            ++runtime.bytecode_stats_.calls;
            return true;
        }
    };
    struct ResultRead {
        const PropertyKey &key;
        bool &projected;
    };
    struct BytecodeCall {
        Runtime &runtime;
        Value &callee;
        const Value &receiver;
        slice<Value> arguments;
        Span span;
        Option<OrdinaryLink> &link;

        [[gnu::noinline]] auto primitive(NativeFunction function, const Option<RealmId> &created_in,
                                         const Option<NumericBuiltin> &numeric,
                                         ResultRead *read = nullptr) -> Result<bool, Diagnostic> {
            auto enter = [&] [[gnu::always_inline]] (auto &&operation) -> Result<bool, Diagnostic> {
                const auto realm = created_in.is_some() ? *created_in : runtime.realm_id();
                rstd_try(runtime.check_bytecode_call(realm, span));
                DepthGuard depth(runtime);
                PrimitiveNativeContext context{runtime, realm, callee};
                return operation(context);
            };
            if (receiver.is_Object() &&
                (function == NativeFunction::DateGetTime || function == NativeFunction::DateValueOf ||
                 function == NativeFunction::DateGetTimezoneOffset ||
                 (function == NativeFunction::DateSetTime && !arguments.is_empty() &&
                  arguments[usize()].is_Number()))) {
                auto id = receiver.as_Object().id;
                if (auto stored = runtime.heap_.date_value(id).unwrap()) {
                    return enter([&](PrimitiveNativeContext &) {
                        auto result = function == NativeFunction::DateSetTime
                                          ? builtins::date::set_time(runtime.heap_, id,
                                                                     arguments[usize()].as_Number().value)
                                          : builtins::date::timestamp_result(function, *stored);
                        callee.replace_Number(result);
                        return Ok(false);
                    });
                }
            }
            if ((function == NativeFunction::ArrayPush || function == NativeFunction::ArrayPop) &&
                runtime.depth_ + 1 < runtime.options_.max_depth &&
                runtime.owns_realm(created_in.is_some() ? *created_in : runtime.realm_id()) &&
                runtime.try_mutate_array(callee, function, receiver, arguments, 1))
                return Ok(false);
            if (numeric.is_none() && is_generator_method(function))
                return enter([&](PrimitiveNativeContext &context) -> Result<bool, Diagnostic> {
                    auto resume = [&]() -> Result<bool, Diagnostic> {
                        auto result = rstd_try(
                            runtime.invoke_generator_method(function, receiver, arguments, read));
                        const bool thrown = result.abrupt();
                        callee = rstd::move(result).take_value();
                        return Ok(thrown);
                    };
                    // The execution activation suspends the caller script before running JS.
                    if (context.realm == runtime.realm_id())
                        return resume();
                    NativeContextGuard restore(runtime, context.realm);
                    return resume();
                });
            // Keep the callee rooted in its operand slot until the operation finishes.
            auto fallback = [&] {
                auto owned = CallTarget::Native(function, created_in, numeric);
                return runtime.call_bytecode_fallback(callee, receiver, arguments, span, &owned);
            };
            return builtins::invoke_primitive_into(callee, function, receiver, arguments, span,
                                                   enter, fallback, [] { return false; });
        }
        [[gnu::always_inline]] auto native(NativeFunction function,
                                           const Option<RealmId> &created_in,
                                           const Option<NumericBuiltin> &numeric)
            -> Result<bool, Diagnostic> {
            if (numeric.is_some()) {
                if (auto call = numeric->match_numbers(arguments); call.is_some()) {
                    const auto realm = created_in.is_some() ? *created_in : runtime.realm_id();
                    rstd_try(runtime.check_bytecode_call(realm, span));
                    DepthGuard depth(runtime);
                    callee.replace_Number(call->invoke());
                    return Ok(false);
                }
            }
            return primitive(function, created_in, numeric);
        }
        auto resolved_function(const FunctionCode &code, const Heap::FunctionLink &target)
            -> Result<bool, Diagnostic> {
            return runtime.call_bytecode_function(code, *this, target);
        }
        auto other(CallTarget target) -> Result<bool, Diagnostic> {
            return runtime.call_bytecode_fallback(callee, receiver, arguments, span, &target);
        }
        auto invalid(HeapError) -> Result<bool, Diagnostic> {
            return runtime.call_bytecode_fallback(callee, receiver, arguments, span);
        }
    };
    struct PreparedFrame {
        const ScriptBytecode::PreparedCall &call;
        const BytecodeCall &window;
        const Heap::FunctionLink &target;
        Option<CallRequest> transfer{};
    };

    auto make_call_environment(const FunctionCode &code, const Value &callee, const Value &receiver,
                               Value new_target, bool lexical_this, bool derived)
        -> EnvironmentRoot {
        if (lexical_this)
            return heap_.make_environment(Some(EnvironmentId(code.environment))).unwrap();
        return heap_
            .make_function_environment(code.environment,
                                       {receiver, rstd::move(new_target), code.home_object,
                                        !derived, Some(ObjectId(callee.as_Object().id)), derived})
            .unwrap();
    }
    [[gnu::always_inline]] auto finish_prepared(PreparedFrame &frame,
                                                Result<Completion, Diagnostic> execution)
        -> Result<bool, Diagnostic> {
        if (execution.is_err()) [[unlikely]]
            return Err(execution.unwrap_err());
        if (frame.transfer.is_some() || !execution.as_ref().unwrap().abrupt())
            return Ok(false);
        return Ok(finish_bytecode_call(frame.window.callee, execution.unwrap()));
    }
    [[gnu::always_inline]] auto execute_prepared(PreparedFrame &frame,
                                                 const OrdinaryLink *link = nullptr)
        -> Result<bool, Diagnostic> {
        const auto &call = frame.call;
        const auto &window = frame.window;
        const bool global_this = !call.lexical_this && !call.strict &&
                                 (window.receiver.is_Null() || window.receiver.is_Undefined());
        const Value new_target;
        BytecodeBindings bindings{window.receiver, new_target, global_this};
        return finish_prepared(frame, run_bytecode(*call.body, window.arguments,
                                                   call.lexical_this ? nullptr : &bindings,
                                                   &frame.transfer, &window.callee, link));
    }
    auto generator_prototype(const Value &value, RealmId owner, bool asynchronous) -> ObjectId {
        if (value.is_Object())
            return value.as_Object().id;
        return id(asynchronous ? realm(owner).async_generator_prototype()
                               : realm(owner).generator_prototype());
    }
    auto try_create_stored_generator(const FunctionCode &code, RealmId target_realm,
                                     const PreparedFrame &frame) -> bool {
        const auto &window = frame.window;
        auto *value = heap_
                          .borrow_own_ordinary_data_value(window.callee.as_Object().id,
                                                          function_prototype_key_.string(),
                                                          generator_prototype_slot_)
                          .unwrap();
        if (!value || !try_charge_steps(1))
            return false;
        // No script or collection can run between the own data read and frame publication.
        auto prototype = generator_prototype(*value, target_realm, false);
        auto snapshot = [&] {
            return ExecutionContext{code.environment,
                                    None(),
                                    code.private_environment,
                                    frame.call.strict,
                                    GeneratorKind::Sync,
                                    code.script_or_module.is_some()
                                        ? Some(ScriptOrModule(*code.script_or_module))
                                        : None<ScriptOrModule>(),
                                    Some(target_realm)};
        };
        if (frame.call.body->parameter_count() > usize(1) && window.arguments.len() > usize(1)) {
            auto iterator = heap_.make_bytecode_generator(frame.call.body, snapshot(), prototype,
                                                          window.arguments);
            window.callee = iterator.unwrap().value();
            return true;
        }
        if (generator_link_.is_none() ||
            !heap_.matches_function(window.callee, generator_link_->target) ||
            generator_link_->entry->code.get() != frame.call.body.get() ||
            *generator_link_->entry->context.realm != target_realm) {
            auto entry = make_rc<GeneratorEntry>(GeneratorEntry{frame.call.body, snapshot()});
            generator_link_ = Some(GeneratorLink{frame.target, rstd::move(entry)});
        }
        window.callee =
            heap_.start_bytecode_generator(generator_link_->entry, prototype, window.arguments)
                .unwrap();
        return true;
    }
    template <class MakeIterator>
    auto create_generator(const Value &callee, Span span, bool asynchronous,
                          MakeIterator make_iterator) -> Result<Completion, Diagnostic> {
        auto result = rstd_try(get_value_property(callee, function_prototype_key_, callee, span));
        if (result.abrupt())
            return Ok(rstd::move(result).into_completion());
        auto prototype = rstd::move(result).take_value();
        auto proto = generator_prototype(prototype, realm_id(), asynchronous);
        auto iterator = make_iterator(proto);
        return Ok(Completion::normal(iterator.unwrap().value()));
    }
    auto execute_prepared_environment(const FunctionCode &code, RealmId target_realm,
                                      PreparedFrame &frame) -> Result<bool, Diagnostic> {
        const auto &window = frame.window;
        const auto &call = frame.call;
        rstd_try(validate_function_script(code));
        const bool global_this = !call.lexical_this && !call.strict &&
                                 (window.receiver.is_Null() || window.receiver.is_Undefined());
        const bool stored = call.body->stores_generator_parameters() &&
                            try_charge_simple_parameters(call.body->parameter_count());
        if (stored && try_create_stored_generator(code, target_realm, frame))
            return Ok(false);
        const auto &function = code.script.function(code.function);
        const auto *entry = call.body->capture_info();
        const bool can_capture = entry && heap_.can_allocate_capture();
        const bool direct =
            can_capture &&
            call.body->try_forward_capture(
                [&](usize bindings, rstd::uint64_t instructions, rstd::uint64_t extra) {
                    return try_charge_simple_parameters(entry->layout->parameters() + bindings,
                                                        instructions, extra);
                });
        auto capture = [&](CaptureLayout::Initialization init) {
            return heap_.allocate_capture(entry->layout, code, frame.target, window.receiver,
                                          window.arguments, call.lexical_this, init);
        };
        if (direct) {
            const auto environment =
                options_.compact_closures && entry->closed
                    ? heap_.allocate_closed_capture(entry->closed, code.environment,
                                                    window.arguments, call.body->constants())
                    : capture(call.body->capture_initialization());
            auto &owner = realm(target_realm);
            auto create = [&](Value &slot, FunctionId inner) {
                auto parent = code.script_or_module.is_some()
                                  ? Some(ScriptOrModule(*code.script_or_module))
                                  : active_script_or_module();
                ClosureScope scope{owner, code.private_environment, rstd::move(parent),
                                   code.bytecode};
                (void)make_function(rstd::move(scope), &slot, inner, environment, None(), true);
            };
            ++bytecode_stats_.calls;
            if (entry->array.is_empty()) {
                create(window.callee, entry->function);
            } else {
                // These creations cannot reenter JS or collect between allocation and publication.
                auto values = Vec<Value>::with_capacity(entry->array.len());
                for (auto inner : entry->array) {
                    values.push(Value{});
                    create(values[values.len() - usize(1)], inner);
                }
                heap_
                    .make_array_into(window.callee, id(owner.array_prototype()), rstd::move(values))
                    .unwrap();
            }
            return Ok(false);
        }
        const bool captured =
            can_capture && try_charge_simple_parameters(entry->layout->parameters());
        auto env = [&] {
            if (stored)
                return heap_.root(code.environment).unwrap();
            if (captured)
                return heap_.root_active(capture({}));
            return make_call_environment(code, window.callee,
                                         global_this ? realm(target_realm).global().value()
                                                     : window.receiver,
                                         Value{}, call.lexical_this, false);
        }();
        ContextGuard restore(
            *this, Some(RootedExecutionContext(rstd::move(env), Some(RealmId(target_realm)))));
        rstd_try(set_function_context(code, function));
        if (!stored)
            context_->set_variable(Some(EnvironmentRoot(context_->lexical()))).unwrap();
        if (!stored && !captured) {
            // Binding callbacks can relocate the callable. Keep its script alive independently.
            const Script script(code.script);
            auto initialized = rstd_try(
                initialize_function_bindings(script, function, window.callee, window.arguments));
            if (initialized.abrupt())
                return Ok(finish_bytecode_call(window.callee, rstd::move(initialized)));
        }
        if (call.body->suspension_mode() == bytecode::SuspensionMode::Yield) {
            auto iterator = rstd_try(
                create_generator(window.callee, window.span, false, [&](ObjectId prototype) {
                    return heap_.make_bytecode_generator(Rc<bytecode::Code>(call.body),
                                                         context_->snapshot(), prototype,
                                                         window.arguments);
                }));
            return Ok(finish_bytecode_call(window.callee, rstd::move(iterator)));
        }
        auto closure = call.body->forward_closure([&](rstd::uint64_t instructions) {
            return !(options_.compact_closures && entry && entry->closed) &&
                   !heap_.collection_due() && try_charge_steps(0, instructions);
        });
        if (closure.is_some()) {
            ++bytecode_stats_.calls;
            auto result = rstd_try(evaluate_leaf(call.body->script(), *closure, None()));
            window.callee = rstd::move(result).take_value();
            return Ok(false);
        }
        return finish_prepared(
            frame, run_bytecode(*call.body, {}, nullptr, &frame.transfer, &window.callee));
    }
    auto link_prepared_call(PreparedFrame &frame, RealmId target_realm,
                            rstd::uint64_t call_scope = 0) -> Result<bool, Diagnostic> {
        auto &link = frame.window.link;
        link = Some(OrdinaryLink{frame.target, frame.call, target_realm, options_.optimize_bytecode,
                                 call_scope});
        const auto &body = *frame.call.body;
        if (!body.binding_names().is_empty() || body.named_property_count() != usize()) {
            auto &owner = realm();
            link->environment = &owner.environment();
            link->start = context_->lexical().value();
            link->scope = link->environment->binding_scope(link->start);
            link->sites = owner.bytecode_links(body);
        }
        return execute_prepared(frame, &*link);
    }
    auto enter_prepared_context(const FunctionCode &code, RealmId target_realm,
                                PreparedFrame &frame) -> Result<bool, Diagnostic> {
        ContextGuard restore(*this,
                             Some(RootedExecutionContext(heap_.root(code.environment).unwrap(),
                                                         Some(RealmId(target_realm)))));
        rstd_try(set_function_context(code, code.script.function(code.function)));
        if (frame.call.body->can_forward_return())
            return link_prepared_call(frame, target_realm);
        return execute_prepared(frame);
    }
    auto forward_linked_binding(DirectReturn<> &call) -> bool {
        auto &link = call.link;
        if (link.captures.is_none())
            link.captures = Some(Box<OrdinaryLink::Captures>::make());
        auto &inputs = (**link.captures).inputs;
        rstd::uint64_t steps{};
        auto read = [&](const JsString &name, bool right) [[gnu::always_inline]] -> const Value * {
            auto &input = inputs[right];
            auto *value = heap_.read_capture(link.start, name, input, remaining_steps_ - steps);
            if (value)
                steps += input.steps;
            return value;
        };
        return link.call.body->try_forward_binding(
            call.arguments, call.callee, read, [&](rstd::uint64_t instructions) {
                return call.charge_return(1 + steps, instructions);
            });
    }
    [[gnu::noinline]] auto forward_binding_return(const FunctionCode &code, PreparedFrame &frame)
        -> bool {
        rstd::uint64_t steps{};
        auto read = [&](const JsString &name, bool) -> const Value * {
            auto found =
                heap_.borrow_declarative_binding(code.environment, name, remaining_steps_ - steps);
            if (found.is_err())
                return nullptr;
            const auto binding = found.unwrap();
            steps += binding.steps;
            return binding.value;
        };
        auto charge = [&](rstd::uint64_t instructions) {
            return try_charge_steps(steps, instructions);
        };
        return frame.call.body->try_forward_binding(frame.window.arguments, frame.window.callee,
                                                    read, charge);
    }
    auto run_prepared_call(const FunctionCode &code, PreparedFrame &frame)
        -> Result<bool, Diagnostic> {
        const auto target_realm = code.realm.is_some() ? *code.realm : realm_id();
        if (call_stack_full()) [[unlikely]]
            return Ok(finish_bytecode_call(frame.window.callee, call_stack_error()));
        rstd_try(check_bytecode_call(target_realm, frame.window.span));
        DepthGuard depth(*this);
        ActiveFunction active(*this, frame.window.callee, frame.window.arguments, target_realm,
                              frame.call.strict);
        if (frame.call.body->needs_function_environment())
            return execute_prepared_environment(code, target_realm, frame);
        if (frame.call.body->can_forward_binding() && owns_function_script(code) &&
            forward_binding_return(code, frame)) {
            auto &link = frame.window.link;
            // A stream of one-shot closures must not evict a live target at every call.
            if (link.is_none() || !heap_.valid_function_link(link->target)) {
                link = Some(OrdinaryLink{frame.target, frame.call, target_realm,
                                         options_.optimize_bytecode});
                link->start = code.environment;
            }
            ++bytecode_stats_.calls;
            return Ok(false);
        }
        auto update = [&](const JsString &name, rstd::uint64_t instructions, auto apply) {
            if (instructions >= remaining_steps_ || !owns_function_script(code))
                return false;
            return heap_.try_update_number(Heap::LocalBinding{code.environment, name},
                                           [&](double &number) {
                                               if (!try_charge_steps(1, instructions))
                                                   return false;
                                               frame.window.callee.replace_Number(apply(number));
                                               ++bytecode_stats_.calls;
                                               return true;
                                           });
        };
        if (frame.call.body->try_forward_binding_update(update))
            return Ok(false);
        // Only the retained body and caller window survive re-entry into JavaScript.
        if (!frame.call.body->has_binding_context()) {
            if (auto scope = context_->match_call_scope(code, target_realm, frame.call.strict))
                return link_prepared_call(frame, target_realm, scope);
        }
        return enter_prepared_context(code, target_realm, frame);
    }
    [[gnu::noinline]] auto call_unprepared_function(const FunctionCode &code,
                                                    const BytecodeCall &window)
        -> Result<bool, Diagnostic> {
        auto target = CallTarget::Other(Callable::ECMAScript(FunctionCode(code)));
        return call_bytecode_fallback(window.callee, window.receiver, window.arguments, window.span,
                                      &target);
    }
    auto transfer_prepared_call(const CallRequest &request, Value &callee)
        -> Result<bool, Diagnostic> {
        auto completion = rstd_try(invoke_view(request.view(realm_id()), Value{}, nullptr));
        return Ok(finish_bytecode_call(callee, rstd::move(completion)));
    }
    auto call_linked_function(const BytecodeCall &window) -> Result<bool, Diagnostic> {
        // The caller owns the code and argument window throughout synchronous re-entry.
        if (call_stack_full()) [[unlikely]]
            return Ok(finish_bytecode_call(window.callee, call_stack_error()));
        const auto &link = *window.link;
        PreparedFrame frame{link.call, window, link.target};
        {
            rstd_try(check_bytecode_call(link.realm, window.span));
            DepthGuard depth(*this);
            ActiveFunction active(*this, window.callee, window.arguments, link.realm,
                                  link.call.strict);
            auto result = execute_prepared(frame, &link);
            if (frame.transfer.is_none() || result.is_err())
                return result;
        }
        return transfer_prepared_call(*frame.transfer, window.callee);
    }
    auto call_bytecode_function(const FunctionCode &code, const BytecodeCall &window,
                                const Heap::FunctionLink &target) -> Result<bool, Diagnostic> {
        if (options_.bytecode && code.bytecode) {
            const auto call = code.bytecode->retained_call(
                code.script, code.function, options_.optimize_bytecode, window.receiver);
            if (call.body && (!call.body->needs_function_environment() ||
                              code.constructor_kind == ConstructorKind::Base)) {
                PreparedFrame frame{call, window, target};
                auto result = run_prepared_call(code, frame);
                if (frame.transfer.is_none() || result.is_err())
                    return result;
                return transfer_prepared_call(*frame.transfer, window.callee);
            }
        }
        return call_unprepared_function(code, window);
    }
    auto call_bytecode(Value &callee, const Value &receiver, slice<Value> arguments, Span span,
                       CallCursor &calls) -> Result<bool, Diagnostic> {
        if (heap_.collection_due()) [[unlikely]]
            return call_bytecode_fallback(callee, receiver, arguments, span);
        if (auto *link = calls.lookup(*this, callee, receiver)) {
            const auto depth = frame_stack_.count;
            DirectReturn<> direct{*this, callee, arguments, *link};
            // A forwarded call must use one of the retained targets at the next depth.
            if ((!link->call.body->requires_forwarded_call() ||
                 (depth < frame_buffer_limit && frame_stack_.links[depth].may_forward_return())) &&
                direct.deliver())
                return Ok(false);
            if (direct.deliver_binding())
                return Ok(false);
            if (context_->shares_call_scope(link->call_scope))
                return call_linked_function(
                    BytecodeCall{*this, callee, receiver, arguments, span, *calls.last});
        }
        return heap_.select_call_target(
            callee, BytecodeCall{*this, callee, receiver, arguments, span, calls.replacement()});
    }
    auto invoke(Value callee, Value receiver, slice<Value> arguments, Span span,
                Value new_target = {}, CallTarget *prepared_target = nullptr)
        -> Result<Completion, Diagnostic> {
        Vec<Value> constructor_arguments;
        if (!new_target.is_Undefined()) {
            constructor_arguments = copy_arguments(arguments);
            arguments = constructor_arguments.as_slice();
        }
        CallView request{rstd::move(callee), rstd::move(receiver), arguments, span, realm_id()};
        return invoke_view(rstd::move(request), rstd::move(new_target), prepared_target);
    }
    auto invoke_view(CallView request, Value new_target, CallTarget *prepared_target)
        -> Result<Completion, Diagnostic> {
        if (call_stack_full()) [[unlikely]]
            return Ok(call_stack_error());
        Option<CallRequest> owned;
        // The argument range stays live until the call returns or ownership transfers.
        auto roots = heap_.retain_active(request);
        auto new_target_root = heap_.root_if_traced(new_target).unwrap();
        Option<EnvironmentRoot> derived_environment;
        for (;;) {
            if (heap_.collection_due()) {
                heap_.collect();
                prepared_target = nullptr;
            }
            Option<CallRequest> transfer;
            auto result = rstd_try(
                invoke_once(request, new_target, transfer, derived_environment, prepared_target));
            if (transfer.is_none()) {
                if (derived_environment.is_some() && !result.abrupt()) {
                    if (result.value()->is_Object())
                        return Ok(rstd::move(result));
                    if (!result.value()->is_Undefined())
                        return Ok(type_error("derived constructor returned a primitive"_str));
                    return Ok(get_this_binding(derived_environment->value()));
                }
                return Ok(rstd::move(result));
            }
            owned = rstd::move(transfer);
            request = owned->view(request.caller_realm);
            prepared_target = nullptr;
            new_target = Value{};
            new_target_root = None();
        }
    }
    static auto is_generator_method(NativeFunction function) -> bool {
        return function == NativeFunction::GeneratorNext ||
               function == NativeFunction::GeneratorReturn ||
               function == NativeFunction::GeneratorThrow;
    }
    auto try_mutate_array(Value &destination, NativeFunction function, const Value &receiver,
                          slice<Value> arguments, rstd::uint64_t entry_steps,
                          unsigned instructions = 0) -> bool {
        if (remaining_steps_ <= entry_steps || remaining_steps_ - entry_steps <= instructions)
            return false;
        auto mutation = builtins::array::try_dense_mutation(
            heap_, function, receiver, arguments, remaining_steps_ - entry_steps - instructions);
        if (!mutation.steps)
            return false;
        if (!try_charge_steps(entry_steps + mutation.steps, instructions))
            rstd::panic("array mutation exceeded available steps");
        destination = rstd::move(mutation.value);
        return true;
    }
    auto invoke_native(NativeFunction native, Value callee, Value receiver, slice<Value> arguments,
                       Value new_target, Span span, Option<CallRequest> &transfer)
        -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        if (native == NativeFunction::LegacyCaller || native == NativeFunction::LegacyArguments)
            return Ok(legacy_function_property(receiver, native == NativeFunction::LegacyCaller));
        if (native == NativeFunction::Call || native == NativeFunction::Apply ||
            native == NativeFunction::ReflectApply) {
            auto prepared = rstd_try(
                builtins::prepare_forward_call(context, native, receiver, arguments, span));
            if (prepared.is_Abrupt())
                return Ok(rstd::move(prepared.as_Abrupt().value));
            transfer = Some(rstd::move(prepared.as_Call().value));
            transfer->caller_realm = Some(realm_id());
            return Ok(Completion::normal());
        }
        if (native == NativeFunction::AsyncGeneratorNext ||
            native == NativeFunction::AsyncGeneratorReturn ||
            native == NativeFunction::AsyncGeneratorThrow) {
            auto value = argument_at(arguments, {});
            return request_async_generator(
                receiver,
                native == NativeFunction::AsyncGeneratorNext     ? Completion::normal(value)
                : native == NativeFunction::AsyncGeneratorReturn ? Completion::return_(value)
                                                                 : Completion::throw_(value),
                span);
        }
        if (is_generator_method(native)) {
            auto result = rstd_try(invoke_generator_method(native, receiver, arguments));
            return Ok(rstd::move(result).into_completion());
        }
        if (native == NativeFunction::Eval)
            return perform_eval(argument_at(arguments, {}), false, span);
        if ((native == NativeFunction::ArrayPush || native == NativeFunction::ArrayPop) &&
            try_mutate_array(callee, native, receiver, arguments, 0))
            return Ok(Completion::normal(rstd::move(callee)));
        return builtins::invoke(context, native, callee, receiver, arguments, new_target, span);
    }
    auto invoke_once(const CallView &request, Value new_target, Option<CallRequest> &transfer,
                     Option<EnvironmentRoot> &derived_environment, CallTarget *prepared_target)
        -> Result<Completion, Diagnostic> {
        const auto &callee = request.callee;
        auto receiver = request.receiver;
        const auto arguments = request.arguments;
        const auto span = request.span;
        const auto caller_realm = request.caller_realm;
        rstd_try(tick(span));
        DepthGuard depth(*this);
        if (!owns_realm(caller_realm))
            return Err(Diagnostic{DiagnosticKind::HostError, span,
                                  "call Realm does not belong to this Runtime"_str});
        auto call_target =
            prepared_target ? rstd::move(*prepared_target) : heap_.call_target(callee).unwrap();
        if (call_target.is_Native() && call_target.as_Native().numeric.is_some()) {
            const auto &native = call_target.as_Native();
            auto realm = native.realm.is_some() ? *native.realm : caller_realm;
            if (!owns_realm(realm))
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "function Realm does not belong to this Runtime"_str});
            if (auto call = native.numeric->match_numbers(arguments); call.is_some())
                return Ok(Completion::normal(Value::Number(call->invoke())));
            NativeContextGuard restore(*this, realm);
            OperationContext context{*this};
            return builtins::invoke_numeric(context, *native.numeric, arguments, span);
        }
        if (call_target.is_Other() && call_target.as_Other().callable.is_ECMAScript())
            return invoke_function(call_target.as_Other().callable.as_ECMAScript().code, request,
                                   rstd::move(receiver), rstd::move(new_target), transfer,
                                   derived_environment);
        ContextGuard restore(*this);
        set_current_realm(caller_realm);
        if (call_target.is_NotCallable())
            return Ok(type_error("value is not callable"_str));
        if (call_target.is_Proxy()) {
            OperationContext context{*this};
            auto prepared = rstd_try(proxy_operations::prepare_call(
                context, call_target.as_Proxy().snapshot, receiver, arguments, span));
            if (prepared.is_Abrupt())
                return Ok(rstd::move(prepared.as_Abrupt().value));
            transfer = Some(rstd::move(prepared.as_Call().value));
            return Ok(Completion::normal());
        }
        if (call_target.is_Native()) {
            const auto &native = call_target.as_Native();
            auto realm = native.realm.is_some() ? *native.realm : caller_realm;
            rstd_try(enter_call_realm(realm, span));
            context_->set_active_script(None<ScriptOrModule>()).unwrap();
            return invoke_native(native.function, callee, receiver, arguments, new_target, span,
                                 transfer);
        }
        auto &target = call_target.as_Other().callable;
        if (target.is_Bound()) {
            const auto &code = target.as_Bound().code;
            auto combined = bound_arguments(code, arguments);
            transfer =
                Some(CallRequest{code.target(), code.receiver(), rstd::move(combined), span});
            return Ok(Completion::normal());
        }
        auto created_in = target.creation_realm();
        rstd_try(enter_call_realm(created_in.is_some() ? *created_in : caller_realm, span));
        context_->set_active_script(None<ScriptOrModule>()).unwrap();
        if (target.is_Host()) {
            HostAdapter context{*this, span, {}, None()};
            rstd_try(context.retain(callee));
            rstd_try(context.retain(receiver));
            for (const auto &value : arguments)
                rstd_try(context.retain(value));
            auto result = target.as_Host().code.invoke(rstd::dyn<HostServices>::from_ref(context),
                                                       receiver, arguments);
            return context.completed(rstd::move(result));
        }
        if (target.is_Native()) {
            rstd_assert(target.as_Native().function == NativeFunction::Closure);
            auto &native_closure = target.as_Native().closure;
            OperationContext context{*this};
            if (native_closure.is_AddInitializer()) {
                auto &list = *native_closure.as_AddInitializer().state.get();
                auto fn = argument_at(arguments, {});
                if (list.closed || !heap_.is_callable(fn).unwrap())
                    return Ok(type_error("invalid decorator initializer"_str));
                list.items.push(rstd::move(fn));
                return Ok(Completion::normal(Value{}));
            }
            if (native_closure.is_ClassMember()) {
                const auto &member = native_closure.as_ClassMember();
                const auto op = member.operation;
                const auto &key = member.key;
                auto base = op == ClassAccess::Getter || op == ClassAccess::Setter
                                ? receiver
                                : argument_at(arguments, {});
                if (op == ClassAccess::Has) {
                    if (!base.is_Object())
                        return Ok(type_error("member check requires an object"_str));
                    if (key.is_Public())
                        return context.has(base, key.as_Public().key, span);
                    return Ok(Completion::normal(Value::Boolean(
                        heap_.private_has(base.as_Object().id, key.as_Private().name).unwrap())));
                }
                auto ref = key.is_Public()
                               ? Reference::property(base, key.as_Public().key.value(), true)
                               : Reference{ReferenceBase::Private(base, key.as_Private().name),
                                           JsString{}, true};
                if (op == ClassAccess::Get || op == ClassAccess::Getter)
                    return get_reference(ref, span);
                auto result = rstd_try(put_reference(
                    ref, argument_at(arguments, usize(op == ClassAccess::Set ? 1 : 0)), span));
                if (result.abrupt())
                    return Ok(rstd::move(result));
                return Ok(Completion::normal(Value{}));
            }
            if (native_closure.is_ProxyRevoke()) {
                auto &proxy = native_closure.as_ProxyRevoke().state.get()->proxy;
                if (proxy.is_Object()) {
                    auto id = proxy.as_Object().id;
                    proxy = Value{};
                    heap_.revoke_proxy(id).unwrap();
                }
                return Ok(Completion::normal(Value{}));
            }
            if (native_closure.is_AsyncGeneratorResume()) {
                const auto &closure = native_closure.as_AsyncGeneratorResume();
                auto value = arguments.is_empty() ? Value{} : arguments[usize()];
                return resume_async_generator(closure.generator,
                                              closure.reject ? Completion::throw_(value)
                                                             : Completion::normal(value),
                                              closure.draining, span);
            }
            if (native_closure.is_AsyncResume()) {
                const auto &closure = native_closure.as_AsyncResume();
                auto value = arguments.is_empty() ? Value{} : arguments[usize()];
                return resume_async(
                    closure.execution,
                    closure.reject ? Completion::throw_(value) : Completion::normal(value), span);
            }
            if (native_closure.is_ModuleExecution()) {
                const auto &closure = native_closure.as_ModuleExecution();
                auto value = arguments.is_empty() ? Value{} : arguments[usize()];
                return resume_module_execution(closure.job, closure.reject, value);
            }
            if (native_closure.is_ImportFulfill()) {
                const auto &closure = native_closure.as_ImportFulfill();
                rstd_try(builtins::promise::call_one(context, closure.capability.resolve,
                                                     closure.namespace_object, span));
                return Ok(Completion::normal(Value{}));
            }
            if (native_closure.is_ShadowCall())
                return builtins::shadow_realm::call(context, native_closure.as_ShadowCall().target,
                                                    receiver, arguments, span);
            if (native_closure.is_ShadowImport())
                return builtins::shadow_realm::import_result(context, native_closure,
                                                             argument_at(arguments, {}), span);
            if (native_closure.is_DisposeIgnore())
                return Ok(Completion::normal(Value{}));
            if (native_closure.is_DisposeResume())
                return builtins::resource::resume(context, native_closure,
                                                  argument_at(arguments, {}), span);
            if (native_closure.is_ArrayFromAsync())
                return builtins::array_from_async::resume(context, native_closure,
                                                          argument_at(arguments, {}), span);
            if (native_closure.is_AsyncFromSyncUnwrap() || native_closure.is_AsyncFromSyncClose())
                return builtins::async_iterator::resume(context, native_closure,
                                                        argument_at(arguments, {}), span);
            return builtins::promise::invoke_closure(context, native_closure, arguments, span);
        }
        rstd::unreachable();
    }
    auto invoke_function(const FunctionCode &code, const CallView &request, Value receiver,
                         Value new_target, Option<CallRequest> &transfer,
                         Option<EnvironmentRoot> &derived_environment)
        -> Result<Completion, Diagnostic> {
        const auto &callee = request.callee;
        const auto arguments = request.arguments;
        const auto span = request.span;
        const auto target_realm = code.realm.is_some() ? *code.realm : request.caller_realm;
        if (!owns_realm(target_realm))
            return Err(Diagnostic{DiagnosticKind::HostError, span,
                                  "function Realm does not belong to this Runtime"_str});
        const auto &function = code.script.function(code.function);
        const bool lexical_this = is_arrow(function.kind);
        ActiveFunction active(*this, callee, arguments, target_realm, function.strict);
        const bool class_constructor = code.is_class_constructor();
        bool derived = code.constructor_kind == ConstructorKind::Derived;
        bool initialize_fields = !derived && !new_target.is_Undefined();
        const bool prepare_early =
            options_.bytecode && !class_constructor && !derived && new_target.is_Undefined() &&
            (code.script_or_module.is_none() || owns_realm(code.script_or_module->realm_id()));
        Option<Rc<bytecode::Code>> prepared;
        Option<RootedExecutionContext> next;
        if (prepare_early) {
            prepared = rstd_try(prepare_bytecode(code));
            if (prepared.is_some() && !(**prepared).needs_function_environment())
                next = Some(RootedExecutionContext(heap_.root(code.environment).unwrap(),
                                                   Some(RealmId(target_realm))));
        }
        const bool direct_frame = next.is_some();
        ContextGuard restore(*this, rstd::move(next));
        if (!direct_frame) {
            set_current_realm(target_realm);
            context_->set_active_script(None<ScriptOrModule>()).unwrap();
        }
        if (class_constructor && new_target.is_Undefined())
            return Ok(type_error("class constructor requires new"_str));
        rstd_try(set_function_context(code, function));
        if (!lexical_this && !context_->strict()) {
            if (receiver.is_Null() || receiver.is_Undefined())
                receiver = realm().global().value();
            else if (!receiver.is_Object()) {
                auto boxed = rstd_try(to_object(receiver, span));
                if (boxed.abrupt())
                    return Ok(rstd::move(boxed));
                receiver = rstd::move(boxed).take_value();
            }
        }
        if (options_.bytecode) {
            if (!prepare_early)
                prepared = rstd_try(prepare_bytecode(code));
            if (prepared.is_some() && !class_constructor && !derived &&
                !(**prepared).needs_function_environment() &&
                (!initialize_fields ||
                 heap_.instance_elements(callee.as_Object().id).unwrap().is_none())) {
                if (!direct_frame) {
                    context_->set_lexical(heap_.root(code.environment).unwrap()).unwrap();
                    context_->set_variable(None()).unwrap();
                }
                if (lexical_this)
                    return evaluate_bytecode_body(**prepared, arguments, nullptr, &transfer);
                auto receiver_root = heap_.root_if_traced(receiver).unwrap();
                BytecodeBindings bindings{receiver, new_target};
                return evaluate_bytecode_body(**prepared, arguments, &bindings, &transfer);
            }
        }
        if (options_.bytecode && prepared.is_none())
            rstd_try(bytecode_fallback(code.script, Some(FunctionId(code.function))));
        context_
            ->set_lexical(make_call_environment(code, callee, receiver, rstd::move(new_target),
                                                lexical_this, derived))
            .unwrap();
        context_->set_variable(Some(EnvironmentRoot(context_->lexical()))).unwrap();
        auto function_environment = EnvironmentRoot(context_->lexical());
        if (initialize_fields) {
            auto result =
                rstd_try(initialize_instance_elements(receiver, callee.as_Object().id, span));
            if (result.abrupt())
                return Ok(rstd::move(result));
        }
        if (function.kind == FunctionKind::FieldInitializer) {
            if (prepared.is_some()) {
                const auto name = Value::String(code.field_initializer_name);
                const auto arguments = slice<Value>::from_raw_parts(&name, usize(1));
                return evaluate_bytecode_body(**prepared, arguments, nullptr, &transfer);
            }
            return evaluate_named(code.script, *function.initializer, code.field_initializer_name);
        }
        bool asynchronous = function.kind == FunctionKind::Async ||
                            function.kind == FunctionKind::AsyncMethod ||
                            function.kind == FunctionKind::AsyncArrow;
        Option<PromiseCapability> async_cap;
        Vec<Root> async_roots;
        OperationContext operations{*this};
        if (asynchronous) {
            auto created = rstd_try(builtins::promise::capability(
                operations, realm().promise_constructor().value(), span));
            rstd_assert(created.is_Capability());
            async_cap = Some(PromiseCapability(created.as_Capability().value));
            async_roots = builtins::promise::retain(operations, *async_cap);
        }
        auto initialized =
            rstd_try(initialize_function_bindings(code.script, function, callee, arguments));
        if (initialized.abrupt()) {
            if (!asynchronous)
                return Ok(rstd::move(initialized));
            rstd_try(builtins::promise::call_one(operations, async_cap->reject,
                                                 *initialized.value(), span));
            return Ok(Completion::normal(async_cap->promise));
        }
        bool async_generator = function.kind == FunctionKind::AsyncGenerator ||
                               function.kind == FunctionKind::AsyncGeneratorMethod;
        bool generator = function.kind == FunctionKind::Generator ||
                         function.kind == FunctionKind::GeneratorMethod;
        auto make_body = [&] {
            return prepared.is_some() ? InterpreterExecution(bytecode::Execution(
                                            Rc<bytecode::Code>(*prepared), context_->snapshot()))
                                      : InterpreterExecution(StatementExecution::function(
                                            code.script, code.function, context_->snapshot()));
        };
        if (asynchronous) {
            auto record = heap_.make_async_execution(*async_cap).unwrap();
            rstd_try(drive_async(record.value(), make_body(), span));
            return Ok(Completion::normal(async_cap->promise));
        }
        if (async_generator || generator)
            return create_generator(callee, span, async_generator, [&](ObjectId prototype) {
                if (async_generator)
                    return heap_.make_async_generator(make_body(), prototype);
                if (prepared.is_some())
                    return heap_.make_bytecode_generator(
                        Rc<bytecode::Code>(*prepared), context_->snapshot(), prototype, arguments);
                return heap_.make_generator(make_body(), prototype);
            });
        auto result = rstd_try(prepared.is_some() ? run_bytecode(**prepared, {}, nullptr, &transfer)
                                                  : drive_interpreter(make_body(), &transfer));
        if (transfer.is_some()) {
            if (derived)
                derived_environment = Some(rstd::move(function_environment));
            return Ok(Completion::normal());
        }
        if (derived) {
            restore.restore_context();
            if (result.kind() == CompletionKind::Return) {
                if (result.value()->is_Object())
                    return Ok(Completion::normal(*result.value()));
                if (!result.value()->is_Undefined())
                    return Ok(type_error("derived constructor returned a primitive"_str));
            } else if (result.abrupt())
                return Ok(rstd::move(result));
            return Ok(get_this_binding(function_environment.value()));
        }
        if (result.kind() == CompletionKind::Return)
            return Ok(Completion::normal(rstd::move(result).take_value()));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return Ok(Completion::normal(Value{}));
    }
    static auto argument_at(slice<Value> arguments, usize index) -> Value {
        return index < arguments.len() ? arguments[index] : Value{};
    }

    auto bytecode_fallback(const Script &script, Option<FunctionId> function)
        -> Result<rstd::empty, Diagnostic> {
        if (!options_.allow_bytecode_fallback) {
            auto span = function ? script.function(*function).span : Span{};
            Diagnostic error{DiagnosticKind::UnsupportedFeature, span,
                             function ? "bytecode fallback disabled for function"_str
                                      : script.is_module() ? "bytecode fallback disabled for module"_str
                                                           : "bytecode fallback disabled for script"_str};
            error.set_source(script.source());
            return Err(rstd::move(error));
        }
        ++bytecode_stats_.fallbacks;
        return Ok(rstd::empty{});
    }
    auto script_bytecode(const Script &script) -> Rc<ScriptBytecode> {
        const auto key = usize(reinterpret_cast<rstd::size_t>(script.storage_identity()));
        if (auto entry = script_bytecode_.get(key); entry.is_some()) {
            if (auto table = (**entry).upgrade(); table.is_some())
                return rstd::move(*table);
        }
        if (script_bytecode_.len() >= next_bytecode_prune_) {
            Vec<usize> expired;
            for (auto [identity, table] : script_bytecode_.iter())
                if (table->strong_count() == usize())
                    expired.push(usize(*identity));
            for (auto identity : expired)
                (void)script_bytecode_.remove(identity);
            next_bytecode_prune_ = script_bytecode_.len() * usize(2) + usize(64);
        }
        auto table = make_rc<ScriptBytecode>(script);
        (void)script_bytecode_.insert(key, table.downgrade());
        return table;
    }
    void remember_bytecode(BytecodeEntry entry) {
        if (recent_bytecode_.len() == usize(64))
            (void)recent_bytecode_.remove(usize());
        recent_bytecode_.push(rstd::move(entry));
    }
    auto restore_bytecode(const Script &script, slice<u8> image, bool optimize, bool trusted,
                          Rc<ScriptBytecode> *owner = nullptr) -> Result<usize, Diagnostic> {
        auto bodies = rstd_try(bytecode::image::load(script, image, optimize, trusted));
        auto table = script_bytecode(script);
        usize restored{};
        for (usize i{}; i < bodies.len(); ++i) {
            const auto function = bytecode::image::function_at(i);
            auto &body = table->body(function, optimize);
            if (body.prepared)
                continue;
            body.prepare(rstd::move(bodies[i]),
                         function.is_some() ? &script.function(*function) : nullptr);
            if (body.code.is_some())
                ++restored;
        }
        bytecode_stats_.restored += restored.to_primitive();
        if (owner)
            *owner = table;
        remember_bytecode(
            BytecodeEntry{script, None(), None(), rstd::move(table), Some(bool(optimize))});
        return Ok(rstd::move(restored));
    }
    auto prepare_bytecode(const Rc<ScriptBytecode> &table, Option<FunctionId> function,
                          bool retain_table = false)
        -> Result<Option<Rc<bytecode::Code>>, Diagnostic> {
        auto optimized = options_.optimize_bytecode;
        auto &body = table->body(function, optimized);
        if (body.prepared)
            return Ok(body.retain_code());
        const auto &script = table->script();
        if (optimized && table->indexed_) {
            auto restored = table->indexed_->restore(script, function);
            if (restored) {
                body.prepare(restored.unwrap(),
                             function.is_some() ? &script.function(*function) : nullptr);
                if (body.code.is_some())
                    ++bytecode_stats_.restored;
                return Ok(body.retain_code());
            }
        }
        auto compiled =
            rstd_try(function.is_some() ? bytecode::compile(script, *function, optimized)
                                        : bytecode::compile_script(script, optimized));
        body.prepare(rstd::move(compiled),
                     function.is_some() ? &script.function(*function) : nullptr);
        if (body.code.is_some())
            ++bytecode_stats_.compiled;
        remember_bytecode(BytecodeEntry{script, function, body.retain_code(),
                                        retain_table ? table : Rc<ScriptBytecode>()});
        return Ok(body.retain_code());
    }
    auto prepare_bytecode(const FunctionCode &code)
        -> Result<Option<Rc<bytecode::Code>>, Diagnostic> {
        if (code.bytecode && code.bytecode->script().same_identity(code.script))
            return prepare_bytecode(code.bytecode, Some(FunctionId(code.function)));
        return prepare_bytecode(script_bytecode(code.script), Some(FunctionId(code.function)),
                                true);
    }
    auto prepare_bytecode(const Script &script, Option<FunctionId> function)
        -> Result<Option<Rc<bytecode::Code>>, Diagnostic> {
        return prepare_bytecode(script_bytecode(script), function, true);
    }

    auto iterator_record(Value value, bool async, Span span)
        -> Result<IteratorRecordResult, Diagnostic> {
        OperationContext context{*this};
        auto acquired = rstd_try(async ? builtins::async_iterator::get(context, value, span)
                                       : iteration::get(context, rstd::move(value), span));
        if (acquired.is_Abrupt())
            return Ok(IteratorRecordResult::Abrupt(rstd::move(acquired.as_Abrupt().completion)));
        return Ok(IteratorRecordResult::Iterator(iteration::store(acquired.as_Iterator().record)));
    }

    auto iterator_step(IteratorRecordData &data, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        auto record = iteration::retain(heap_, data).unwrap();
        auto result = iteration::step_value(context, record, span);
        data = iteration::store(record);
        return result;
    }
    auto close_iterator(IteratorRecordData &data, Completion completion, Span span)
        -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        auto record = iteration::retain(heap_, data).unwrap();
        return iteration::close(context, record, rstd::move(completion), span);
    }
    auto async_iterator_next(IteratorRecordData &record, Span span)
        -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return builtins::async_iterator::next(context, record, span);
    }
    auto async_iterator_value(Value result, Span span) -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return builtins::async_iterator::step_value(context, result, span);
    }
    auto close_async_iterator(IteratorRecordData &record, Span span)
        -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        return builtins::async_iterator::close(context, record, span);
    }
    auto add_resource(Value &stack, Value input, bool async_stack, bool async, Span span)
        -> Result<Completion, Diagnostic> {
        OperationContext context{*this};
        if (stack.is_Undefined())
            stack = builtins::resource::make(context, async_stack).value();
        else if (!heap_.disposable_state(stack))
            return Err(Diagnostic{DiagnosticKind::HostError, span, "invalid resource stack"_str});
        return builtins::resource::add(context, stack, rstd::move(input), async, span);
    }
    auto finish_async_iterator_close(Completion result, Completion pending) -> Completion {
        OperationContext context{*this};
        return builtins::async_iterator::finish_close(context, rstd::move(result),
                                                      rstd::move(pending));
    }

    auto delegate(IteratorRecordData &record, Completion received, Span span)
        -> Result<IteratorDelegationResult, Diagnostic> {
        auto retained = iteration::retain(heap_, record).unwrap();
        OperationContext context{*this};
        return iteration::delegate(context, retained, rstd::move(received), span);
    }
    auto delegate(AsyncIteratorDelegationData &state, Completion received, Span span)
        -> Result<IteratorDelegationResult, Diagnostic> {
        OperationContext context{*this};
        return builtins::async_iterator::delegate(context, state, rstd::move(received), span);
    }

    enum class LexicalEntry { Bindings, Hoisted, Head };

    auto enter_lexical_scope(const Script &script, ScopeId scope, LexicalEntry entry)
        -> EnvironmentId {
        const auto &info = script.scope(scope);
        const auto outer = context_->lexical().value();
        context_
            ->set_lexical(entry == LexicalEntry::Head
                              ? realm().environment().enter_uninitialized(info, outer)
                              : realm().environment().enter(info, outer))
            .unwrap();
        const auto environment = context_->lexical().value();
        if (entry == LexicalEntry::Hoisted)
            instantiate_functions(script, info, environment).unwrap();
        return environment;
    }
    auto enter_catch_scope(const Script &script, PatternId pattern) -> EnvironmentId {
        context_
            ->set_lexical(realm().environment().enter_catch(context_->lexical().value(),
                                                            script.pattern(pattern)))
            .unwrap();
        return context_->lexical().value();
    }
    auto next_iteration(const Script &script, ScopeId scope) -> EnvironmentId {
        context_
            ->set_lexical(realm().environment().next_iteration(script.scope(scope),
                                                               context_->lexical().value()))
            .unwrap();
        return context_->lexical().value();
    }

    auto enter_with_scope(Value value, Span span) -> Result<Completion, Diagnostic> {
        auto object = rstd_try(to_object(rstd::move(value), span));
        if (object.abrupt())
            return Ok(rstd::move(object));
        auto root = heap_.root(*object.value()).unwrap();
        auto environment = heap_
                               .make_object_environment(root.value().as_Object().id, true,
                                                        Some(context_->lexical().value()))
                               .unwrap();
        context_->set_lexical(rstd::move(environment)).unwrap();
        return Ok(Completion::normal());
    }

    auto enumerate(PropertyEnumerationState &state, Span span)
        -> Result<EnumerationStep, Diagnostic> {
        struct Reader {
            OperationContext context;
            Span span;
            auto root(Value value) -> Result<Root, EnumerationError> {
                return Ok(context.heap().root(value).unwrap());
            }
            auto own_keys(ObjectId id) -> Result<Vec<PropertyKey>, EnumerationError> {
                auto result = context.own_keys(Value::Object(id), span);
                if (result.is_err())
                    return Err(EnumerationError::Diagnostic(result.unwrap_err()));
                auto keys = result.unwrap();
                if (keys.is_Abrupt())
                    return Err(EnumerationError::Abrupt(rstd::move(keys.as_Abrupt().value)));
                return Ok(rstd::move(keys.as_Keys().values));
            }
            auto own_property(ObjectId id, const PropertyKey &key)
                -> Result<Option<Property>, EnumerationError> {
                auto result = context.own_property(Value::Object(id), key, span);
                if (result.is_err())
                    return Err(EnumerationError::Diagnostic(result.unwrap_err()));
                auto property = result.unwrap();
                if (property.is_Abrupt())
                    return Err(EnumerationError::Abrupt(rstd::move(property.as_Abrupt().value)));
                return Ok(rstd::move(property.as_Property().value));
            }
            auto prototype(ObjectId id) -> Result<Option<ObjectId>, EnumerationError> {
                auto result = context.get_prototype(Value::Object(id), span);
                if (result.is_err())
                    return Err(EnumerationError::Diagnostic(result.unwrap_err()));
                auto prototype = result.unwrap();
                if (prototype.abrupt())
                    return Err(EnumerationError::Abrupt(rstd::move(prototype)));
                return Ok(prototype.value()->is_Null()
                              ? None<ObjectId>()
                              : Some(ObjectId(prototype.value()->as_Object().id)));
            }
        } reader{{*this}, span};
        auto result = state.advance<EnumerationError>(reader);
        if (result.is_ok())
            return Ok(result.unwrap());
        auto error = result.unwrap_err();
        if (error.is_Diagnostic())
            return Err(error.as_Diagnostic().value);
        return Ok(EnumerationStep::Abrupt(rstd::move(error.as_Abrupt().value)));
    }

    template <class Store>
    auto try_property_writes(rstd::uint64_t instructions, unsigned folded, Store store) -> bool {
        if (remaining_steps_ <= instructions || remaining_steps_ - instructions <= folded)
            return false;
        const auto count = store(remaining_steps_ - instructions - folded).unwrap();
        if (!count)
            return false;
        if (!try_charge_steps(count + folded, instructions))
            rstd::panic("property lookup exceeded available steps");
        return true;
    }

    template <class Key>
    auto try_store_ordinary_property(ObjectId base, Key &key, const Value &value,
                                     rstd::uint64_t instructions, unsigned folded = 0) -> bool {
        return try_property_writes(instructions, folded, [&](rstd::uint64_t available) {
            return heap_.try_set_ordinary_data_value(base, key, value, available);
        });
    }

    auto try_initialize_field(ObjectId base, Heap::NamedPropertyLink &link, const Value &value,
                              rstd::uint64_t instructions, unsigned folded) -> bool {
        return try_property_writes(instructions, folded, [&](rstd::uint64_t limit) {
            return heap_.try_initialize_field(base, link, value, limit);
        });
    }
    template <class Index>
    auto try_initialize_fields(ObjectId base, RealmRecord::BytecodeLinks &links,
                               const Rc<LiteralLayout> &layout, slice<const Value *> inputs,
                               Index index, rstd::uint64_t instructions, unsigned folded) -> bool {
        auto field = [&](usize i) -> Heap::NamedPropertyLink & { return links.field(index(i)); };
        return try_property_writes(instructions, folded, [&](rstd::uint64_t limit) {
            return heap_.try_initialize_fields(base, layout, inputs, field, limit);
        });
    }

    struct BytecodeBindings {
        const Value &receiver;
        const Value &new_target;
        bool global_receiver{};
    };
    struct BytecodeContext {
        Runtime &runtime;
        const BytecodeBindings *bindings;
        Option<CallRequest> *transfer;
        CallCursor calls;
        Value *return_slot{};
        Rc<RealmRecord::BytecodeLinks> links{};
        GlobalEnvironment *linked_environment{};
        EnvironmentId linked_start{};
        GlobalEnvironment::BindingScope linked_scope{};
        builtins::math::BinaryExpression common{};
        ObjectId binary_target{};
        Rc<ScriptBytecode> closure_table{};

        inline auto binding_environment() -> GlobalEnvironment & {
            return linked_environment ? *linked_environment : runtime.realm().environment();
        }
        inline auto binding_start() const -> EnvironmentId {
            return linked_environment ? linked_start : runtime.context_->lexical().value();
        }
        void set_binding_start(EnvironmentId start) {
            linked_start = start;
            if (linked_environment)
                linked_scope = linked_environment->binding_scope(start);
        }
        auto link_bytecode(const bytecode::Code &code) -> RealmRecord::BytecodeLinks & {
            auto &realm = runtime.realm();
            linked_environment = &realm.environment();
            set_binding_start(runtime.context_->lexical().value());
            links = realm.bytecode_links(code);
            return *links.get();
        }
        inline auto bytecode_links(const bytecode::Code &code) -> RealmRecord::BytecodeLinks & {
            if (links) [[likely]]
                return *links.get();
            return link_bytecode(code);
        }

        auto can_repeat_locally() const -> bool {
            return runtime.agent_.control.is_none() && !runtime.heap_.collection_due();
        }
        void collect_if_needed() { runtime.heap_.collect_if_needed(); }
        auto charge_lookup(Span span, unsigned steps) -> Result<rstd::empty, Diagnostic> {
            return runtime.tick_many(span, steps);
        }
        auto charge_local_binding(const Script &script, PatternId pattern)
            -> Result<rstd::empty, Diagnostic> {
            runtime.heap_.collect_if_needed();
            if (runtime.try_charge_simple_parameters(usize(1)))
                return Ok(rstd::empty{});
            return BindingExecution::charge_local_identifier(
                script, pattern, [&] { return DepthGuard(runtime); },
                [&](Span span) { return runtime.tick(span); });
        }
        auto try_initialize_identifier(const Script &script, PatternId pattern, const Value &value)
            -> bool {
            // A supplied input and an own declarative binding use the simple parameter path.
            constexpr auto cost = BindingExecution::simple_parameter_steps;
            if (!runtime.options_.bytecode || !runtime.options_.optimize_bytecode ||
                runtime.remaining_steps_ < cost)
                return false;
            const auto *name = script.binding_identifier(pattern);
            if (!name)
                return false;
            // The active frame still traces the input and scope at the binding safe point.
            runtime.heap_.collect_if_needed();
            if (!runtime.can_bind_identifier() ||
                runtime.heap_.initialize_binding(runtime.context_->lexical().value(), *name, value)
                    .is_err())
                return false;
            if (!runtime.try_charge_steps(cost))
                rstd::panic("identifier initialization exceeded available steps");
            return true;
        }
        auto snapshot() const -> ExecutionContext { return runtime.context_->snapshot(); }
        void set_lexical(EnvironmentId environment) {
            if (runtime.context_->lexical().value() != environment)
                runtime.context_->set_lexical(runtime.heap_.root(environment).unwrap()).unwrap();
            set_binding_start(environment);
        }
        auto try_reenter_block(EnvironmentId id) -> bool {
            if (!runtime.heap_.try_reset_block(id, runtime.context_->lexical().value()))
                return false;
            set_lexical(id);
            return true;
        }
        auto enter_scope(const Script &script, ScopeId scope, bool head) -> EnvironmentId {
            auto entered = runtime.enter_lexical_scope(
                script, scope, head ? LexicalEntry::Head : LexicalEntry::Hoisted);
            set_binding_start(entered);
            return entered;
        }
        auto enter_catch(const Script &script, PatternId pattern) -> EnvironmentId {
            auto entered = runtime.enter_catch_scope(script, pattern);
            set_binding_start(entered);
            return entered;
        }
        auto enter_with(Value value, Span span) -> Result<Completion, Diagnostic> {
            auto result = runtime.enter_with_scope(rstd::move(value), span);
            set_binding_start(runtime.context_->lexical().value());
            return result;
        }
        auto to_object(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.to_object(rstd::move(value), span);
        }
        auto enumerate(PropertyEnumerationState &state, Span span)
            -> Result<EnumerationStep, Diagnostic> {
            return runtime.enumerate(state, span);
        }
        auto next_iteration(const Script &script, ScopeId scope) -> EnvironmentId {
            auto entered = runtime.next_iteration(script, scope);
            set_binding_start(entered);
            return entered;
        }
        void create_closure(Value &slot, const bytecode::Code &code, ExpressionId expression,
                            const Option<JsString> &name) {
            const auto &script = code.script();
            const auto function = script.expression(expression).data.as_Function().function;
            // Cold and interrupted activations close their actual bindings before publication.
            if (runtime.options_.compact_closures) {
                if (const auto *layout = code.capture_for_publication(function)) {
                    const auto current = runtime.context_->lexical().value();
                    const auto closed = runtime.heap_.close_capture(current, *layout);
                    if (closed != current)
                        runtime.context_->set_lexical(runtime.heap_.root(closed).unwrap()).unwrap();
                }
            }
            if (!closure_table)
                closure_table = runtime.script_bytecode(script);
            (void)runtime.make_function_expression(&slot, closure_table, function, name);
        }

        auto load_this(Span) -> Result<Completion, Diagnostic> {
            if (!bindings)
                return Ok(runtime.this_value());
            return Ok(Completion::normal(
                bindings->global_receiver ? runtime.realm().global().value() : bindings->receiver));
        }
        auto load_new_target(Span) -> Result<Completion, Diagnostic> {
            return Ok(Completion::normal(bindings ? Value(bindings->new_target)
                                                  : runtime.current_new_target()));
        }
        auto resolve_name(const JsString &name, Span span) -> Result<ReferenceResult, Diagnostic> {
            OperationContext operations{runtime};
            return runtime.realm().environment().resolve(operations,
                                                         runtime.context_->lexical().value(), name,
                                                         runtime.context_->strict(), span);
        }
        template <class Update>
        auto try_update_number(const bytecode::Code &code, usize index, Update update) -> bool {
            const auto &site = bytecode_links(code).binding(index);
            return linked_environment->try_update_in_scope(linked_scope, site, update);
        }
        template <class Update>
        auto try_advance_binding(const bytecode::Code &code, usize index, Update update) -> bool {
            const auto &site = bytecode_links(code).binding(index);
            return linked_environment->try_update_and_read_in_scope(linked_scope, site, update);
        }
        auto try_store_binding(const bytecode::Code &code, usize index, const Value &value,
                               rstd::uint64_t instructions, rstd::uint64_t folded) -> bool {
            const auto &site = bytecode_links(code).binding(index);
            return linked_environment->try_store_in_scope(
                linked_scope, site, value, [&](rstd::uint64_t lookup) {
                    return try_charge_instructions(instructions, folded + lookup);
                });
        }
        inline auto try_prepare_and_load_binding(const bytecode::Code &code, usize index,
                                                 Value &destination) -> Option<BindingTarget> {
            const auto &site = bytecode_links(code).binding(index);
            return linked_environment->try_prepare_and_load_in_scope(*this, linked_scope, site,
                                                                     destination);
        }
        inline auto try_prepare_binding(const bytecode::Code &code, usize index)
            -> Option<BindingTarget> {
            const auto &site = bytecode_links(code).binding(index);
            return linked_environment->try_prepare_in_scope(*this, linked_scope, site);
        }
        auto resolve_binding(const bytecode::Code &code, usize index, Span span)
            -> Result<ReferenceResult, Diagnostic> {
            OperationContext operations{runtime};
            return binding_environment().resolve(
                operations, binding_start(), code.binding_names()[index],
                runtime.context_->strict(), span, &bytecode_links(code).binding(index));
        }
        auto materialize_binding(const BindingTarget &target, const JsString &name) -> Reference {
            return target.materialize(name, runtime.context_->strict());
        }
        auto load_prepared(const BindingTarget &target, const JsString &name, Span span)
            -> Result<ValueResult, Diagnostic> {
            OperationContext operations{runtime};
            return binding_environment().load_prepared(operations, target, name,
                                                       runtime.context_->strict(), span);
        }
        inline auto try_store_prepared(const BindingTarget &target, const Value &value) -> bool {
            return binding_environment().try_store_prepared(*this, target, value);
        }
        static auto prepared_object_property(const Reference &reference) -> bool {
            if (!reference.base.is_Property())
                return false;
            const auto &property = reference.base.as_Property();
            return !property.super_reference && property.base.is_Object() &&
                   PropertyKey::accepts(property.key);
        }
        template <class Read>
        auto try_initialize_object(ObjectId base, const bytecode::Code &code, usize site, Read read)
            -> usize {
            auto &links = bytecode_links(code);
            return code.try_initialize_object(
                site, read,
                [&](usize index, const Value &value, rstd::uint64_t instructions, unsigned folded) {
                    return runtime.try_initialize_field(base, links.field(index), value,
                                                        instructions, folded);
                },
                [&](const Rc<LiteralLayout> &names, slice<const Value *> inputs, auto index,
                    rstd::uint64_t instructions, unsigned folded) {
                    return runtime.try_initialize_fields(base, links, names, inputs, index,
                                                         instructions, folded);
                });
        }
        auto try_store_named_property(ObjectId base, const bytecode::Code &code, usize index,
                                      const Value &value, unsigned instructions) -> bool {
            return try_store_property(base, bytecode_links(code).field(index), value, instructions);
        }
        template <class Key>
        auto try_store_property(ObjectId base, Key &&key, const Value &value,
                                unsigned instructions = 0) -> bool {
            return runtime.try_store_ordinary_property(base, key, value, instructions);
        }
        template <class Write>
        void with_array_writer(ObjectId base, unsigned instructions, unsigned folded, Write write) {
            runtime.heap_.with_array_writer(base, [&](auto store) {
                write([&](double key, const Value &value) {
                    if (runtime.remaining_steps_ <= instructions + folded)
                        return false;
                    const auto lookups =
                        store(key, value, runtime.remaining_steps_ - instructions - folded);
                    if (!lookups)
                        return false;
                    if (!runtime.try_charge_steps(lookups + folded, instructions))
                        rstd::panic("array store exceeded available steps");
                    return true;
                });
            });
        }
        auto try_store_array_element(ObjectId base, double key, const Value &value,
                                     unsigned instructions = 0, unsigned folded = 0) -> bool {
            bool stored = false;
            with_array_writer(base, instructions, folded,
                              [&](auto store) { stored = store(key, value); });
            if (stored || runtime.remaining_steps_ <= instructions + folded)
                return stored;
            auto index = array_index(key);
            if (index.is_none() || (!value.is_Number() && !value.is_BigInt()))
                return false;
            auto written = runtime.heap_.write_typed_array_element(base, usize(*index), value);
            if (written.is_err() || !written.unwrap())
                return false;
            (void)runtime.try_charge_steps(1 + folded, instructions);
            return true;
        }
        auto try_store_property(const Reference &reference, const Value &value) -> bool {
            if (!prepared_object_property(reference))
                return false;
            const auto &property = reference.base.as_Property();
            return try_store_property(property.base.as_Object().id,
                                      PropertyKey::from_value(property.key), value);
        }
        auto try_delete_property(ObjectId base, const PropertyKey &key, unsigned instructions = 0)
            -> bool {
            if (runtime.remaining_steps_ < instructions)
                return false;
            if (!runtime.deferred_namespaces_.is_empty() &&
                runtime.heap_.is_module_namespace(base).unwrap())
                return false;
            auto removed = runtime.heap_.delete_property(base, key);
            if (removed.is_err() || !removed.unwrap())
                return false;
            if (instructions && !runtime.try_charge_steps(0, instructions))
                rstd::panic("delete exceeded available steps");
            return true;
        }
        auto try_delete_property(const Reference &reference) -> bool {
            if (!prepared_object_property(reference))
                return false;
            const auto &property = reference.base.as_Property();
            return try_delete_property(property.base.as_Object().id,
                                       PropertyKey::from_value(property.key));
        }
        auto load_reference(Reference &reference, Span span) -> Result<ValueResult, Diagnostic> {
            if (!reference.property_reference()) {
                OperationContext operations{runtime};
                return binding_environment().get_value(operations, reference, span);
            }
            return runtime.read_reference(reference, span);
        }
        auto property_reference(Value base, Value key) -> Reference {
            return Reference::property(rstd::move(base), rstd::move(key),
                                       runtime.context_->strict());
        }
        auto private_reference(Value base, const JsString &name) -> Reference {
            return runtime.private_reference(rstd::move(base), name);
        }
        auto private_in(const JsString &name, Value value, Span) -> Result<Completion, Diagnostic> {
            return Ok(runtime.private_in(name, rstd::move(value)));
        }
        auto super_reference(Value receiver, Value key) -> Reference {
            return runtime.super_reference(rstd::move(receiver), rstd::move(key));
        }
        auto prepare_super_call() -> Value { return runtime.prepare_super_call(); }
        auto super_call(Value callee, slice<Value> arguments, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.super_call(rstd::move(callee), arguments, span);
        }
        auto property_name(Value key) -> JsString {
            return PropertyKey::from_value(key).function_name();
        }
        auto invalid_assignment() -> Completion { return runtime.invalid_assignment(); }
        auto copy_block_function(const JsString &name, bool script, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.copy_block_function(name, script, span);
        }
        void initialize_name(const JsString &name, Value value) {
            runtime.initialize_name(runtime.context_->lexical().value(), name, rstd::move(value));
        }
        auto store_reference(Reference &reference, const Value &value, Span span)
            -> Result<Completion, Diagnostic> {
            if (!reference.property_reference()) {
                OperationContext operations{runtime};
                return binding_environment().store(operations, reference, value, span);
            }
            return runtime.put_reference(reference, value, span);
        }
        auto delete_reference(Reference &reference, Span span) -> Result<Completion, Diagnostic> {
            return runtime.delete_reference(reference, span);
        }
        auto import_meta(Span span) -> Result<Completion, Diagnostic> {
            return runtime.import_meta(span);
        }
        auto dynamic_import(Value specifier, Value options, Span span, ImportPhase phase)
            -> Result<Completion, Diagnostic> {
            return runtime.dynamic_import(rstd::move(specifier), rstd::move(options), span, phase);
        }
        auto read(Reference reference, Span span, Value *receiver)
            -> Result<ValueResult, Diagnostic> {
            auto result = rstd_try(runtime.read_reference(reference, span));
            if (receiver && !result.abrupt())
                *receiver = runtime.call_receiver(reference);
            return Ok(rstd::move(result));
        }
        auto load_name(const JsString &name, Span span, Value *receiver, bool allow_unresolvable)
            -> Result<ValueResult, Diagnostic> {
            OperationContext operations{runtime};
            return runtime.realm().environment().load_value(
                operations, runtime.context_->lexical().value(), name, runtime.context_->strict(),
                allow_unresolvable, receiver, span);
        }
        auto load_binding(const bytecode::Code &code, usize index, Span span, Value &destination,
                          Value *receiver, bool allow_unresolvable) -> Result<bool, Diagnostic> {
            auto &environment = binding_environment();
            auto &binding = bytecode_links(code).binding(index);
            const auto &start = binding_start();
            const auto inner = environment.borrow_inner_binding(
                binding, start, code.binding_names()[index], runtime.remaining_steps_,
                code.has_binding_context());
            if (inner.value && try_charge_fused_steps(inner.steps)) {
                if (receiver)
                    receiver->replace_Undefined();
                destination = *inner.value;
                return Ok(false);
            }
            OperationContext operations{runtime};
            return environment.load_binding(operations, start, binding, code.binding_names()[index],
                                            runtime.context_->strict(), allow_unresolvable,
                                            destination, receiver, span);
        }
        template <bool Slot = false>
        [[gnu::always_inline]] auto
        try_unary_call(Value &destination, const Value &callee, const Value &receiver,
                       const Value &input, rstd::uint64_t lookup, unsigned instructions,
                       bool append = false, Option<RealmId> *error_realm = nullptr) -> bool {
            if (runtime.heap_.collection_due()) [[unlikely]]
                return false;
            return runtime.heap_.try_linked_native(
                callee, [&](NativeFunction function, const Option<RealmId> &created_in,
                            const Option<NumericBuiltin> &numeric) {
                    const auto realm = created_in.is_some() ? *created_in : runtime.realm_id();
                    auto enter = [&](unsigned extra, auto write) {
                        // An inner tick is checked at the callee's depth.
                        if ((extra && (runtime.depth_ >= runtime.options_.max_depth ||
                                       runtime.options_.max_depth - runtime.depth_ <= 1)) ||
                            !runtime.owns_realm(realm) ||
                            !runtime.try_charge_steps(lookup + 1 + extra, instructions))
                            return false;
                        // A guarded primitive kernel cannot observe the depth or re-enter.
                        write();
                        return true;
                    };
                    if (numeric.is_some()) {
                        if constexpr (!Slot)
                            return false;
                        const auto call =
                            numeric->match_numbers(slice<Value>::from_raw_parts(&input, usize(1)));
                        if (call.is_none())
                            return false;
                        return enter(0, [&] {
                            DepthGuard depth(runtime);
                            destination.replace_Number(call->invoke());
                        });
                    }
                    if constexpr (!Slot) {
                        if (!append && function == NativeFunction::ArrayPush &&
                            runtime.depth_ + 1 < runtime.options_.max_depth &&
                            runtime.owns_realm(realm))
                            return runtime.try_mutate_array(
                                destination, function, receiver,
                                slice<Value>::from_raw_parts(&input, usize(1)), lookup + 1,
                                instructions);
                    }
                    bool malformed{};
                    const bool called =
                        builtins::try_unary_into(destination, function, receiver, input, append,
                                                 enter, Slot ? &malformed : nullptr);
                    if (malformed)
                        *error_realm = Some(RealmId(realm));
                    return called;
                });
        }
        [[gnu::noinline]] auto try_slot_call(Value &destination, const Value &callee,
                                             const Value &input, unsigned instructions)
            -> bytecode::SlotCall {
            using bytecode::SlotCall;
            // LoadSlotCall has a verified undefined receiver.
            const Value receiver;
            if (auto *link = calls.lookup(runtime, callee, receiver);
                link && !runtime.heap_.collection_due()) {
                auto arguments = slice<Value>::from_raw_parts(&input, usize(1));
                DirectReturn<> direct{runtime, destination, arguments, *link, instructions};
                if (direct.deliver() || direct.deliver_binding())
                    return SlotCall::Returned;
                if (runtime.context_->shares_call_scope(link->call_scope) &&
                    try_charge_instructions(instructions))
                    return SlotCall::Linked;
                return SlotCall::Miss;
            }
            Option<RealmId> error_realm;
            if (!try_unary_call<true>(destination, callee, receiver, input, 0, instructions, false,
                                      &error_realm))
                return SlotCall::Miss;
            // Create the exception after releasing the borrowed native link.
            if (error_realm.is_some()) [[unlikely]] {
                DepthGuard depth(runtime);
                PrimitiveNativeContext context{runtime, *error_realm, destination};
                builtins::uri::malformed(context);
                return SlotCall::Thrown;
            }
            return SlotCall::Returned;
        }
        auto call_linked(Value &callee, const Value &receiver, const Value &input, Span span)
            -> Result<bool, Diagnostic> {
            // No re-entry between accepting this link and publishing the argument window.
            auto arguments = slice<Value>::from_raw_parts(&input, usize(1));
            return runtime.call_linked_function(
                BytecodeCall{runtime, callee, receiver, arguments, span, *calls.last});
        }
        [[gnu::always_inline]] auto borrow_linked_property(const Value &base,
                                                           const bytecode::NamedProperty &property,
                                                           const Heap::NamedPropertyLink &link)
            -> Heap::BorrowedProperty {
            ObjectId prototype;
            rstd::uint64_t steps;
            const auto *object = runtime.named_property_target(base, property, prototype, steps);
            if (!object)
                return {};
            auto result = runtime.heap_.borrow_named_property(*object, link);
            result.steps += steps;
            return result;
        }
        [[gnu::always_inline]] auto
        try_load_linked_property(const Value &base, const bytecode::NamedProperty &property,
                                 const Heap::NamedPropertyLink &link, Value &destination,
                                 Value *receiver, rstd::uint64_t binding_steps) -> bool {
            const auto field = borrow_linked_property(base, property, link);
            if (!field.value || !try_charge_instructions(1, binding_steps + field.steps))
                return false;
            if (receiver)
                *receiver = base;
            destination = *field.value;
            return true;
        }
        struct UnaryInput {
            const Value *value;
            usize binding;
        };
        auto borrow_binding(const bytecode::Code &code, usize index)
            -> GlobalEnvironment::BorrowedBinding {
            auto &site = bytecode_links(code).binding(index);
            return linked_environment->borrow_in_scope(linked_scope, site);
        }
        auto try_unary_method(Value &destination, const bytecode::Code &code, usize field,
                              UnaryInput receiver, UnaryInput argument, bool append) -> bool {
            auto &sites = bytecode_links(code);
            auto read = [&](UnaryInput input) -> GlobalEnvironment::BorrowedBinding {
                if (input.value)
                    return {input.value, 0};
                return linked_environment->borrow_in_scope(linked_scope,
                                                           sites.binding(input.binding));
            };
            const auto base = read(receiver);
            if (!base.value)
                return false;
            const auto callee =
                borrow_linked_property(*base.value, code.named_property(field), sites.field(field));
            if (!callee.value)
                return false;
            const auto arg = read(argument);
            return arg.value &&
                   try_unary_call(destination, *callee.value, *base.value, *arg.value,
                                  base.steps + callee.steps + arg.steps, append ? 4 : 3, append);
        }
        auto try_load_slot_property(const Value &base, const bytecode::Code &code, usize field,
                                    Value &destination, Value *receiver) -> bool {
            return try_load_linked_property(base, code.named_property(field),
                                            bytecode_links(code).field(field), destination,
                                            receiver, 0);
        }
        [[gnu::always_inline]] auto try_load_binding(const bytecode::Code &code, usize binding,
                                                     Value &destination, Value *receiver,
                                                     const usize *field) -> bytecode::BindingLoad {
            using bytecode::BindingLoad;
            auto &sites = bytecode_links(code);
            const auto &site = sites.binding(binding);
            const auto linked = linked_environment->borrow_in_scope(linked_scope, site);
            if (!linked.value)
                return BindingLoad::Miss;
            if (field &&
                try_load_linked_property(*linked.value, code.named_property(*field),
                                         sites.field(*field), destination, receiver, linked.steps))
                return BindingLoad::Property;
            if (!try_charge_fused_steps(linked.steps))
                return BindingLoad::Miss;
            if (receiver && !field)
                receiver->replace_Undefined();
            destination = *linked.value;
            return BindingLoad::Value;
        }
        auto borrow_array_element(ObjectId base, double key) -> const Value * {
            return runtime.heap_.borrow_dense_array_element(base, key);
        }
        template <class Store>
        auto try_load_array_element(ObjectId base, double key, unsigned instructions, Store store)
            -> bool {
            if (runtime.remaining_steps_ <= instructions)
                return false;
            if (const auto *value = borrow_array_element(base, key)) {
                (void)runtime.try_charge_steps(1, instructions);
                store(*value);
                return true;
            }
            auto index = array_index(key);
            if (index.is_none())
                return false;
            auto result = runtime.heap_.read_typed_array_element(base, usize(*index));
            if (result.is_err())
                return false;
            auto value = result.unwrap();
            (void)runtime.try_charge_steps(1, instructions);
            store(value.is_some() ? rstd::move(*value) : Value{});
            return true;
        }
        auto load_property(Value &base, Value &key, Span span, bool for_call)
            -> Result<bool, Diagnostic> {
            auto store = property_destination(base, for_call ? &key : nullptr);
            if (base.is_Object() && key.is_Number() &&
                try_load_array_element(base.as_Object().id, key.as_Number().value, 0, store))
                return Ok(false);
            auto reference = property_reference(base, key);
            auto result = rstd_try(runtime.read_reference(reference, span));
            return Ok(finish_property_load(base, rstd::move(result), store));
        }
        auto load_named_property(Value &base, const bytecode::Code &code, usize index,
                                 Value *receiver) -> Result<bool, Diagnostic> {
            return runtime.read_named_property(base, code.named_property(index), receiver,
                                               bytecode_links(code).field(index));
        }
        [[gnu::noinline]] auto link_binary_call(Value &result, const Value &callee,
                                                const Value &first, const Value &second,
                                                const Value *receiver, unsigned instructions)
            -> bool {
            if (auto *link = receiver ? calls.lookup(runtime, callee, *receiver) : nullptr) {
                DirectReturn<BinaryInputs> call{
                    runtime, result, {{&first, &second}}, *link, instructions};
                if (!link->call.body->try_forward_numeric_pair(call, first.as_Number().value,
                                                               second.as_Number().value))
                    return false;
                ++runtime.bytecode_stats_.calls;
                return true;
            }
            return runtime.heap_.try_linked_numeric(
                callee, [&](const NumericBuiltin &numeric, const Option<RealmId> &created_in) {
                    const auto kernel = numeric.binary();
                    if (!common.pure(kernel))
                        return false;
                    const auto realm = created_in.is_some() ? *created_in : runtime.realm_id();
                    if (!runtime.try_charge_bytecode_call(realm, instructions))
                        return false;
                    binary_target = callee.as_Object().id;
                    result.replace_Number(
                        common.evaluate(kernel, first.as_Number().value, second.as_Number().value));
                    return true;
                });
        }
        inline auto try_binary_call(Value &result, const Value &callee, const Value &first,
                                    const Value &second, const Value *receiver = nullptr,
                                    unsigned instructions = 0) -> bool {
            if (runtime.heap_.collection_due() || !callee.is_Object())
                return false;
            if (!first.is_Number() || !second.is_Number())
                return receiver && try_return_pair(result, callee, *receiver, first, second,
                                                   instructions, InputStorage::Frame);
            // A resolved native target is immutable. The realm outlives this frame.
            const auto &target = callee.as_Object().id;
            const auto x = first.as_Number().value, y = second.as_Number().value;
            if (!target.heap || target != binary_target)
                return link_binary_call(result, callee, first, second, receiver, instructions);
            // Admission checks the current depth. Pure kernels cannot nest or re-enter.
            if (!runtime.try_charge_steps(1, instructions))
                return false;
            result.replace_Number(common.repeat(x, y));
            return true;
        }
        auto call_property(Value &callee, const Value &receiver, slice<Value> arguments, Span span,
                           const PropertyKey &key, bool &projected) -> Result<bool, Diagnostic> {
            if (!runtime.heap_.collection_due()) {
                Result<bool, Diagnostic> result = Ok(false);
                if (runtime.heap_.try_linked_native(
                        callee, [&](NativeFunction function, const Option<RealmId> &realm,
                                    const Option<NumericBuiltin> &numeric) {
                            if (numeric.is_some() || !is_generator_method(function))
                                return false;
                            ResultRead read{key, projected};
                            BytecodeCall call{runtime,   callee, receiver,
                                              arguments, span,   calls.replacement()};
                            result = call.primitive(function, realm, numeric, &read);
                            return true;
                        }))
                    return result;
            }
            return call(callee, receiver, arguments, span);
        }
        enum class InputStorage { Binding, Frame };
        [[gnu::noinline]] auto try_return_pair(Value &result, const Value &callee,
                                               const Value &receiver, const Value &left,
                                               const Value &right, unsigned instructions,
                                               InputStorage storage) -> bool {
            auto *link = calls.lookup(runtime, callee, receiver);
            // Only frame inputs keep their value when a nested call mutates a binding.
            if (!link ||
                (storage == InputStorage::Binding && link->call.body->requires_forwarded_call()))
                return false;
            return DirectReturn<BinaryInputs>{
                runtime, result, {{&left, &right}}, *link, instructions}
                .deliver();
        }
        auto try_loaded_pair(Value &callee, const Value &receiver, const Value &left,
                             const Value &right) -> bool {
            return try_return_pair(callee, callee, receiver, left, right, 1, InputStorage::Binding);
        }
        auto try_loaded_call(Value &callee, const Value &receiver, slice<Value> arguments) -> bool {
            auto *link = calls.lookup(runtime, callee, receiver);
            if (!link)
                return false;
            DirectReturn<> direct{runtime, callee, arguments, *link, 1};
            return direct.deliver() || direct.deliver_binding();
        }
        auto call(Value &callee, const Value &receiver, slice<Value> arguments, Span span)
            -> Result<bool, Diagnostic> {
            return runtime.call_bytecode(callee, receiver, arguments, span, calls);
        }
        auto construct(Value &callee, slice<Value> arguments, Span span)
            -> Result<bool, Diagnostic> {
            return runtime.construct_bytecode(callee, arguments, span);
        }
        auto call_eval(Value &callee, const Value &receiver, slice<Value> arguments, Span span)
            -> Result<bool, Diagnostic> {
            auto completion =
                rstd_try(runtime.is_realm_eval(callee)
                             ? runtime.perform_eval(argument_at(arguments, {}), true, span)
                             : runtime.invoke(callee, receiver, arguments, span));
            return Ok(finish_bytecode_call(callee, rstd::move(completion)));
        }
        void make_array(Value &slot, slice<Value> elements) {
            runtime.heap_.make_array_into(slot, id(runtime.realm().array_prototype()), elements)
                .unwrap();
        }
        void make_single(Value &slot, const JsString &key, const Value &value) {
            runtime.heap_.make_single_into(slot, id(runtime.realm().object_prototype()), key, value)
                .unwrap();
        }
        void make_object(Value &slot) {
            runtime.heap_.make_object_into(slot, Some(id(runtime.realm().object_prototype())))
                .unwrap();
        }
        void append_array(Value array, Value value) {
            runtime.append_array_literal(array, runtime.array_literal_length(array),
                                         rstd::move(value));
        }
        auto array_hole(Value array) -> Completion {
            return runtime.set_array_literal_length(array, runtime.array_literal_length(array) + 1);
        }
        template <class Append>
        auto spread_values(Value value, Span span, Append &&append)
            -> Result<Completion, Diagnostic> {
            OperationContext context{runtime};
            auto acquired = rstd_try(iteration::get(context, value, span));
            if (acquired.is_Abrupt())
                return Ok(rstd::move(acquired.as_Abrupt().completion));
            auto &iterator = acquired.as_Iterator().record;
            for (;;) {
                rstd_try(runtime.tick(span));
                auto next = rstd_try(iteration::step_value(context, iterator, span));
                if (next.abrupt() || next.value().is_none())
                    return Ok(rstd::move(next));
                append(*next.value());
            }
        }
        auto spread_array(Value array, Value iterable, Span span)
            -> Result<Completion, Diagnostic> {
            auto index = runtime.array_literal_length(array);
            return spread_values(rstd::move(iterable), span, [&](Value item) {
                runtime.append_array_literal(array, index++, rstd::move(item));
            });
        }
        auto to_property_key(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.to_property_key(rstd::move(value), span);
        }
        auto copy_properties(Value target, Value source, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.copy_literal_properties(rstd::move(target), rstd::move(source), span);
        }
        template <class Project>
        auto try_literal_call(Value &callee, const Value &receiver, usize argument,
                              unsigned instructions, Project project) -> bool {
            if (!can_repeat_locally())
                return false;
            auto *link = calls.lookup(runtime, callee, receiver);
            if (!link)
                return false;
            return link->call.body->try_forward_argument_field(
                argument, [&](const PropertyKey &key, rstd::uint64_t body) {
                    if (!key.is_string())
                        return false;
                    // Charge the call, property access and one own-property lookup.
                    rstd::uint64_t steps = 3;
                    const auto *result = project(key.string(), steps);
                    DirectReturn<> direct{runtime, callee, {}, *link, instructions};
                    if (!result || !direct.charge_return(steps, body))
                        return false;
                    callee = *result;
                    ++runtime.bytecode_stats_.calls;
                    return true;
                });
        }
        void define_initial_fields(const Value &object, const Rc<LiteralLayout> &layout,
                                   slice<const Value *> values) {
            runtime.heap_.define_initial_fields(object.as_Object().id, layout, values).unwrap();
        }
        void define_initial_field(const Value &object, const JsString &name, const Value &value,
                                  unsigned count) {
            runtime.heap_.define_initial_field(object.as_Object().id, name, value, count).unwrap();
        }
        void define_literal_property(const Value &object, const Value &key, Value &&value,
                                     bool prototype) {
            runtime.define_literal_property(object, key, rstd::move(value), prototype);
        }
        auto define_literal_method(const Script &script, ExpressionId method, Value object,
                                   Value key) -> Completion {
            auto function = script.expression(method).data.as_Function().function;
            return runtime.define_method(script, function, object.as_Object().id,
                                         PropertyKey::from_value(key), true);
        }
        auto append_template(Value prefix, Value input, const JsString &suffix, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.append_template(rstd::move(prefix), rstd::move(input), suffix, span);
        }
        auto regexp_literal(const Script &script, ExpressionId site) -> Value {
            return runtime.regexp_literal(script.expression(site).data);
        }
        auto template_object(const Script &script, ExpressionId site) -> Result<Value, Diagnostic> {
            return Ok(rstd_try(runtime.template_object(script, site)).value());
        }
        auto tail_call(Value callee, Value receiver, slice<Value> arguments, Span span)
            -> Result<Completion, Diagnostic> {
            if (!transfer)
                return Err(Diagnostic{DiagnosticKind::HostError, span,
                                      "tail call requires a function body"_str});
            auto checked = runtime.check_tail_call(callee);
            if (checked.abrupt())
                return Ok(rstd::move(checked));
            auto copy = Vec<Value>::with_capacity(arguments.len());
            for (const auto &value : arguments)
                copy.push(Value(value));
            *transfer = Some(CallRequest{rstd::move(callee), rstd::move(receiver), rstd::move(copy),
                                         span, Some(runtime.realm_id())});
            return Ok(Completion::normal());
        }
        auto tick(const Span &span) -> Result<rstd::empty, Diagnostic> {
            return runtime.tick(span, StepKind::Instruction);
        }
        auto tick_fused_step(Span span) -> Result<rstd::empty, Diagnostic> {
            return runtime.tick(span);
        }
        auto try_charge_fused_steps(rstd::uint64_t count) -> bool {
            return runtime.try_charge_steps(count);
        }
        [[gnu::always_inline]] auto try_charge_instructions(rstd::uint64_t count,
                                                            rstd::uint64_t folded = 0) -> bool {
            return runtime.try_charge_steps(folded, count);
        }
        auto uninitialized_local(const JsString &name) -> Completion {
            return runtime.binding_error(binding_failure(BindingError::Uninitialized, name));
        }
        auto immutable_local(const JsString &name) -> Completion {
            return runtime.binding_error(binding_failure(BindingError::Immutable, name));
        }
        auto unary(UnaryOperator op, Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.unary(op, rstd::move(value), span);
        }
        auto binary(Punctuator op, Value left, Value right, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.binary(op, rstd::move(left), rstd::move(right), span);
        }
        auto relation(RelationalOperator op, Value left, Value right, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.relation(op, rstd::move(left), rstd::move(right), span);
        }
        auto to_numeric(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.to_numeric(rstd::move(value), span);
        }
        auto update_numeric(const Value &value, bool increment) -> Value {
            return operators::update_numeric(value, increment);
        }
        auto get_iterator(Value value, bool async, Span span)
            -> Result<IteratorRecordResult, Diagnostic> {
            return runtime.iterator_record(rstd::move(value), async, span);
        }
        auto iterator_step(IteratorRecordData &data, Span span) -> Result<Completion, Diagnostic> {
            return runtime.iterator_step(data, span);
        }
        auto close_iterator(IteratorRecordData &data, Completion completion, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.close_iterator(data, rstd::move(completion), span);
        }
        auto async_iterator_next(IteratorRecordData &record, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.async_iterator_next(record, span);
        }
        auto async_iterator_value(Value result, Span span) -> Result<Completion, Diagnostic> {
            return runtime.async_iterator_value(rstd::move(result), span);
        }
        auto close_async_iterator(IteratorRecordData &record, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.close_async_iterator(record, span);
        }
        auto add_resource(Value &stack, Value input, bool async_stack, bool async, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.add_resource(stack, rstd::move(input), async_stack, async, span);
        }
        auto dispose_resources(Value stack, const Completion &feedback, Span span)
            -> Result<Completion, Diagnostic> {
            OperationContext context{runtime};
            return builtins::resource::dispose_resources(context, stack, feedback, span);
        }
        auto finish_async_iterator_close(Completion result, Completion pending) -> Completion {
            return runtime.finish_async_iterator_close(rstd::move(result), rstd::move(pending));
        }
        template <class IteratorState>
        auto delegate(IteratorState &state, Completion received, Span span)
            -> Result<IteratorDelegationResult, Diagnostic> {
            return runtime.delegate(state, rstd::move(received), span);
        }
    };

    struct SynchronousFrame {
        Runtime &runtime;
        bytecode::Frame::Buffer &buffer;
        bytecode::Frame &frame;

        SynchronousFrame(Runtime &runtime, bytecode::Frame::Buffer &buffer,
                         const bytecode::Code &code)
            : runtime(runtime), buffer(buffer), frame(buffer.acquire(code)) {
            ++runtime.frame_stack_.count;
        }

        ~SynchronousFrame() {
            --runtime.frame_stack_.count;
            buffer.release();
        }
    };
    [[gnu::always_inline]] auto
    run_bytecode(const bytecode::Code &code, slice<Value> arguments,
                 const BytecodeBindings *bindings, Option<CallRequest> *transfer,
                 Value *caller_slot = nullptr, const OrdinaryLink *link = nullptr)
        -> Result<Completion, Diagnostic> {
        // The outermost synchronous invocation registers the whole live prefix once.
        const auto depth = frame_stack_.count;
        if (depth != 0 && depth < frame_buffer_limit) [[likely]]
            return run_in_buffer(frame_stack_.buffers[depth], frame_stack_.links[depth], code,
                                 arguments, bindings, transfer, caller_slot, link);
        if (depth == 0) {
            auto roots = heap_.retain_active(frame_stack_);
            auto result = run_in_buffer(frame_stack_.buffers[0], frame_stack_.links[0], code,
                                        arguments, bindings, transfer, caller_slot, link);
            for (auto &entry : frame_stack_.links) {
                entry.first = None();
                entry.second = None();
            }
            return result;
        }
        bytecode::Frame::Buffer overflow;
        auto roots = heap_.retain_active(overflow);
        CallLinks local;
        return run_in_buffer(overflow, local, code, arguments, bindings, transfer, caller_slot,
                             link);
    }
    [[gnu::always_inline]] auto
    run_in_buffer(bytecode::Frame::Buffer &buffer, CallLinks &calls, const bytecode::Code &code,
                  slice<Value> arguments, const BytecodeBindings *bindings,
                  Option<CallRequest> *transfer, Value *caller_slot, const OrdinaryLink *link)
        -> Result<Completion, Diagnostic> {
        rstd_try(check_agent({}));
        SynchronousFrame activation(*this, buffer, code);
        auto &frame = activation.frame;
        if (caller_slot)
            frame.bind_call_parameters(arguments);
        else
            frame.bind_parameters(arguments);
        heap_.collect_if_needed();
        // A pending finally must see the return completion before the caller sees its value.
        BytecodeContext context{*this, bindings, transfer, calls,
                                code.handlers().is_empty() ? caller_slot : nullptr};
        if (link && link->environment) {
            context.links = link->sites;
            context.linked_environment = link->environment;
            context.linked_start = link->start;
            context.linked_scope = link->scope;
        }
        ++bytecode_stats_.calls;
        if (!code.has_binding_context())
            return frame.run(context);
        return run_binding_frame(frame, context);
    }
    auto run_binding_frame(bytecode::Frame &frame, BytecodeContext &context)
        -> Result<Completion, Diagnostic> {
        EnvironmentGuard lexical(*context_);
        for (;;) {
            auto result = rstd_try(frame.run(context));
            if (frame.has_binding()) {
                auto bound = rstd_try(drive_bindings(frame.take_binding()));
                frame.resume_binding(rstd::move(bound));
            } else if (frame.has_class()) {
                auto value = rstd_try(
                    drive_interpreter(InterpreterExecution(ClassExecution(frame.take_class()))));
                frame.resume_class(rstd::move(value));
            } else
                return Ok(rstd::move(result));
        }
    }

    auto evaluate_bytecode_body(const bytecode::Code &code, slice<Value> arguments,
                                const BytecodeBindings *bindings, Option<CallRequest> *transfer)
        -> Result<Completion, Diagnostic> {
        auto result = rstd_try(run_bytecode(code, arguments, bindings, transfer));
        if (result.kind() == CompletionKind::Return)
            return Ok(Completion::normal(rstd::move(result).take_value()));
        return Ok(rstd::move(result));
    }
    auto evaluate_script_body(const Script &script, bool eval = false)
        -> Result<Completion, Diagnostic> {
        // A nested eval can have different lexical conflicts even for the same source.
        auto blocked = realm().environment().instantiate_block_functions(
            script.block_function_vars(), context_->lexical().value(),
            context_->variable() ? Some(context_->variable()->value()) : None<EnvironmentId>(),
            eval);
        struct Restore {
            slice<JsString> &current, previous;
            ~Restore() { current = previous; }
        } restore{blocked_block_functions_, blocked_block_functions_};
        blocked_block_functions_ = blocked.as_slice();
        if (options_.bytecode) {
            auto prepared = rstd_try(prepare_bytecode(script, None()));
            if (prepared.is_some()) {
                ++bytecode_stats_.script_calls;
                return evaluate_bytecode_body(**prepared, {}, nullptr, nullptr);
            }
            rstd_try(bytecode_fallback(script, None()));
        }
        return drive_statements(StatementExecution::script(script, context_->snapshot()));
    }

    auto can_bind_identifier() const -> bool {
        return depth_ < options_.max_depth &&
               options_.max_depth - depth_ > BindingExecution::simple_parameter_depth &&
               !heap_.collection_due();
    }
    auto try_charge_simple_parameters(usize length, rstd::uint64_t instructions = 0,
                                      rstd::uint64_t extra = 0) -> bool {
        const auto count = length.to_primitive();
        constexpr auto cost = BindingExecution::simple_parameter_steps;
        return can_bind_identifier() && count <= (~rstd::uint64_t(0) - extra) / cost &&
               try_charge_steps(count * cost + extra, instructions);
    }
    auto needs_arguments_object(const FunctionInfo &function) const -> bool {
        return !is_arrow(function.kind) &&
               (!options_.bytecode || !options_.optimize_bytecode || function.may_use_arguments);
    }
    auto can_initialize_simple_parameters(const FunctionInfo &function) const -> bool {
        return options_.bytecode && options_.optimize_bytecode &&
               function.can_bind_parameters_directly();
    }
    auto initialize_parameters(const Script &script, const FunctionInfo &function,
                               const Value &callee, slice<Value> arguments)
        -> Result<Completion, Diagnostic> {
        if (!context_->strict() && function.has_parameter_expressions)
            context_
                ->set_lexical(heap_.make_environment(Some(context_->lexical().value())).unwrap())
                .unwrap();
        auto parameters = context_->lexical().value();
        if (can_initialize_simple_parameters(function) &&
            try_charge_simple_parameters(function.parameter_names.len())) {
            if (!function.parameter_names.is_empty())
                heap_
                    .initialize_simple_parameters(parameters, function.parameter_names.as_slice(),
                                                  arguments)
                    .unwrap();
            return Ok(Completion::normal());
        }
        for (const auto &parameter : function.parameter_names) {
            if (!heap_.has_binding(parameters, parameter.name).unwrap()) {
                heap_.create_binding(parameters, JsString(parameter.name), true).unwrap();
                if (function.simple_parameters)
                    heap_.initialize_binding(parameters, parameter.name, Value{}).unwrap();
            }
        }
        const auto &scope = script.scope(function.scope);
        if (needs_arguments_object(function)) {
            auto arguments_name = string("arguments"_str);
            bool arguments_needed = !heap_.has_binding(parameters, arguments_name).unwrap();
            if (!function.has_parameter_expressions) {
                for (const auto &declaration : scope.functions)
                    if (declaration.name == arguments_name)
                        arguments_needed = false;
                for (const auto &declaration : scope.lexical_names)
                    if (declaration.name == arguments_name)
                        arguments_needed = false;
            }
            if (arguments_needed) {
                auto object = heap_
                                  .make_arguments(arguments, function.parameter_names.as_slice(),
                                                  !context_->strict() && function.simple_parameters
                                                      ? Some(parameters)
                                                      : None(),
                                                  callee, realm().throw_type_error().value(),
                                                  id(realm().object_prototype()),
                                                  realm().array_values().value())
                                  .unwrap();
                heap_
                    .create_binding(parameters, JsString(arguments_name), !context_->strict(),
                                    context_->strict())
                    .unwrap();
                heap_.initialize_binding(parameters, arguments_name, object.value()).unwrap();
            }
        }
        for (usize i{}; i < function.parameters.len(); ++i) {
            const auto &parameter = function.parameters[i];
            Value value = argument_at(arguments, i);
            if (parameter.rest) {
                auto array = heap_.make_array(0, Some(id(realm().array_prototype()))).unwrap();
                for (auto j = i; j < arguments.len(); ++j) {
                    rstd_try(tick(parameter.span));
                    (void)heap_
                        .define_data_property(
                            id(array),
                            {number::to_string(static_cast<double>((j - i).to_primitive())),
                             arguments[j]})
                        .unwrap();
                }
                value = array.value();
            }
            if (function.simple_parameters && options_.bytecode && options_.optimize_bytecode &&
                can_bind_identifier()) {
                const auto *name = script.binding_identifier(parameter.pattern);
                if (name && try_charge_steps(BindingExecution::simple_parameter_steps)) {
                    heap_.set_binding(parameters, *name, rstd::move(value), context_->strict())
                        .unwrap();
                    continue;
                }
            }
            auto initialized = rstd_try(drive_bindings(
                BindingRequest{script, parameter.pattern, context_->snapshot(), value,
                               !function.simple_parameters, None(), parameter.initializer}));
            if (initialized.abrupt())
                return Ok(rstd::move(initialized));
        }
        return Ok(Completion::normal());
    }
    auto initialize_function_bindings(const Script &script, const FunctionInfo &function,
                                      const Value &callee, slice<Value> arguments)
        -> Result<Completion, Diagnostic> {
        auto initialized = rstd_try(initialize_parameters(script, function, callee, arguments));
        if (initialized.abrupt())
            return Ok(rstd::move(initialized));
        const auto &scope = script.scope(function.scope);
        auto parameters = context_->lexical().value();
        if (function.has_parameter_expressions) {
            context_->set_lexical(heap_.make_environment(Some(parameters)).unwrap()).unwrap();
            context_->set_variable(Some(EnvironmentRoot(context_->lexical()))).unwrap();
        }
        auto variables = context_->lexical().value();
        for (const auto &declaration : scope.var_names) {
            if (heap_.has_binding(variables, declaration.name).unwrap())
                continue;
            Value initial;
            bool function_name = false;
            for (const auto &candidate : scope.functions)
                if (candidate.name == declaration.name)
                    function_name = true;
            if (function.has_parameter_expressions && !function_name &&
                heap_.has_binding(parameters, declaration.name).unwrap())
                initial = heap_.get_binding(parameters, declaration.name).unwrap();
            heap_.create_binding(variables, JsString(declaration.name), true).unwrap();
            heap_.initialize_binding(variables, declaration.name, rstd::move(initial)).unwrap();
        }
        if (context_->strict())
            realm().environment().create_lexical_bindings(variables, scope);
        else
            context_->set_lexical(realm().environment().enter(scope, variables)).unwrap();
        instantiate_functions(script, scope, variables).unwrap();
        return Ok(Completion::normal());
    }
    static auto constructor_result(Completion result, const Value &receiver) -> Completion {
        if (result.abrupt() || result.value()->is_Object())
            return result;
        return Completion::normal(receiver);
    }
    auto construct_bytecode(Value &callee, slice<Value> arguments, Span span)
        -> Result<bool, Diagnostic> {
        // Construct keeps the callee and argument window traced until completion.
        auto fallback = [&]() -> Result<bool, Diagnostic> {
            auto result = rstd_try(invoke_constructor(callee, callee, arguments, span));
            return Ok(finish_bytecode_call(callee, rstd::move(result)));
        };
        if (!options_.bytecode || !options_.optimize_bytecode || heap_.collection_due())
            return fallback();
        if (arguments.len() == usize(1) && arguments[usize()].is_Number() &&
            depth_ + 1 < options_.max_depth && !call_stack_full()) {
            // The intrinsic Date constructor has a non-writable, non-configurable prototype.
            if (heap_.try_linked_native(callee, [&](NativeFunction function, const auto &owner,
                                                    const auto &) {
                    return function == NativeFunction::Date &&
                           (owner.is_none() || *owner == realm_id()) && try_charge_steps(3);
                })) {
                auto time = date::time_clip(arguments[usize()].as_Number().value);
                auto prototype = id(realm().date_prototype());
                callee.replace_Object(heap_.allocate_date(time, Some(prototype)).unwrap());
                return Ok(false);
            }
        }
        const auto *code = heap_.borrow_ordinary_constructor(callee);
        if (!code || !code->bytecode)
            return fallback();
        auto *value = heap_
                          .borrow_own_ordinary_data_value(callee.as_Object().id,
                                                          function_prototype_key_.string(),
                                                          constructor_prototype_slot_)
                          .unwrap();
        if (!value || !value->is_Object() || !try_charge_steps(2))
            return fallback();
        // Initialization cannot collect or run JS. Register the receiver before any fallback.
        Value receiver;
        heap_.make_object_into(receiver, Some(ObjectId(value->as_Object().id))).unwrap();
        const auto caller_realm = realm_id();
        const auto target_realm = code->realm.is_some() ? *code->realm : caller_realm;
        const auto call = code->bytecode->retained_call(code->script, code->function,
                                                        options_.optimize_bytecode, receiver);
        const bool prepared = call.body && !call.body->needs_function_environment() &&
                              !heap_.collection_due() && owns_function_script(*code) &&
                              try_charge_bytecode_call(target_realm);
        if (prepared) {
            DepthGuard depth(*this);
            if (call.body->try_initialize_receiver(
                    arguments,
                    [&](usize index, const Value &value, rstd::uint64_t instructions,
                        unsigned folded) {
                        auto links = realm(target_realm).bytecode_links(*call.body);
                        return try_initialize_field(receiver.as_Object().id,
                                                    links.get()->field(index), value, instructions,
                                                    folded);
                    },
                    [&](const Rc<LiteralLayout> &layout, slice<const Value *> inputs, auto index,
                        rstd::uint64_t instructions, unsigned folded) {
                        auto links = realm(target_realm).bytecode_links(*call.body);
                        return try_initialize_fields(receiver.as_Object().id, *links.get(), layout,
                                                     inputs, index, instructions, folded);
                    })) {
                ++bytecode_stats_.calls;
                callee = rstd::move(receiver);
                return Ok(false);
            }
        }
        auto root = heap_.root(receiver).unwrap();
        Option<CallRequest> transfer;
        auto execute = [&]() -> Result<Completion, Diagnostic> {
            if (!prepared)
                return invoke(callee, receiver, arguments, span, callee);
            DepthGuard depth(*this);
            BytecodeBindings bindings{receiver, callee};
            if (!call.body->has_binding_context() &&
                context_->match_call_scope(*code, target_realm, call.strict))
                return evaluate_bytecode_body(*call.body, arguments, &bindings, &transfer);
            ContextGuard restore(*this,
                                 Some(RootedExecutionContext(heap_.root(code->environment).unwrap(),
                                                             Some(RealmId(target_realm)))));
            rstd_try(set_function_context(*code, code->script.function(code->function)));
            return evaluate_bytecode_body(*call.body, arguments, &bindings, &transfer);
        };
        auto result = rstd_try(execute());
        if (transfer.is_some())
            result = rstd_try(invoke_view(transfer->view(caller_realm), Value{}, nullptr));
        return Ok(finish_bytecode_call(callee, constructor_result(rstd::move(result), receiver)));
    }
    auto invoke_constructor(Value callee, Value new_target, slice<Value> arguments, Span span)
        -> Result<Completion, Diagnostic> {
        rstd_try(tick(span));
        if (!heap_.is_constructor(callee).unwrap() || !heap_.is_constructor(new_target).unwrap())
            return Ok(type_error("value is not a constructor"_str));
        auto snapshot = heap_.proxy(callee.as_Object().id).unwrap();
        if (snapshot.is_some()) {
            DepthGuard depth(*this);
            OperationContext context{*this};
            return proxy_operations::call(context, *snapshot, Value{}, arguments, new_target, span);
        }
        auto target = heap_.callable(callee.as_Object().id).unwrap().unwrap();
        if (target.is_Bound()) {
            DepthGuard depth(*this);
            const auto &code = target.as_Bound().code;
            auto combined = bound_arguments(code, arguments);
            return invoke_constructor(code.target(),
                                      same_value(new_target, callee) ? code.target() : new_target,
                                      combined.as_slice(), span);
        }
        if (target.is_Native())
            return invoke(callee, Value{}, arguments, span, new_target);
        const auto &code = target.as_ECMAScript().code;
        bool default_constructor =
            code.script.function(code.function).kind == FunctionKind::DefaultClassConstructor;
        if (code.constructor_kind == ConstructorKind::Derived) {
            if (!default_constructor)
                return invoke(callee, Value{}, arguments, span, new_target);
            ContextGuard restore(*this);
            rstd_try(enter_function_realm(callee.as_Object().id, span));
            rstd_try(enter_function_script(code));
            DepthGuard depth(*this);
            auto parent = heap_.prototype(callee.as_Object().id).unwrap();
            if (parent.is_none())
                return Ok(type_error("super constructor is not a constructor"_str));
            auto result =
                rstd_try(invoke_constructor(Value::Object(*parent), new_target, arguments, span));
            if (result.abrupt())
                return Ok(rstd::move(result));
            return initialize_instance_elements(*result.value(), callee.as_Object().id, span);
        }
        OperationContext operations{*this};
        auto prototype = rstd_try(builtins::prototype_from_constructor(
            operations, new_target, builtins::PrototypeIntrinsic::Object, span));
        if (prototype.abrupt())
            return Ok(rstd::move(prototype));
        auto prototype_id = prototype.value()->as_Object().id;
        auto receiver = heap_.make_object(Some(prototype_id)).unwrap();
        if (default_constructor) {
            ContextGuard restore(*this);
            rstd_try(enter_function_realm(callee.as_Object().id, span));
            rstd_try(enter_function_script(code));
            return initialize_instance_elements(receiver.value(), callee.as_Object().id, span);
        }
        auto result = rstd_try(invoke(callee, receiver.value(), arguments, span, new_target));
        return Ok(constructor_result(rstd::move(result), receiver.value()));
    }
    auto evaluate(const Script &script, ExpressionId expression) -> Result<Completion, Diagnostic> {
        auto result = rstd_try(
            drive_expressions(ExpressionExecution(script, expression, context_->snapshot())));
        return get_operand(result, script.expression(expression).span);
    }
    auto append_template(Value prefix, Value input, const JsString &suffix, Span span)
        -> Result<Completion, Diagnostic> {
        auto converted = rstd_try(to_string(rstd::move(input), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto string = prefix.as_String().value.concat(converted.value()->as_String().value);
        return Ok(Completion::normal(Value::String(string.concat(suffix))));
    }
    auto template_object(const Script &script, ExpressionId site) -> Result<Root, Diagnostic> {
        auto cached = realm().template_object(script, site);
        if (cached.is_some())
            return Ok(rstd::move(*cached));
        const auto &expression = script.expression(site);
        const auto &parts = expression.data.as_Template().parts;
        auto size = static_cast<rstd::uint32_t>(parts.len().to_primitive());
        auto cooked = heap_.make_array(size, Some(id(realm().array_prototype()))).unwrap();
        auto raw = heap_.make_array(size, Some(id(realm().array_prototype()))).unwrap();
        for (usize i; i < parts.len(); ++i) {
            rstd_try(tick(expression.span));
            auto key = number::to_string(static_cast<double>(i.to_primitive()));
            (void)heap_
                .define_data_property(id(raw),
                                      {key, Value::String(parts[i].raw), false, true, false})
                .unwrap();
            (void)heap_
                .define_data_property(
                    id(cooked),
                    {key, parts[i].cooked.is_some() ? Value::String(*parts[i].cooked) : Value{},
                     false, true, false})
                .unwrap();
        }
        (void)heap_.define_own_property(id(raw), string("length"_str), {.writable = Some(false)})
            .unwrap();
        heap_.prevent_extensions(id(raw)).unwrap();
        (void)heap_
            .define_data_property(id(cooked), {string("raw"_str), raw.value(), false, false, false})
            .unwrap();
        (void)heap_.define_own_property(id(cooked), string("length"_str), {.writable = Some(false)})
            .unwrap();
        heap_.prevent_extensions(id(cooked)).unwrap();
        realm().cache_template(script, site, cooked);
        return Ok(rstd::move(cooked));
    }
    auto unary(UnaryOperator op, Value value, Span span) -> Result<Completion, Diagnostic> {
        switch (op) {
        case UnaryOperator::Delete:
            return Ok(Completion::normal(Value::Boolean(true)));
        case UnaryOperator::Void:
            return Ok(Completion::normal(Value{}));
        case UnaryOperator::Not:
            return Ok(Completion::normal(Value::Boolean(!value.to_boolean())));
        case UnaryOperator::Plus:
            return to_number(value, span);
        case UnaryOperator::Minus:
        case UnaryOperator::BitNot: {
            auto converted = rstd_try(to_numeric(value, span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            if (converted.value()->is_BigInt()) {
                const auto &bigint = converted.value()->as_BigInt().value;
                if (op == UnaryOperator::Minus)
                    return Ok(Completion::normal(Value::BigInt(bigint.negate())));
                return Ok(Completion::normal(Value::BigInt(bigint.bit_not())));
            }
            double number = converted.value()->as_Number().value;
            if (op == UnaryOperator::Minus)
                return Ok(Completion::normal(Value::Number(-number)));
            auto bits = ~number::to_uint32(number);
            return Ok(Completion::normal(Value::Number(number::int32_from_bits(bits))));
        }
        case UnaryOperator::TypeOf: {
            ref<str> type = "undefined"_str;
            switch (value.tag()) {
            case Value::Tag::Undefined:
                break;
            case Value::Tag::Null:
                type = "object"_str;
                break;
            case Value::Tag::Object:
                if (!value.is_html_dda())
                    type = heap_.is_callable(value).unwrap() ? "function"_str : "object"_str;
                break;
            case Value::Tag::Number:
                type = "number"_str;
                break;
            case Value::Tag::BigInt:
                type = "bigint"_str;
                break;
            case Value::Tag::Symbol:
                type = "symbol"_str;
                break;
            case Value::Tag::String:
                type = "string"_str;
                break;
            case Value::Tag::Boolean:
                type = "boolean"_str;
                break;
            }
            return Ok(Completion::normal(Value::String(string(type))));
        }
        }
        rstd::unreachable();
    }
    auto invalid_assignment() -> Completion {
        return intrinsic_error(realm().reference_error_prototype(),
                               "invalid assignment target"_str);
    }
    auto regexp_literal(const ExpressionData &data) -> Value {
        return heap_.make_regexp(data.as_RegExp().program, Some(id(realm().regexp_prototype())))
            .unwrap()
            .value();
    }
    auto evaluate_leaf(const Script &script, ExpressionId expression, const Option<JsString> &name)
        -> Result<Completion, Diagnostic> {
        const auto &data = script.expression(expression).data;
        switch (data.tag()) {
        case ExpressionData::Tag::InvalidAssignment:
            return Ok(invalid_assignment());
        case ExpressionData::Tag::Literal:
            return Ok(Completion::normal(data.as_Literal().value));
        case ExpressionData::Tag::RegExp:
            return Ok(Completion::normal(regexp_literal(data)));
        case ExpressionData::Tag::ImportMeta:
            return import_meta(script.expression(expression).span);
        case ExpressionData::Tag::Function: {
            auto root = make_function_expression(nullptr, script_bytecode(script),
                                                 data.as_Function().function, name);
            return Ok(Completion::normal(root.unwrap().value()));
        }
        case ExpressionData::Tag::This:
            return Ok(this_value());
        case ExpressionData::Tag::NewTarget:
            return Ok(Completion::normal(current_new_target()));
        default:
            rstd::panic("compound expression requires an execution frame");
        }
    }

    auto check_agent(Span span) const -> Result<rstd::empty, Diagnostic> {
        if (stack_exhausted()) [[unlikely]]
            return Err(
                Diagnostic{DiagnosticKind::ResourceLimit, span, "native stack quota exceeded"_str});
        if (agent_.control.is_some() && agent_.control->stop_requested())
            return Err(
                Diagnostic{DiagnosticKind::HostError, span, "Agent execution was stopped"_str});
        return Ok(rstd::empty{});
    }
    auto tick(Span span, StepKind kind = StepKind::Operation) -> Result<rstd::empty, Diagnostic> {
        rstd_try(check_agent(span));
        auto &balance = agent_.control.is_some() ? paused_steps_ : remaining_steps_;
        if (balance == 0 || depth_ >= options_.max_depth)
            return Err(
                Diagnostic{DiagnosticKind::ResourceLimit, span, "execution limit exceeded"_str});
        --balance;
        if (kind == StepKind::Operation)
            ++non_instruction_steps_;
        return Ok(rstd::empty{});
    }
    [[gnu::always_inline]] auto try_charge_steps(rstd::uint64_t operations,
                                                 rstd::uint64_t instructions = 0) -> bool {
        if (operations > ~rstd::uint64_t(0) - instructions)
            return false;
        const auto count = operations + instructions;
        if (count == 0)
            return agent_.control.is_none() && depth_ < options_.max_depth;
        if (count > remaining_steps_)
            return false;
        remaining_steps_ -= count;
        non_instruction_steps_ += operations;
        return true;
    }
    auto tick_many(Span span, rstd::uint64_t count) -> Result<rstd::empty, Diagnostic> {
        if (agent_.control.is_some()) {
            for (rstd::uint64_t i{}; i < count; ++i)
                rstd_try(tick(span));
        } else if (count != 0) {
            if (count > remaining_steps_) {
                non_instruction_steps_ += remaining_steps_;
                remaining_steps_ = 0;
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span,
                                      "execution limit exceeded"_str});
            }
            remaining_steps_ -= count;
            non_instruction_steps_ += count;
        }
        return Ok(rstd::empty{});
    }
    auto copy_block_function(const JsString &name, bool script, Span span)
        -> Result<Completion, Diagnostic> {
        if (script)
            for (const auto &blocked : blocked_block_functions_)
                if (blocked == name)
                    return Ok(Completion::normal());
        auto value = heap_.get_binding(context_->lexical().value(), name);
        if (value.is_err())
            return Err(Diagnostic{DiagnosticKind::HostError, span, "missing block function"_str});
        if (context_->variable()) {
            auto stored =
                heap_.set_binding(context_->variable()->value(), name, value.unwrap(), false);
            if (stored.is_err())
                return Ok(
                    binding_error(binding_failure(stored.unwrap_err().as_Binding().value, name)));
        } else {
            auto global = global_object();
            auto stored = rstd_try(set_property(global.as_Object().id, PropertyKey(name),
                                                value.unwrap(), global, span));
            if (stored.abrupt())
                return Ok(rstd::move(stored));
        }
        return Ok(Completion::normal());
    }
    auto execute_atomic(const Script &script, StatementId statement_id)
        -> Result<Completion, Diagnostic> {
        const auto &statement = script.statement(statement_id);
        const auto &data = statement.data;
        switch (data.tag()) {
        case StatementData::Tag::Empty:
            return Ok(Completion::normal());
        case StatementData::Tag::Break:
            return Ok(Completion::break_(data.as_Break().target.is_some()
                                             ? Some(JsString(*data.as_Break().target))
                                             : None()));
        case StatementData::Tag::Continue:
            return Ok(Completion::continue_(data.as_Continue().target.is_some()
                                                ? Some(JsString(*data.as_Continue().target))
                                                : None()));
        case StatementData::Tag::Function: {
            const auto &fn = script.function(data.as_Function().function);
            if (fn.block_binding == BlockBinding::None)
                return Ok(Completion::normal());
            return copy_block_function(*fn.name, fn.block_binding == BlockBinding::Script,
                                       statement.span);
        }
        default:
            rstd::panic("compound statement requires execution frames");
        }

        rstd::unreachable();
    }

    struct ExecutionActivation : ContextGuard {
        unsigned depth;
        ExecutionActivation(Runtime &rt, RootedExecutionContext next, unsigned additional)
            : ContextGuard(rt, Some(rstd::move(next))), depth(rt.depth_) {
            rt.set_depth(depth + additional);
        }
        ExecutionActivation(ExecutionActivation &&) = default;
        ~ExecutionActivation() {
            if (runtime)
                runtime->set_depth(depth);
        }
    };
    void initialize_name(EnvironmentId environment, const JsString &name, Value value) {
        heap_.initialize_binding(environment, name, value).unwrap();
    }
    struct ExecutionAdapter {
        Runtime &runtime;
        void collect_if_needed() { runtime.heap_.collect_if_needed(); }
        template <class State> auto retain(const State &state) -> ScopedRoots {
            return runtime.heap_.retain_scoped(state);
        }
        template <class Frames> auto retain_frames(const Frames &frames) -> ActiveRoots {
            return runtime.heap_.retain_active(frames);
        }
        auto advance_bytecode(bytecode::Execution &state) -> Result<Completion, Diagnostic> {
            if (auto error = activation_error(state.context(), 0, state.span()); error.is_some()) {
                error->set_source(state.source());
                return Err(rstd::move(*error));
            }
            ContextGuard active(runtime, state);
            auto roots = runtime.heap_.retain_active(state);
            collect_if_needed();
            if (!state.started()) {
                ++runtime.bytecode_stats_.calls;
                if (state.script_body())
                    ++runtime.bytecode_stats_.script_calls;
            } else if (state.resuming())
                ++runtime.bytecode_stats_.resumptions;
            CallLinks local;
            BytecodeContext context{runtime, nullptr, nullptr, local};
            auto result = rstd_try(state.run(context));
            if (state.script_body() && result.kind() == CompletionKind::Return)
                return Ok(Completion::normal());
            return Ok(rstd::move(result));
        }
        auto activation_error(const ExecutionContext &context, unsigned depth, Span span)
            -> Option<Diagnostic> {
            if (depth > runtime.options_.max_depth ||
                runtime.depth_ > runtime.options_.max_depth - depth)
                return Some(Diagnostic{DiagnosticKind::ResourceLimit, span,
                                       "execution depth exceeded"_str});
            if (context.realm.is_none() || !runtime.owns_realm(*context.realm))
                return Some(Diagnostic{DiagnosticKind::HostError, span,
                                       "execution Realm does not belong to this Runtime"_str});
            if (context.active_script.is_some() &&
                !runtime.owns_realm(context.active_script->realm_id()))
                return Some(
                    Diagnostic{DiagnosticKind::HostError, span,
                               "script or module Realm does not belong to this Runtime"_str});
            return None();
        }
        auto activate(const ExecutionContext &context, unsigned depth, Span span)
            -> Result<ExecutionActivation, Diagnostic> {
            if (auto error = activation_error(context, depth, span); error.is_some())
                return Err(rstd::move(*error));
            auto active = RootedExecutionContext::retain(runtime.heap_, context).unwrap();
            return Ok(ExecutionActivation(runtime, rstd::move(active), depth));
        }
        auto snapshot() const -> ExecutionContext { return runtime.context_->snapshot(); }
        auto lexical() const -> EnvironmentId { return runtime.context_->lexical().value(); }
        void set_lexical(EnvironmentId environment) {
            runtime.context_->set_lexical(runtime.heap_.root(environment).unwrap()).unwrap();
        }
        auto tick(Span span) -> Result<rstd::empty, Diagnostic> { return runtime.tick(span); }
        void enter_class(const Option<JsString> &name) {
            runtime.context_->set_strict(true);
            runtime.context_->set_lexical(runtime.heap_.make_environment(Some(lexical())).unwrap())
                .unwrap();
            if (name.is_some())
                runtime.heap_.create_binding(lexical(), JsString(*name), false, true).unwrap();
        }
        void set_private_environment(PrivateEnvironment environment) {
            runtime.context_->set_private_environment(rstd::move(environment));
        }
        auto class_object_prototype() const -> Value {
            return runtime.realm().object_prototype().value();
        }
        auto class_function_prototype() const -> Value {
            return runtime.realm().function_prototype().value();
        }
        auto class_parent(Value heritage, Span span) -> Result<Completion, Diagnostic> {
            if (!runtime.heap_.is_constructor(heritage).unwrap())
                return Ok(runtime.type_error("class heritage is not a constructor or null"_str));
            auto parent = rstd_try(runtime.get_reference(
                Reference::property(heritage, Value::String(string("prototype"_str))), span));
            if (parent.abrupt())
                return Ok(rstd::move(parent));
            if (!parent.value()->is_Object() && !parent.value()->is_Null())
                return Ok(
                    runtime.type_error("class heritage prototype is not an object or null"_str));
            return Ok(rstd::move(parent));
        }
        auto make_class_prototype(Value parent) -> Value {
            return runtime.heap_
                .make_object(parent.is_Null() ? None<ObjectId>()
                                              : Some(ObjectId(parent.as_Object().id)))
                .unwrap()
                .value();
        }
        auto make_class_constructor(const Script &script, ClassId definition, Value prototype,
                                    Value parent, const Option<JsString> &inferred) -> Value {
            const auto &info = script.class_info(definition);
            auto name = info.name.is_some()  ? Some(JsString(*info.name))
                        : inferred.is_some() ? Some(JsString(*inferred))
                                             : None<JsString>();
            auto constructor = runtime.make_function(
                script, info.constructor, lexical(), rstd::move(name), false,
                Some(ObjectId(prototype.as_Object().id)),
                info.heritage.is_some() ? ConstructorKind::Derived : ConstructorKind::Base,
                Some(Span(info.span)));
            auto id = constructor.value().as_Object().id;
            (void)runtime.heap_.set_prototype(id, Some(ObjectId(parent.as_Object().id))).unwrap();
            (void)runtime.heap_
                .define_data_property(id, {string("prototype"_str), prototype, false, false, false})
                .unwrap();
            (void)runtime.heap_
                .define_data_property(
                    prototype.as_Object().id,
                    {string("constructor"_str), constructor.value(), true, false, true})
                .unwrap();
            return constructor.value();
        }
        auto make_class_initializer(const Script &script, FunctionId function, Value home,
                                    Option<JsString> name) -> Value {
            return runtime
                .make_function(script, function, lexical(), None(), false,
                               Some(ObjectId(home.as_Object().id)), ConstructorKind::Base, None(),
                               rstd::move(name))
                .value();
        }
        auto make_class_method(const Script &script, FunctionId function, Value home, JsString name)
            -> Value {
            return runtime.make_method(script, function, home.as_Object().id, rstd::move(name))
                .value();
        }
        auto decorator_receiver(const OperandResult &operand) -> Value {
            return operand.is_Reference() ? runtime.call_receiver(operand.as_Reference().value)
                                          : Value{};
        }
        auto decorate(slice<Decorator> decorators, ref<str> kind, Value name, bool is_static,
                      const Option<ClassFieldName> &key, Decoration &target, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.apply_decorators(decorators, kind, name, is_static, key, target, span);
        }
        auto class_initializers(slice<Value> functions, Value receiver, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.run_initializers(functions, receiver, span);
        }
        auto make_class_accessor(const PrivateName &backing, const JsString &name, bool setter)
            -> Value {
            auto function = runtime.make_builtin(
                NativeFunction::Closure, ""_str, setter ? 1 : 0,
                NativeClosure::ClassMember(ClassFieldName::Private(backing),
                                           setter ? ClassAccess::Setter : ClassAccess::Getter));
            auto label = string(setter ? "set "_str : "get "_str).concat(name);
            (void)runtime.heap_
                .define_data_property(
                    function.value().as_Object().id,
                    {string("name"_str), Value::String(rstd::move(label)), false, false, true})
                .unwrap();
            return function.value();
        }
        auto define_class_member(Value home, const PropertyKey &key, const PrivateElementData &data)
            -> Completion {
            PropertyDescriptor descriptor;
            descriptor.enumerable = Some(false);
            descriptor.configurable = Some(true);
            if (data.is_Accessor()) {
                auto &pair = data.as_Accessor();
                if (!pair.getter.is_Undefined())
                    descriptor.getter = Some(Value(pair.getter));
                if (!pair.setter.is_Undefined())
                    descriptor.setter = Some(Value(pair.setter));
            } else {
                descriptor.value = Some(Value(data.as_Method().value));
                descriptor.writable = Some(true);
            }
            if (!runtime.heap_.define_own_property(home.as_Object().id, key, descriptor).unwrap())
                return runtime.type_error("cannot define class member"_str);
            return Completion::normal();
        }
        void initialize_class_binding(EnvironmentId environment, const JsString &name,
                                      Value value) {
            runtime.initialize_name(environment, name, rstd::move(value));
        }
        void install_class_elements(Value constructor, Vec<ClassFieldDefinition> fields,
                                    Vec<PrivateElement> methods, Vec<Value> early) {
            runtime.heap_
                .initialize_instance_elements(constructor.as_Object().id, rstd::move(fields),
                                              rstd::move(methods), rstd::move(early))
                .unwrap();
        }
        auto install_class_private(Value constructor, const PrivateElement &method) -> Completion {
            return runtime.add_private(constructor.as_Object().id, PrivateElement(method));
        }
        auto initialize_class_static(Value constructor, const ClassStaticElement &element,
                                     Span span) -> Result<Completion, Diagnostic> {
            return element.is_Field()
                       ? runtime.define_field(constructor, element.as_Field().field, span)
                       : runtime.invoke(element.as_Block().function, constructor, {}, span);
        }
        auto atomic(const Script &script, StatementId statement) -> Result<Completion, Diagnostic> {
            return runtime.execute_atomic(script, statement);
        }
        void enter_scope(const Script &script, ScopeId scope, bool functions) {
            runtime.enter_lexical_scope(script, scope,
                                        functions ? LexicalEntry::Hoisted : LexicalEntry::Bindings);
        }
        void next_iteration(const Script &script, ScopeId scope) {
            runtime.next_iteration(script, scope);
        }
        void enter_for_head(const Script &script, ScopeId scope) {
            const auto &info = script.scope(scope);
            if (!info.lexical_names.is_empty())
                runtime.enter_lexical_scope(script, scope, LexicalEntry::Head);
        }
        auto to_object(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.to_object(rstd::move(value), span);
        }
        auto enter_with(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.enter_with_scope(rstd::move(value), span);
        }
        void enter_catch(const Script &script, const CatchClause &handler) {
            runtime.enter_catch_scope(script, *handler.parameter);
        }
        auto enumerate(PropertyEnumerationState &state, Span span)
            -> Result<EnumerationStep, Diagnostic> {
            return runtime.enumerate(state, span);
        }
        auto delegate(IteratorRecordData &record, Completion received, Span span)
            -> Result<IteratorDelegationResult, Diagnostic> {
            return runtime.delegate(record, rstd::move(received), span);
        }
        auto delegate_async(AsyncIteratorDelegationData &state, Completion received, Span span)
            -> Result<IteratorDelegationResult, Diagnostic> {
            return runtime.delegate(state, rstd::move(received), span);
        }
        auto get_async_iterator(Value value, Span span)
            -> Result<IteratorRecordResult, Diagnostic> {
            return runtime.iterator_record(rstd::move(value), true, span);
        }
        auto async_iterator_next(IteratorRecordData &record, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.async_iterator_next(record, span);
        }
        auto async_iterator_value(Value result, Span span) -> Result<Completion, Diagnostic> {
            return runtime.async_iterator_value(rstd::move(result), span);
        }
        auto close_async_iterator(IteratorRecordData &record, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.close_async_iterator(record, span);
        }
        auto add_resource(Value &stack, Value input, bool async_stack, bool async, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.add_resource(stack, rstd::move(input), async_stack, async, span);
        }
        auto dispose_resources(Value stack, const Completion &feedback, Span span)
            -> Result<Completion, Diagnostic> {
            OperationContext context{runtime};
            return builtins::resource::dispose_resources(context, stack, feedback, span);
        }
        auto finish_async_iterator_close(Completion result, Completion pending) -> Completion {
            return runtime.finish_async_iterator_close(rstd::move(result), rstd::move(pending));
        }
        auto get_iterator(Value value, Span span) -> Result<IteratorRecordResult, Diagnostic> {
            return runtime.iterator_record(rstd::move(value), false, span);
        }
        auto iterator_step(IteratorRecordData &data, Span span) -> Result<Completion, Diagnostic> {
            return runtime.iterator_step(data, span);
        }
        auto iterator_skip(IteratorRecordData &data, Span span) -> Result<Completion, Diagnostic> {
            OperationContext context{runtime};
            auto record = iteration::retain(runtime.heap_, data).unwrap();
            auto result = iteration::step(context, record, span);
            data = iteration::store(record);
            return result;
        }
        auto initialize_reference(const Reference &reference, Value value) -> Completion {
            auto result = runtime.realm().environment().initialize(
                reference.base.as_Declarative().environment, reference.name, value);
            return result.is_err() ? runtime.binding_error(result.unwrap_err())
                                   : Completion::normal();
        }
        auto require_pattern_object(Value value) -> Completion {
            return value.is_Null() || value.is_Undefined()
                       ? runtime.type_error("cannot destructure null or undefined"_str)
                       : Completion::normal();
        }
        auto pattern_property(Value object, Value key, Span span)
            -> Result<Completion, Diagnostic> {
            OperationContext context{runtime};
            return context.get(object, PropertyKey::from_value(key), span);
        }
        auto pattern_rest(Value target, Value source, slice<PropertyKey> excluded, Span span)
            -> Result<Completion, Diagnostic> {
            OperationContext context{runtime};
            return object_operations::copy_data_properties(context, target.as_Object().id, source,
                                                           excluded, span);
        }
        auto close_iterator(IteratorRecordData &data, Completion completion, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.close_iterator(data, rstd::move(completion), span);
        }
        auto get(OperandResult &operand, Span span) -> Result<Completion, Diagnostic> {
            return runtime.get_operand(operand, span);
        }
        auto put(Reference &reference, Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.put_reference(reference, rstd::move(value), span);
        }
        auto remove(Reference &reference, Span span) -> Result<Completion, Diagnostic> {
            return runtime.delete_reference(reference, span);
        }
        auto resolve(const JsString &name, Span span) -> Result<ReferenceResult, Diagnostic> {
            OperationContext context{runtime};
            return runtime.realm().environment().resolve(context, lexical(), name,
                                                         runtime.context_->strict(), span);
        }
        auto private_reference(Value base, const JsString &name) -> Reference {
            return runtime.private_reference(rstd::move(base), name);
        }
        auto private_in(const JsString &name, Value value, Span) -> Result<Completion, Diagnostic> {
            return Ok(runtime.private_in(name, rstd::move(value)));
        }
        auto super_receiver() -> Completion { return runtime.get_this_binding(lexical()); }
        auto super_reference(Value receiver, Value key) -> Reference {
            return runtime.super_reference(rstd::move(receiver), rstd::move(key));
        }
        auto unary(UnaryOperator op, Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.unary(op, rstd::move(value), span);
        }
        auto binary(Punctuator op, Value left, Value right, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.binary(op, rstd::move(left), rstd::move(right), span);
        }
        auto compound(Punctuator op, Value left, Value right, Span span)
            -> Result<Completion, Diagnostic> {
            return binary(operators::assignment_operation(op), rstd::move(left), rstd::move(right),
                          span);
        }
        auto relation(RelationalOperator op, Value left, Value right, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.relation(op, rstd::move(left), rstd::move(right), span);
        }
        auto to_number(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.to_number(rstd::move(value), span);
        }
        auto to_numeric(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.to_numeric(rstd::move(value), span);
        }
        auto update_numeric(const Value &value, bool increment) -> Value {
            return operators::update_numeric(value, increment);
        }
        auto to_key(Value value, Span span) -> Result<Completion, Diagnostic> {
            return runtime.to_property_key(rstd::move(value), span);
        }
        auto to_string(Value value, Span span) -> Result<Completion, Diagnostic> {
            OperationContext context{runtime};
            return coercion::to_string(context, rstd::move(value), span);
        }
        auto dynamic_import(Value specifier, Value options, Span span, ImportPhase phase)
            -> Result<Completion, Diagnostic> {
            return runtime.dynamic_import(rstd::move(specifier), rstd::move(options), span, phase);
        }
        auto leaf(const Script &script, ExpressionId expression, const Option<JsString> &name)
            -> Result<Completion, Diagnostic> {
            return runtime.evaluate_leaf(script, expression, name);
        }
        auto call_receiver(const Reference &reference) -> Value {
            return runtime.call_receiver(reference);
        }
        auto direct_eval(const Reference &reference, Value callee) -> bool {
            return !reference.property_reference() && reference.name == string("eval"_str) &&
                   runtime.is_realm_eval(callee);
        }
        auto invoke(Value callee, Value receiver, slice<Value> arguments, bool direct,
                    bool constructing, Span span) -> Result<Completion, Diagnostic> {
            if (direct)
                return runtime.perform_eval(arguments.is_empty() ? Value{} : arguments[usize()],
                                            true, span);
            if (constructing)
                return runtime.invoke_constructor(callee, callee, arguments, span);
            return runtime.invoke(callee, receiver, arguments, span);
        }
        auto prepare_tail_call(Value callee, Span) -> Result<Completion, Diagnostic> {
            return Ok(runtime.check_tail_call(callee));
        }
        auto prepare_super_call() -> Value { return runtime.prepare_super_call(); }
        auto super_call(Value callee, slice<Value> arguments, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.super_call(rstd::move(callee), arguments, span);
        }
        auto template_object(const Script &script, ExpressionId site) -> Result<Value, Diagnostic> {
            return Ok(rstd_try(runtime.template_object(script, site)).value());
        }
        auto append_template(Value prefix, Value input, const JsString &suffix, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.append_template(rstd::move(prefix), rstd::move(input), suffix, span);
        }
        auto make_array() -> Value { return runtime.make_array_literal().value(); }
        auto make_object() -> Value { return runtime.make_object_literal().value(); }
        auto array_append(Value array, rstd::uint64_t index, Value value, Span)
            -> Result<Completion, Diagnostic> {
            runtime.append_array_literal(rstd::move(array), index, rstd::move(value));
            return Ok(Completion::normal());
        }
        auto array_hole(Value array, rstd::uint64_t length, Span)
            -> Result<Completion, Diagnostic> {
            return Ok(runtime.set_array_literal_length(rstd::move(array), length));
        }
        auto copy_properties(Value target, Value source, Span span)
            -> Result<Completion, Diagnostic> {
            return runtime.copy_literal_properties(rstd::move(target), rstd::move(source), span);
        }
        auto key_name(Value key) -> JsString {
            return PropertyKey::from_value(key).function_name();
        }
        auto define_method(const Script &script, FunctionId function, Value object, Value key)
            -> Completion {
            return runtime.define_method(script, function, object.as_Object().id,
                                         PropertyKey::from_value(key), true);
        }
        void define_property(Value object, Value key, Value value, ObjectEntryKind kind) {
            runtime.define_literal_property(rstd::move(object), rstd::move(key), rstd::move(value),
                                            kind == ObjectEntryKind::Prototype);
        }
    };
    auto complete_async_generator_request(Value generator, Completion completion, bool done,
                                          Span span) -> Result<rstd::empty, Diagnostic> {
        auto root = heap_.root(generator).unwrap();
        auto value_root = heap_.root(*completion.value()).unwrap();
        auto cap = heap_.pop_async_generator(generator.as_Object().id).unwrap();
        OperationContext context{*this};
        auto roots = builtins::promise::retain(context, cap);
        if (completion.kind() == CompletionKind::Throw)
            rstd_try(builtins::promise::call_one(context, cap.reject, *completion.value(), span));
        else {
            auto result =
                iteration::result(heap_, id(realm().object_prototype()), *completion.value(), done);
            auto result_root = heap_.root(*result.value()).unwrap();
            rstd_try(builtins::promise::call_one(context, cap.resolve, *result.value(), span));
        }
        return Ok(rstd::empty{});
    }
    void await_async_generator(Value generator, Value promise, bool draining) {
        OperationContext context{*this};
        auto fulfilled =
            make_builtin(NativeFunction::Closure, ""_str, 1,
                         NativeClosure::AsyncGeneratorResume(generator, false, draining));
        auto rejected =
            make_builtin(NativeFunction::Closure, ""_str, 1,
                         NativeClosure::AsyncGeneratorResume(generator, true, draining));
        (void)builtins::promise::perform_then(context, promise, fulfilled.value(),
                                              rejected.value());
    }
    auto drain_async_generator(Value generator, Span span) -> Result<Completion, Diagnostic> {
        auto root = heap_.root(generator).unwrap();
        auto id = generator.as_Object().id;
        OperationContext context{*this};
        for (;;) {
            auto next = heap_.async_generator_front(id).unwrap();
            if (next.is_none()) {
                heap_.complete_async_generator(id).unwrap();
                return Ok(Completion::normal(Value{}));
            }
            rstd_try(tick(span));
            if (next->kind() == CompletionKind::Return) {
                auto promise = rstd_try(builtins::promise::resolve(
                    context, realm().promise_constructor().value(), *next->value(), span));
                if (promise.abrupt()) {
                    rstd_try(complete_async_generator_request(generator, rstd::move(promise), true,
                                                              span));
                    continue;
                }
                auto awaited = heap_.root(*promise.value()).unwrap();
                await_async_generator(generator, awaited.value(), true);
                return Ok(Completion::normal(Value{}));
            }
            rstd_try(complete_async_generator_request(generator,
                                                      next->kind() == CompletionKind::Throw
                                                          ? rstd::move(*next)
                                                          : Completion::normal(Value{}),
                                                      true, span));
        }
    }
    auto drive_async_generator(Value generator, InterpreterExecution state, Span span)
        -> Result<Completion, Diagnostic> {
        auto root = heap_.root(generator).unwrap();
        auto id = generator.as_Object().id;
        ExecutionAdapter context{*this};
        OperationContext operations{*this};
        for (;;) {
            while (!state.completed() && !state.suspended())
                rstd_try(state.step(context));
            auto roots = context.retain(state);
            if (state.completed()) {
                auto completion = rstd::move(state).take_completion();
                auto value =
                    completion.kind() == CompletionKind::Normal ? Value{} : *completion.value();
                heap_.drain_async_generator(id).unwrap();
                rstd_try(complete_async_generator_request(generator,
                                                          completion.kind() == CompletionKind::Throw
                                                              ? Completion::throw_(value)
                                                              : Completion::normal(value),
                                                          true, span));
                return drain_async_generator(generator, span);
            }
            auto suspension = state.suspension();
            if (suspension.kind == SuspensionKind::Yield) {
                rstd_assert(!suspension.iterator_result);
                rstd_try(complete_async_generator_request(
                    generator, Completion::normal(suspension.value), false, span));
                auto next = heap_.async_generator_front(id).unwrap();
                if (next.is_none()) {
                    heap_
                        .park_async_generator(id, rstd::move(state),
                                              AsyncGeneratorStatus::SuspendedYield)
                        .unwrap();
                    return Ok(Completion::normal(Value{}));
                }
                state.resume(rstd::move(*next));
                continue;
            }
            auto promise = rstd_try(builtins::promise::resolve(
                operations, realm().promise_constructor().value(), suspension.value, span));
            if (promise.abrupt()) {
                state.resume(rstd::move(promise));
                continue;
            }
            auto awaited = heap_.root(*promise.value()).unwrap();
            heap_.park_async_generator(id, rstd::move(state), AsyncGeneratorStatus::Executing)
                .unwrap();
            await_async_generator(generator, awaited.value(), false);
            return Ok(Completion::normal(Value{}));
        }
    }
    auto resume_async_generator(Value generator, Completion received, bool draining, Span span)
        -> Result<Completion, Diagnostic> {
        auto root = heap_.root(generator).unwrap();
        auto value_root = heap_.root(*received.value()).unwrap();
        auto id = generator.as_Object().id;
        auto status = heap_.async_generator_status(id).unwrap();
        if (status == AsyncGeneratorStatus::Completed)
            return Ok(Completion::normal(Value{}));
        auto run = [&]() -> Result<Completion, Diagnostic> {
            if (draining) {
                rstd_assert(status == AsyncGeneratorStatus::Draining);
                rstd_try(
                    complete_async_generator_request(generator, rstd::move(received), true, span));
                return drain_async_generator(generator, span);
            }
            auto state = heap_.take_async_generator(id).unwrap();
            state.resume(rstd::move(received));
            return drive_async_generator(generator, rstd::move(state), span);
        }();
        if (run.is_err())
            heap_.complete_async_generator(id, true).unwrap();
        return run;
    }
    auto request_async_generator(Value generator, Completion received, Span span)
        -> Result<Completion, Diagnostic> {
        auto root = heap_.root(generator).unwrap();
        auto value_root = heap_.root(*received.value()).unwrap();
        OperationContext context{*this};
        auto created = rstd_try(
            builtins::promise::capability(context, realm().promise_constructor().value(), span));
        rstd_assert(created.is_Capability());
        auto cap = rstd::move(created.as_Capability().value);
        auto roots = builtins::promise::retain(context, cap);
        if (!generator.is_Object() ||
            heap_.async_generator_status(generator.as_Object().id).is_err()) {
            auto error = type_error("receiver is not an async generator"_str);
            rstd_try(builtins::promise::call_one(context, cap.reject, *error.value(), span));
            return Ok(Completion::normal(cap.promise));
        }
        auto id = generator.as_Object().id;
        auto status = heap_.async_generator_status(id).unwrap();
        if (status == AsyncGeneratorStatus::SuspendedStart &&
            received.kind() == CompletionKind::Throw) {
            heap_.complete_async_generator(id).unwrap();
            status = AsyncGeneratorStatus::Completed;
        }
        if (status == AsyncGeneratorStatus::Completed &&
            received.kind() != CompletionKind::Return) {
            if (received.kind() == CompletionKind::Throw)
                rstd_try(builtins::promise::call_one(context, cap.reject, *received.value(), span));
            else {
                auto result =
                    iteration::result(heap_, this->id(realm().object_prototype()), Value{}, true);
                auto result_root = heap_.root(*result.value()).unwrap();
                rstd_try(builtins::promise::call_one(context, cap.resolve, *result.value(), span));
            }
            return Ok(Completion::normal(cap.promise));
        }
        auto request_kind = received.kind();
        heap_.enqueue_async_generator(id, rstd::move(received), PromiseCapability(cap)).unwrap();
        auto run = [&]() -> Result<rstd::empty, Diagnostic> {
            if (request_kind == CompletionKind::Return &&
                (status == AsyncGeneratorStatus::SuspendedStart ||
                 status == AsyncGeneratorStatus::Completed)) {
                heap_.drain_async_generator(id).unwrap();
                rstd_try(drain_async_generator(generator, span));
            } else if (status == AsyncGeneratorStatus::SuspendedStart ||
                       status == AsyncGeneratorStatus::SuspendedYield) {
                auto state = heap_.take_async_generator(id).unwrap();
                if (state.suspended())
                    state.resume(heap_.async_generator_front(id).unwrap().unwrap());
                rstd_try(drive_async_generator(generator, rstd::move(state), span));
            }
            return Ok(rstd::empty{});
        }();
        if (run.is_err()) {
            heap_.complete_async_generator(id, true).unwrap();
            return Err(run.unwrap_err());
        }
        return Ok(Completion::normal(cap.promise));
    }
    auto drive_async(Value record, InterpreterExecution state, Span span)
        -> Result<Completion, Diagnostic> {
        auto root = heap_.root(record).unwrap();
        auto cap = heap_.async_capability(record.as_Object().id).unwrap();
        ExecutionAdapter context{*this};
        OperationContext operations{*this};
        auto run = [&]() -> Result<Completion, Diagnostic> {
            for (;;) {
                while (!state.completed() && !state.suspended())
                    rstd_try(state.step(context));
                auto roots = context.retain(state);
                if (state.completed()) {
                    auto completion = rstd::move(state).take_completion();
                    auto value =
                        completion.kind() == CompletionKind::Normal ? Value{} : *completion.value();
                    rstd_try(builtins::promise::call_one(
                        operations,
                        completion.kind() == CompletionKind::Throw ? cap.reject : cap.resolve,
                        value, span));
                    heap_.finish_async(record.as_Object().id).unwrap();
                    return Ok(Completion::normal(Value{}));
                }
                auto suspension = state.suspension();
                rstd_assert(suspension.kind == SuspensionKind::Await);
                auto promise = rstd_try(builtins::promise::resolve(
                    operations, realm().promise_constructor().value(), suspension.value, span));
                if (promise.abrupt()) {
                    state.resume(rstd::move(promise));
                    continue;
                }
                auto awaited = heap_.root(*promise.value()).unwrap();
                auto fulfilled = make_builtin(NativeFunction::Closure, ""_str, 1,
                                              NativeClosure::AsyncResume(record, false));
                auto rejected = make_builtin(NativeFunction::Closure, ""_str, 1,
                                             NativeClosure::AsyncResume(record, true));
                heap_.finish_async(record.as_Object().id, Some(rstd::move(state))).unwrap();
                (void)builtins::promise::perform_then(operations, awaited.value(),
                                                      fulfilled.value(), rejected.value());
                return Ok(Completion::normal(Value{}));
            }
        };
        auto result = run();
        if (result.is_err())
            heap_.finish_async(record.as_Object().id).unwrap();
        return result;
    }
    auto resume_async(Value record, Completion received, Span span)
        -> Result<Completion, Diagnostic> {
        auto root = heap_.root(record).unwrap();
        auto value_root = heap_.root(*received.value()).unwrap();
        auto state = heap_.resume_async(record.as_Object().id).unwrap();
        if (state.is_none())
            return Ok(Completion::normal(Value{}));
        state->resume(rstd::move(received));
        auto resumed = drive_async(record, rstd::move(*state), span);
        if (resumed.is_err()) {
            auto error = resumed.unwrap_err();
            for (usize i{}; i < module_jobs_.len(); ++i) {
                if (module_jobs_[i].is_none() ||
                    !same_value(module_jobs_[i]->execution.value(), record))
                    continue;
                auto registered = module_jobs_[i].take().unwrap();
                LinkedModuleGraph graph;
                graph.storage_ = rstd::move(registered.storage);
                fail_async_module(graph, registered.index, error);
                break;
            }
            return Err(rstd::move(error));
        }
        return resumed;
    }
    auto drive_generator(ObjectId id, GeneratorBody &body, NativeFunction method,
                         slice<Value> arguments) -> Result<Completion, Diagnostic> {
        ExecutionAdapter context{*this};
        auto received = [&] {
            auto value = argument_at(arguments, {});
            return method == NativeFunction::GeneratorNext ? Completion::normal(rstd::move(value))
                   : method == NativeFunction::GeneratorReturn
                       ? Completion::return_(rstd::move(value))
                       : Completion::throw_(rstd::move(value));
        };
        if (body.is_Bytecode()) {
            auto &state = *body.as_Bytecode().state;
            if (state.suspended()) {
                if (method == NativeFunction::GeneratorNext)
                    state.resume_next(argument_at(arguments, {}));
                else
                    state.resume(received());
            }
            auto advanced = context.advance_bytecode(state);
            if (advanced.is_err() || (!state.has_binding() && !state.has_class()))
                return advanced;
            heap_.promote_generator(id, body);
        } else {
            auto &state = *body.as_Interpreter().state;
            if (state.suspended())
                state.resume(received());
        }
        auto &execution = *body.as_Interpreter().state;
        while (!execution.completed() && !execution.suspended())
            rstd_try(execution.step(context));
        if (execution.suspended())
            return Ok(Completion::normal());
        return Ok(rstd::move(execution).take_completion());
    }
    auto invoke_generator_method(NativeFunction method, const Value &generator,
                                 slice<Value> arguments, ResultRead *read = nullptr)
        -> Result<ValueResult, Diagnostic> {
        if (!generator.is_Object())
            return Ok(ValueResult::from_completion(type_error("receiver is not a generator"_str)));
        // The active CallView or bytecode window keeps the receiver and arguments live.
        const auto object = generator.as_Object().id;
        auto entered = heap_.enter_generator(object, method != NativeFunction::GeneratorNext);
        if (entered.is_err())
            return Ok(ValueResult::from_completion(
                type_error("generator is incompatible or already executing"_str)));
        auto make_result = [&](Value value, bool done) {
            // Only a fresh result has known own data. Delegated results bypass this path.
            if (read) {
                const auto field = heap_.iterator_field(read->key);
                if (field != Heap::IteratorField::Other && try_charge_steps(2, 1)) {
                    read->projected = true;
                    if (field == Heap::IteratorField::Done)
                        value.replace_Boolean(done);
                    return ValueResult::normal(rstd::move(value));
                }
            }
            return ValueResult::normal(
                heap_.make_iterator_result(id(realm().object_prototype()), rstd::move(value), done)
                    .unwrap());
        };
        auto *active = entered.unwrap();
        if (!active) {
            if (method == NativeFunction::GeneratorThrow)
                return Ok(
                    ValueResult::from_completion(Completion::throw_(argument_at(arguments, {}))));
            return Ok(make_result(
                method == NativeFunction::GeneratorReturn ? argument_at(arguments, {}) : Value{},
                true));
        }
        auto &body = active->running();
        auto advanced = drive_generator(object, body, method, arguments);
        if (advanced.is_err()) {
            active->complete();
            return Err(advanced.unwrap_err());
        }
        // Parking and iterator result creation neither run JS nor collect.
        if (body.suspended()) {
            auto yielded = heap_.suspend_generator(*active);
            if (yielded.iterator_result)
                return Ok(ValueResult::normal(rstd::move(yielded.value)));
            return Ok(make_result(rstd::move(yielded.value), false));
        }
        auto result = advanced.unwrap();
        active->complete();
        if (result.kind() == CompletionKind::Throw)
            return Ok(ValueResult::from_completion(rstd::move(result)));
        return Ok(make_result(
            result.kind() == CompletionKind::Return ? rstd::move(result).take_value() : Value{},
            true));
    }
    auto drive_interpreter(InterpreterExecution state, Option<CallRequest> *transfer = nullptr)
        -> Result<Completion, Diagnostic> {
        ExecutionAdapter context{*this};
        while (!rstd_try(state.step(context))) {
        }
        if (state.has_tail_call()) {
            rstd_assert(transfer != nullptr);
            *transfer = Some(state.take_tail_call());
            return Ok(Completion::normal());
        }
        return Ok(rstd::move(state).take_completion());
    }
    auto drive_statements(StatementExecution state) -> Result<Completion, Diagnostic> {
        return drive_interpreter(InterpreterExecution(rstd::move(state)));
    }

    auto drive_bindings(BindingRequest request) -> Result<Completion, Diagnostic> {
        InterpreterExecution state{BindingExecution(rstd::move(request))};
        ExecutionAdapter context{*this};
        while (!rstd_try(state.step(context))) {
        }
        return Ok(rstd::move(state).take_completion());
    }

    auto drive_expressions(ExpressionExecution initial) -> Result<OperandResult, Diagnostic> {
        InterpreterExecution state(rstd::move(initial));
        ExecutionAdapter context{*this};
        while (!rstd_try(state.step(context))) {
        }
        return Ok(rstd::move(state).take_operand());
    }

  public:
    auto install_bytecode(const Script &script, slice<u8> image, bool optimize = true)
        -> Result<usize, Diagnostic> {
        return restore_bytecode(script, image, optimize, false);
    }
    // The caller must authenticate the cache and its source before skipping re-emission.
    auto install_trusted_bytecode(const Script &script, slice<u8> image, bool optimize = true)
        -> Result<usize, Diagnostic> {
        return restore_bytecode(script, image, optimize, true);
    }
    auto install_module_bytecode(LinkedModuleGraph &graph, usize index, slice<u8> image,
                                 bool trusted = false) -> Result<usize, Diagnostic> {
        if (index >= graph.size())
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "invalid linked module index"_str});
        auto &module = graph.records()[index].instance;
        if (!owns_realm(module.realm_id()) || !module.has_source_text())
            return Err(Diagnostic{DiagnosticKind::HostError, {}, "invalid bytecode module"_str});
        return restore_bytecode(module.script(), image, true, trusted, &module.bytecode_);
    }
    // Only use indexed images from an authenticated build. Bodies are decoded on first use.
    auto install_trusted_module_index(LinkedModuleGraph &graph, usize index, Rc<Vec<u8>> bytes)
        -> Result<usize, Diagnostic> {
        if (index >= graph.size() || !bytes)
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "invalid linked module index"_str});
        auto &module = graph.records()[index].instance;
        if (!owns_realm(module.realm_id()) || !module.has_source_text())
            return Err(Diagnostic{DiagnosticKind::HostError, {}, "invalid bytecode module"_str});
        auto indexed = rstd_try(bytecode::image::Indexed::open(module.script(), rstd::move(bytes)));
        auto table = script_bytecode(module.script());
        module.bytecode_ = table;
        if (table->indexed_)
            return Ok(usize());
        auto count = indexed.offsets.len() - usize(1);
        table->indexed_ = make_rc<bytecode::image::Indexed>(rstd::move(indexed));
        bytecode_stats_.indexed += count.to_primitive();
        remember_bytecode(
            BytecodeEntry{module.script(), None(), None(), rstd::move(table), Some(true)});
        return Ok(rstd::move(count));
    }
    auto bytecode_stats() const -> BytecodeStats {
        auto stats = bytecode_stats_;
        // Completed budgets are already included. Each instruction consumes exactly one step.
        const auto used = options_.max_steps - remaining_steps_ - paused_steps_;
        stats.steps += used;
        stats.instructions += used - non_instruction_steps_;
        return stats;
    }
    auto bytecode_disassembly() const -> String {
        String output;
        for (const auto &entry : recent_bytecode_) {
            auto append = [&](Option<FunctionId> id, const Option<Rc<bytecode::Code>> &code) {
                if (code.is_none())
                    return;
                auto name = String::make("<script>"_str);
                if (id.is_some()) {
                    const auto &function = entry.script.function(*id);
                    name = function.name.is_some() ? function.name->to_utf8_lossy()
                                                   : String::make("<anonymous>"_str);
                }
                output.push_str(
                    rstd::format("{} {}\n", entry.script.source().name(), name).as_str());
                output.push_str(bytecode::disassemble(**code).as_str());
            };
            if (entry.image_mode.is_none()) {
                append(entry.function, entry.code);
                continue;
            }
            for (usize i{}; i <= entry.script.function_count(); ++i) {
                const auto function = bytecode::image::function_at(i);
                append(function, entry.top_level->body(function, *entry.image_mode).code);
            }
        }
        return output;
    }

    explicit Runtime(SymbolRegistry symbols = {}, AgentOptions agent = {})
        : symbols_(rstd::move(symbols)), agent_(rstd::move(agent)), realms_(initial_realms(heap_)),
          initial_context_(
              heap_.root(realms_[usize()].as_ptr().as_raw_ptr()->environment().lexical()).unwrap(),
              Some(realms_[usize()].as_ptr().as_raw_ptr()->identity())) {
        if (agent_.control.is_some())
            agent_.control->attach_job_queue(job_events_);
        initialize_limits(RunOptions{});
        initialize_realm();
    }

    Runtime(const Runtime &) = delete;
    ~Runtime() {
        if (agent_.control.is_some())
            agent_.control->detach_job_queue(job_events_);
        job_events_.close();
    }
    Runtime(Runtime &&) = delete;
    auto operator=(const Runtime &) -> Runtime & = delete;
    auto operator=(Runtime &&) -> Runtime & = delete;

    template <class F>
    auto make_host_function(ref<str> name, unsigned length, F &&callback, Vec<Value> captures = {})
        -> Result<Root, HeapError> {
        auto root = rstd_try(
            heap_.make_callable(Callable::Host(HostFunctionCode(rstd::forward<F>(callback),
                                                                string(name), rstd::move(captures)),
                                               Some(realm().identity())),
                                Some(id(realm().function_prototype()))));
        (void)heap_
            .define_data_property(id(root),
                                  {string("length"_str), Value::Number(length), false, false, true})
            .unwrap();
        (void)heap_
            .define_data_property(
                id(root), {string("name"_str), Value::String(string(name)), false, false, true})
            .unwrap();
        return Ok(rstd::move(root));
    }

    template <class F>
    auto make_host_function(RealmId identity, ref<str> name, unsigned length, F &&callback,
                            Vec<Value> captures = {}) -> Result<Root, HeapError> {
        if (!owns_realm(identity))
            return Err(HeapError::ForeignRealm);
        ContextGuard restore(*this);
        set_current_realm(identity);
        return make_host_function(name, length, rstd::forward<F>(callback), rstd::move(captures));
    }

    template <class F>
    auto make_html_dda(RealmId identity, F &&callback) -> Result<Root, HeapError> {
        if (!owns_realm(identity))
            return Err(HeapError::ForeignRealm);
        ContextGuard restore(*this);
        set_current_realm(identity);
        return heap_.make_html_dda(
            HostFunctionCode(rstd::forward<F>(callback), string(""_str), Vec<Value>{}), identity,
            id(realm().object_prototype()));
    }

    auto clear_kept_objects() -> Result<rstd::empty, Diagnostic> {
        if (active_entries_ != 0)
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "cannot clear kept objects during execution"_str});
        kept_objects_ = Vec<Root>{};
        return Ok(rstd::empty{});
    }
    auto has_finalization_jobs() const -> bool { return heap_.has_finalization_jobs(); }
    auto run_finalization_jobs(RunOptions options = {}) -> Result<Execution, Diagnostic> {
        if (active_entries_ != 0)
            return Err(Diagnostic{DiagnosticKind::HostError,
                                  {},
                                  "cannot run finalization jobs during execution"_str});
        EntryGuard active(*this);
        ContextGuard restore(*this);
        if (!running_checkpoint_)
            initialize_limits(options);
        while (heap_.has_finalization_jobs()) {
            rstd_try(tick({}));
            auto registry = heap_.begin_finalization_job().unwrap();
            auto id = registry.value().as_Object().id;
            auto callback = heap_.root(heap_.finalization_callback(id).unwrap()).unwrap();
            auto completion = [&]() -> Result<Completion, Diagnostic> {
                ContextGuard job_context(*this);
                auto identity = heap_.finalization_realm(id).unwrap();
                if (!owns_realm(identity))
                    return Err(
                        Diagnostic{DiagnosticKind::HostError,
                                   {},
                                   "finalization Realm does not belong to this Runtime"_str});
                set_current_realm(identity);
                context_->set_lexical(heap_.root(realm().environment().lexical()).unwrap())
                    .unwrap();
                context_->set_variable(None()).unwrap();
                context_->set_private_environment(PrivateEnvironment{});
                context_->set_strict(false);
                context_->set_generator_kind(GeneratorKind::None);
                context_->set_active_script(None<ScriptOrModule>()).unwrap();
                for (;;) {
                    rstd_try(tick({}));
                    auto cell = heap_.take_finalization_cell(id).unwrap();
                    if (cell.is_none())
                        return Ok(Completion::normal(Value{}));
                    auto held = heap_.root(*cell).unwrap();
                    Vec<Value> args;
                    args.push(held.value());
                    auto result = rstd_try(invoke(callback.value(), Value{}, args.as_slice(), {}));
                    if (result.abrupt())
                        return Ok(rstd::move(result));
                }
            }();
            heap_.finish_finalization_job(id).unwrap();
            auto result = rstd_try(rstd::move(completion));
            if (result.abrupt()) {
                auto root = heap_.root(*result.value()).unwrap();
                return Ok(Execution(rstd::move(root), rstd::move(result)));
            }
        }
        return Ok(Execution(heap_.root(Value{}).unwrap(), Completion::normal(Value{})));
    }
    auto has_jobs() const -> bool { return job_events_.has_events(); }
    auto has_pending_atomic_waits() const -> bool { return !atomic_waits_.is_empty(); }
    auto next_atomic_wait_timeout() -> Option<Duration> {
        Option<Duration> result;
        for (const auto &pending : atomic_waits_) {
            auto remaining = pending.handle.remaining();
            if (remaining.is_some() && (result.is_none() || *remaining < *result))
                result = remaining;
        }
        return result;
    }
    auto wait_for_jobs(Option<Duration> timeout = None<Duration>()) -> Result<bool, Diagnostic> {
        rstd_try(check_agent({}));
        if (active_entries_ != 0)
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "cannot wait for jobs during execution"_str});
        auto deadline = next_atomic_wait_timeout();
        if (deadline.is_some() && (timeout.is_none() || *deadline < *timeout))
            timeout = deadline;
        if (!has_jobs() && !has_pending_atomic_waits())
            return Ok(false);
        (void)job_events_.wait(timeout);
        rstd_try(check_agent({}));
        poll_atomic_waits();
        return Ok(has_jobs());
    }
    void set_phase_import_hook(PhaseImportHook hook, void *state = nullptr) {
        import_hook_ = nullptr;
        async_import_hook_ = nullptr;
        phase_import_hook_ = hook;
        import_state_ = state;
    }
    void set_import_hook(ImportHook hook, void *state = nullptr) {
        phase_import_hook_ = nullptr;
        import_hook_ = hook;
        async_import_hook_ = nullptr;
        import_state_ = state;
    }
    void set_async_import_hook(AsyncImportHook hook, void *state = nullptr) {
        phase_import_hook_ = nullptr;
        import_hook_ = nullptr;
        async_import_hook_ = hook;
        import_state_ = state;
    }
    auto complete_import(HostTaskId id, Result<ImportResult, Diagnostic> result)
        -> Result<bool, Diagnostic> {
        for (usize i{}; i < pending_imports_.len(); ++i) {
            if (pending_imports_[i].id != id)
                continue;
            auto &job = pending_imports_[i].job;
            if (result) {
                const Option<Value> *values[]{&result->completion.value(), &result->evaluation};
                Vec<Root> roots;
                for (auto *value : values) {
                    if (!*value)
                        continue;
                    auto root = heap_.root(**value);
                    if (!root)
                        return Err(Diagnostic{DiagnosticKind::HostError,
                                              {},
                                              "import result belongs to another heap"_str});
                    roots.push(root.unwrap());
                }
                for (auto &root : roots)
                    job.roots.push(rstd::move(root));
            }
            job.imported->result =
                Some(Box<Result<ImportResult, Diagnostic>>::make(rstd::move(result)));
            enqueue_job(rstd::move(pending_imports_.remove(i).job));
            return Ok(true);
        }
        return Ok(false);
    }
    void set_supported_import_attributes(Vec<JsString> attributes) {
        supported_import_attributes_ = rstd::move(attributes);
    }
    auto import_error(const Diagnostic &diagnostic) -> Root {
        auto failure =
            diagnostic.kind == DiagnosticKind::SyntaxError
                ? binding_error({BindingFailureKind::SyntaxError, JsString{}, diagnostic.message})
                : type_error(diagnostic.message);
        return heap_.root(*failure.value()).unwrap();
    }
    auto run_jobs(RunOptions options = {}) -> Result<Execution, Diagnostic> {
        if (running_jobs_)
            return Err(Diagnostic{
                DiagnosticKind::ResourceLimit, {}, "promise jobs are already running"_str});
        if (active_entries_ != 0)
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "cannot run jobs during execution"_str});
        EntryGuard active(*this);
        rstd_try(check_agent({}));
        running_jobs_ = true;
        auto result = [&]() -> Result<Execution, Diagnostic> {
            ContextGuard restore(*this);
            context_->set_lexical(heap_.root(realm().environment().lexical()).unwrap()).unwrap();
            context_->set_variable(None()).unwrap();
            context_->set_private_environment(PrivateEnvironment{});
            context_->set_strict(false);
            context_->set_generator_kind(GeneratorKind::None);
            context_->set_active_script(None<ScriptOrModule>()).unwrap();
            if (!running_checkpoint_)
                initialize_limits(options);
            OperationContext context{*this};
            for (;;) {
                poll_atomic_waits();
                if (!job_events_.has_events())
                    break;
                rstd_try(tick({}));
                auto event = job_events_.pop().unwrap();
                if (event.is_WaitResolved()) {
                    auto resolved = resolve_atomic_wait(event, {});
                    if (resolved.is_err()) {
                        (void)job_events_.restore_front(rstd::move(event));
                        return Err(resolved.unwrap_err());
                    }
                    auto result = resolved.unwrap();
                    if (result.abrupt()) {
                        auto root = heap_.root(*result.value()).unwrap();
                        return Ok(Execution(rstd::move(root), rstd::move(result)));
                    }
                    continue;
                }
                auto queued = jobs_.pop_front().unwrap();
                ContextGuard job_context(*this);
                auto identity = queued.realm.is_some() ? *queued.realm : queued.origin;
                if (!owns_realm(identity))
                    return Err(Diagnostic{DiagnosticKind::HostError,
                                          {},
                                          "job Realm does not belong to this Runtime"_str});
                set_current_realm(identity);
                context_->set_lexical(heap_.root(realm().environment().lexical()).unwrap())
                    .unwrap();
                context_->set_variable(None()).unwrap();
                context_->set_private_environment(PrivateEnvironment{});
                context_->set_strict(false);
                context_->set_generator_kind(GeneratorKind::None);
                context_->set_active_script(rstd::move(queued.active_script)).unwrap();
                auto completion = Completion::normal();
                if (queued.job.is_some()) {
                    completion = rstd_try(builtins::promise::run_job(context, *queued.job, {}));
                } else {
                    auto &request = *queued.imported;
                    Option<Value> evaluation;
                    auto loaded = load_import(request);
                    if (loaded.is_err()) {
                        auto diagnostic = loaded.unwrap_err();
                        if (diagnostic.kind == DiagnosticKind::ResourceLimit)
                            return Err(rstd::move(diagnostic));
                        completion = Completion::throw_(import_error(diagnostic).value());
                    } else {
                        auto imported = loaded.unwrap();
                        completion = rstd::move(imported.completion);
                        evaluation = rstd::move(imported.evaluation);
                        if (!completion.abrupt()) {
                            bool valid = false;
                            if (completion.value() && completion.value()->is_Object()) {
                                auto namespace_object =
                                    heap_.is_module_namespace(completion.value()->as_Object().id);
                                valid = namespace_object.is_ok() &&
                                        (request.phase == ImportPhase::Source ||
                                         namespace_object.unwrap());
                            }
                            if (!valid)
                                completion = type_error(
                                    "dynamic import host must return a module namespace"_str);
                        }
                    }
                    if (!completion.abrupt() && evaluation.is_some()) {
                        auto valid =
                            evaluation->is_Object()
                                ? heap_.promise_snapshot(evaluation->as_Object().id)
                                : Result<PromiseSnapshot, HeapError>(Err(HeapError::NotPromise));
                        if (valid.is_err())
                            completion =
                                type_error("dynamic import evaluation must be a promise"_str);
                        else {
                            auto promise_root = heap_.root(*evaluation).unwrap();
                            auto namespace_root = heap_.root(*completion.value()).unwrap();
                            auto fulfilled =
                                make_builtin(NativeFunction::Closure, ""_str, 1,
                                             NativeClosure::ImportFulfill(request.capability,
                                                                          namespace_root.value()));
                            (void)builtins::promise::perform_then(context, promise_root.value(),
                                                                  fulfilled.value(),
                                                                  request.capability.reject);
                            continue;
                        }
                    }
                    completion = rstd_try(builtins::promise::call_one(
                        context,
                        completion.abrupt() ? request.capability.reject
                                            : request.capability.resolve,
                        *completion.value(), {}));
                }
                if (completion.abrupt()) {
                    auto root = heap_.root(*completion.value()).unwrap();
                    return Ok(Execution(rstd::move(root), rstd::move(completion)));
                }
            }
            return Ok(Execution(heap_.root(Value{}).unwrap(), Completion::normal(Value{})));
        }();
        running_jobs_ = false;
        return result;
    }
    auto run_job_checkpoint(RunOptions options = {},
                            JobCollection collection = JobCollection::Always)
        -> Result<Execution, Diagnostic> {
        if (active_entries_ != 0 || running_checkpoint_)
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "cannot run a job checkpoint during execution"_str});
        running_checkpoint_ = true;
        initialize_limits(options);
        auto result = [&]() -> Result<Execution, Diagnostic> {
            for (;;) {
                rstd_try(tick({}));
                auto jobs = rstd_try(run_jobs(options));
                if (jobs.completion().abrupt())
                    return Ok(rstd::move(jobs));
                rstd_try(clear_kept_objects());
                if (collection == JobCollection::Always)
                    heap_.collect();
                else
                    heap_.collect_if_needed();
                if (!has_finalization_jobs())
                    return Ok(rstd::move(jobs));
                auto cleanup = rstd_try(run_finalization_jobs(options));
                if (cleanup.completion().abrupt())
                    return Ok(rstd::move(cleanup));
            }
        }();
        running_checkpoint_ = false;
        clear_kept_objects().unwrap();
        return result;
    }

    auto heap() -> Heap & { return heap_; }
    auto global_object() const -> Value { return realm().global().value(); }
    auto realm_id() const -> RealmId { return realm().identity(); }
    auto abstract_module_source(RealmId identity) -> Result<Value, Diagnostic> {
        if (!owns_realm(identity))
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "invalid module source Realm"_str});
        ContextGuard restore(*this, Some(global_context(identity)));
        return Ok(realm().abstract_module_source());
    }
    auto make_module_source(JsString name) -> Result<Root, HeapError> {
        return realm().make_module_source(rstd::move(name));
    }
    auto global_object(RealmId identity) const -> Result<Value, Diagnostic> {
        if (!owns_realm(identity))
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "Realm does not belong to this Runtime"_str});
        return Ok(realms_[identity.slot].as_ptr().as_raw_ptr()->global().value());
    }
    auto create_realm() -> RealmId {
        auto slot = realms_.len();
        heap_.allocation_realm_ = slot;
        realms_.push(RealmStorage::make(heap_, slot));
        auto identity = realms_[slot].as_ptr().as_raw_ptr()->identity();
        ContextGuard restore(*this, Some(global_context(identity)));
        initialize_realm();
        return identity;
    }
    // Select the host's global environment without starting a new script or resetting its budget.
    template <class F>
    auto with_realm(RealmId identity, F &&callback)
        -> Result<decltype(callback(*this)), Diagnostic> {
        rstd_try(check_agent({}));
        if (!owns_realm(identity))
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "Realm does not belong to this Runtime"_str});
        ContextGuard restore(*this, Some(global_context(identity)));
        return Ok(callback(*this));
    }
    auto run_in_realm(RealmId identity, const Script &script, RunOptions options = {})
        -> Result<Execution, Diagnostic> {
        if (!owns_realm(identity))
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "Realm does not belong to this Runtime"_str});
        ContextGuard restore(*this);
        set_current_realm(identity);
        return run(script, options);
    }
    auto run_source_in_realm(RealmId identity, Source source, RunOptions options = {})
        -> Result<Execution, Diagnostic> {
        if (!owns_realm(identity))
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "Realm does not belong to this Runtime"_str});
        auto parsed = parse_script(rstd::move(source));
        if (parsed.is_ok())
            return run_in_realm(identity, parsed.unwrap(), options);
        auto error = parsed.unwrap_err();
        if (error.kind != DiagnosticKind::SyntaxError)
            return Err(rstd::move(error));
        ContextGuard restore(*this);
        set_current_realm(identity);
        auto result = binding_error({BindingFailureKind::SyntaxError, JsString{}, error.message});
        return Ok(Execution(heap_.root(*result.value()).unwrap(), rstd::move(result)));
    }
    auto instantiate_module(RealmId identity, const Script &script)
        -> Result<ModuleInstance, Diagnostic> {
        if (!owns_realm(identity))
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "Realm does not belong to this Runtime"_str});
        ContextGuard restore(*this);
        set_current_realm(identity);
        return instantiate_module(script);
    }
    auto link_module_graph(RealmId identity, const ModuleGraph &graph, ModuleId root)
        -> Result<LinkedModuleGraph, Diagnostic> {
        if (!owns_realm(identity))
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "Realm does not belong to this Runtime"_str});
        ContextGuard restore(*this);
        set_current_realm(identity);
        return link_module_graph(graph, root);
    }
    auto is_foreign_intrinsic_array(Value function) const -> Result<bool, HeapError> {
        if (!function.is_Object())
            return Ok(false);
        auto identity = heap_.function_realm(function.as_Object().id, realm().identity());
        if (identity.is_err())
            return Err(identity.unwrap_err());
        if (!owns_realm(identity.unwrap()))
            return Err(HeapError::ForeignRealm);
        auto &owner = *realms_[identity.unwrap().slot].as_ptr().as_raw_ptr();
        return Ok(identity.unwrap() != realm().identity() &&
                  same_value(function, owner.array_constructor().value()));
    }
    auto current_script_or_module() const -> Option<ScriptOrModule> {
        return context_->active_script().is_some()
                   ? Some(ScriptOrModule(*context_->active_script()))
                   : None<ScriptOrModule>();
    }
    auto active_script_or_module() const -> Option<ScriptOrModule> {
        if (context_->active_script().is_some())
            return current_script_or_module();
        return caller_script_ ? Some(ScriptOrModule(*caller_script_)) : None<ScriptOrModule>();
    }
    auto current_script() const -> Option<Script> {
        auto record = current_script_or_module();
        return record.is_some() ? Some(Script(record->script())) : None<Script>();
    }
    auto active_script() const -> Option<Script> {
        auto record = active_script_or_module();
        return record.is_some() ? Some(Script(record->script())) : None<Script>();
    }

  private:
    auto invoke_rooted(Value function, Value receiver, slice<Value> arguments, RunOptions options,
                       Option<Value> new_target) -> Result<Execution, InvocationError> {
        bool reset_limits = active_entries_ == 0;
        EntryGuard active(*this);
        auto retain = [&](Value value) {
            return heap_.root(rstd::move(value)).map_err([](HeapError error) {
                return InvocationError::Storage(error);
            });
        };
        auto function_root = rstd_try(retain(function));
        auto receiver_root = rstd_try(retain(receiver));
        Vec<Root> roots;
        if (new_target.is_some())
            roots.push(rstd_try(retain(*new_target)));
        for (const auto &argument : arguments)
            roots.push(rstd_try(retain(argument)));
        if (reset_limits)
            initialize_limits(options);
        auto owned = new_target.is_none() ? copy_arguments(arguments) : Vec<Value>{};
        auto invoked = new_target.is_some()
                           ? invoke_constructor(function, *new_target, arguments, {})
                           : invoke(function, receiver, owned.as_slice(), {});
        auto result = rstd_try(rstd::move(invoked).map_err(
            [](Diagnostic error) { return InvocationError::Diagnostic(error); }));
        auto root = rstd_try(retain(*result.value()));
        return Ok(Execution(rstd::move(root), rstd::move(result)));
    }

  public:
    auto call(Value function, Value receiver, slice<Value> arguments, RunOptions options = {})
        -> Result<Execution, InvocationError> {
        return invoke_rooted(function, receiver, arguments, options, None());
    }

    // The adapter owns temporary roots only for the duration of the callback.
    template <class F>
    auto with_host_context(F &&callback, RunOptions options = {}) -> Result<Execution, Diagnostic> {
        bool reset_limits = active_entries_ == 0;
        EntryGuard active(*this);
        if (reset_limits)
            initialize_limits(options);
        HostAdapter context{*this, {}, {}, None()};
        auto result =
            rstd_try(context.completed(callback(rstd::dyn<HostServices>::from_ref(context))));
        auto root = heap_.root(*result.value());
        if (root.is_err())
            return Err(context.fail("invalid host result"_str));
        return Ok(Execution(root.unwrap(), rstd::move(result)));
    }

    auto get(Value object, PropertyKey key, RunOptions options = {})
        -> Result<Execution, Diagnostic> {
        return with_host_context(
            [&](HostContext host) { return host->get(rstd::move(object), rstd::move(key)); },
            options);
    }

    // These methods run on the Runtime thread; I/O workers carry only HostTaskId and owned data.
    auto start_host_task(Value resolve, Value reject) -> Result<HostTaskId, Diagnostic> {
        auto first = heap_.root(resolve);
        auto second = heap_.root(reject);
        if (first.is_err() || second.is_err())
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "host task callback belongs to another heap"_str});
        if (!heap_.is_callable(resolve).unwrap() || !heap_.is_callable(reject).unwrap())
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "host task callbacks must be callable"_str});
        auto id = rstd_try(allocate_host_task());
        host_tasks_.push(HostTask{id, first.unwrap(), second.unwrap()});
        return Ok(id);
    }
    auto has_host_tasks() const -> bool {
        return !host_tasks_.is_empty() || !pending_imports_.is_empty();
    }
    auto make_host_bytes(slice<u8> bytes, Option<usize> maximum = None())
        -> Result<Root, HeapError> {
        auto buffer = rstd_try(heap_.make_array_buffer(bytes.len(), maximum,
                                                       Some(id(realm().array_buffer_prototype()))));
        for (usize i{}; i < bytes.len(); ++i)
            heap_.write_array_buffer(buffer.value().as_Object().id, i, bytes[i]).unwrap();
        return Ok(rstd::move(buffer));
    }
    auto make_host_array(rstd::uint32_t length = 0) -> Result<Root, HeapError> {
        return heap_.make_array(length, Some(id(realm().array_prototype())));
    }
    auto discard_host_task(HostTaskId id) -> bool {
        for (usize i{}; i < pending_imports_.len(); ++i) {
            if (pending_imports_[i].id == id) {
                pending_imports_.remove(i);
                return true;
            }
        }
        for (usize i{}; i < host_tasks_.len(); ++i) {
            if (host_tasks_[i].id != id)
                continue;
            host_tasks_.remove(i);
            return true;
        }
        return false;
    }
    auto complete_host_task(HostTaskId id, Value value, bool reject = false,
                            RunOptions options = {}) -> Result<Option<Execution>, InvocationError> {
        if (active_entries_ != 0 || running_checkpoint_)
            return Err(InvocationError::Diagnostic(
                Diagnostic{DiagnosticKind::HostError,
                           {},
                           "host task completion cannot reenter JavaScript"_str}));
        for (usize i{}; i < host_tasks_.len(); ++i) {
            if (host_tasks_[i].id != id)
                continue;
            auto task = host_tasks_.remove(i);
            Value arguments[]{value};
            auto result =
                rstd_try(call(reject ? task.reject.value() : task.resolve.value(), Value{},
                              slice<Value>::from_raw_parts(arguments, usize(1)), options));
            return Ok(Some(rstd::move(result)));
        }
        return Ok(None<Execution>());
    }
    auto construct(Value function, slice<Value> arguments, Value new_target,
                   RunOptions options = {}) -> Result<Execution, InvocationError> {
        return invoke_rooted(function, Value{}, arguments, options, Some(rstd::move(new_target)));
    }
    auto construct(Value function, slice<Value> arguments, RunOptions options = {})
        -> Result<Execution, InvocationError> {
        return construct(function, arguments, function, options);
    }

    auto instantiate_module(const Script &script) -> Result<ModuleInstance, Diagnostic> {
        if (!script.is_module())
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "expected a module parse result"_str});
        if (!script.module_requests().is_empty())
            return Err(Diagnostic{
                DiagnosticKind::UnsupportedFeature, {}, "module dependencies are not linked"_str});
        ContextGuard context(*this);
        auto lexical =
            heap_.make_module_environment(Some(realm().environment().lexical())).unwrap();
        activate_module(lexical.value(), realm().identity());
        context_->set_active_script(Some(ScriptOrModule(Script(script), realm().identity())))
            .unwrap();
        realm().environment().instantiate_module(script.global_scope(), lexical.value());
        instantiate_functions(script, script.global_scope(), lexical.value(), false, false, true)
            .unwrap();
        auto namespace_object = heap_.make_module_namespace().unwrap();
        Vec<ModuleNamespaceExport> exports;
        for (const auto &entry : script.export_entries()) {
            rstd_assert(entry.kind == ExportKind::Local ||
                        entry.kind == ExportKind::DefaultExpression);
            exports.push(ModuleNamespaceExport{JsString(entry.export_name), lexical.value(),
                                               JsString(entry.local_name), None<ObjectId>()});
        }
        heap_
            .set_module_namespace_exports(namespace_object.value().as_Object().id,
                                          rstd::move(exports))
            .unwrap();
        return Ok(ModuleInstance(ScriptOrModule(*context_->active_script()), rstd::move(lexical),
                                 rstd::move(namespace_object)));
    }

    auto extend_module_graph(LinkedModuleGraph &linked, const ModuleGraph &graph, ModuleId root)
        -> Result<rstd::empty, Diagnostic> {
        if (!linked.ids().is_empty() && linked.ids()[usize()].graph != &graph)
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "linked modules belong to another graph"_str});
        if (linked.realm_id().is_some() && !owns_realm(*linked.realm_id()))
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "linked modules belong to another runtime"_str});
        rstd_try(graph.validate(root));
        ContextGuard linking(*this);
        if (linked.storage_->realm.is_none())
            linked.storage_.get()->realm = Some(realm().identity());
        set_current_realm(*linked.storage_->realm);
        Vec<ModuleId> added;
        Vec<ModuleId> pending;
        pending.push(ModuleId(root));
        while (!pending.is_empty()) {
            auto id = pending.pop().unwrap();
            bool known = false;
            for (auto current : linked.ids())
                known |= current == id;
            for (auto current : added)
                known |= current == id;
            if (known)
                continue;
            added.push(ModuleId(id));
            for (usize request{}; request < rstd_try(graph.request_count(id)); ++request)
                pending.push(rstd_try(graph.requested(id, request)));
        }
        auto index_of = [&](ModuleId id) -> usize {
            for (usize i{}; i < linked.ids().len(); ++i)
                if (linked.ids()[i] == id)
                    return i;
            rstd::panic("module graph target is not reachable");
        };
        auto first_new = linked.records().len();
        for (auto id : added) {
            auto lexical =
                heap_.make_module_environment(Some(realm().environment().lexical())).unwrap();
            linked.ids().push(ModuleId(id));
            auto namespace_object = heap_.make_module_namespace().unwrap();
            if (const auto *data = rstd_try(graph.data(id))) {
                auto make_value = [&]() -> Result<Root, HeapError> {
                    if (data->is_Text())
                        return heap_.root(Value::String(data->as_Text().value));
                    if (data->is_SourceObject())
                        return heap_.root(data->as_SourceObject().value.value());
                    auto bytes = data->as_Bytes().value.as_slice();
                    auto buffer = rstd_try(make_host_bytes(bytes));
                    auto buffer_id = buffer.value().as_Object().id;
                    rstd_try(heap_.make_immutable(buffer_id));
                    constexpr auto type = builtins::typed_array::Type::Uint8;
                    return heap_.make_typed_array(
                        buffer_id, type, usize(), Some(bytes.len()),
                        Some(realm().prototype(builtins::PrototypeIntrinsic::Uint8Array)));
                };
                auto value = make_value();
                if (!value)
                    return Err(Diagnostic{
                        DiagnosticKind::HostError, {}, "cannot instantiate data module"_str});
                Vec<HostModuleExport> exports;
                auto name = string("default"_str);
                heap_.create_binding(lexical.value(), JsString(name), true).unwrap();
                heap_
                    .initialize_binding(lexical.value(), name,
                                        data->is_SourceObject() ? value->value() : Value{})
                    .unwrap();
                exports.push({rstd::move(name), value.unwrap()});
                linked.records().push(LinkedModuleGraph::Record{
                    ModuleInstance(rstd::move(exports), rstd::move(lexical),
                                   rstd::move(namespace_object), realm().identity()),
                    {}});
            } else if (rstd_try(graph.is_host(id))) {
                Vec<HostModuleExport> exports;
                for (const auto &entry : rstd_try(graph.host_exports(id))) {
                    auto rooted = heap_.root(entry.value.value());
                    if (rooted.is_err())
                        return Err(Diagnostic{DiagnosticKind::HostError,
                                              {},
                                              "host module export belongs to another heap"_str});
                    heap_.create_binding(lexical.value(), JsString(entry.name), true).unwrap();
                    heap_.initialize_binding(lexical.value(), entry.name, Value{}).unwrap();
                    exports.push(HostModuleExport{JsString(entry.name), rooted.unwrap()});
                }
                linked.records().push(LinkedModuleGraph::Record{
                    ModuleInstance(rstd::move(exports), rstd::move(lexical),
                                   rstd::move(namespace_object), realm().identity()),
                    {}});
            } else if (rstd_try(graph.is_json(id))) {
                OperationContext context{*this};
                const auto *document = rstd_try(graph.json_document(id));
                auto json_value =
                    rstd_try(builtins::json::realize(context, *document, document->root(), {}));
                auto default_name = string("default"_str);
                heap_.create_binding(lexical.value(), JsString(default_name), true).unwrap();
                heap_.initialize_binding(lexical.value(), default_name, Value{}).unwrap();
                linked.records().push(LinkedModuleGraph::Record{
                    ModuleInstance(rstd::move(json_value), rstd::move(lexical),
                                   rstd::move(namespace_object), realm().identity()),
                    {}});
            } else {
                auto script = rstd_try(graph.script(id));
                realm().environment().instantiate_module(script.global_scope(), lexical.value());
                linked.records().push(LinkedModuleGraph::Record{
                    ModuleInstance(ScriptOrModule(rstd::move(script), realm().identity()),
                                   rstd::move(lexical), rstd::move(namespace_object)),
                    {}});
            }
        }
        for (usize i{first_new}; i < linked.records().len(); ++i) {
            auto &record = linked.records()[i];
            record.cycle_root = i;
            if (!record.instance.has_source_text())
                continue;
            for (const auto &entry : record.instance.script().import_entries()) {
                auto target = rstd_try(graph.requested(linked.ids()[i], entry.request));
                if (entry.kind == ImportNameKind::Namespace) {
                    heap_
                        .create_binding(record.instance.environment_.value(),
                                        JsString(entry.local_name), false, true)
                        .unwrap();
                    heap_
                        .initialize_binding(
                            record.instance.environment_.value(), entry.local_name,
                            record.instance.script().module_requests()[entry.request].phase ==
                                    ImportPhase::Defer
                                ? deferred_namespace(linked, index_of(target),
                                                     index_of(target) < first_new)
                                : linked.records()[index_of(target)]
                                      .instance.namespace_object_.value())
                        .unwrap();
                    continue;
                }
                auto resolved = rstd_try(graph.resolve_export(target, entry.import_name));
                if (resolved.is_Namespace()) {
                    heap_
                        .create_binding(record.instance.environment_.value(),
                                        JsString(entry.local_name), false, true)
                        .unwrap();
                    heap_
                        .initialize_binding(
                            record.instance.environment_.value(), entry.local_name,
                            linked.records()[index_of(resolved.as_Namespace().module)]
                                .instance.namespace_object_.value())
                        .unwrap();
                    continue;
                }
                rstd_assert(resolved.is_Binding());
                auto &source = linked.records()[index_of(resolved.as_Binding().module)];
                heap_
                    .create_import_binding(
                        record.instance.environment_.value(), JsString(entry.local_name),
                        source.instance.environment_.value(), JsString(resolved.as_Binding().name))
                    .unwrap();
            }
            Vec<usize> deferred;
            for (usize request{}; request < rstd_try(graph.request_count(linked.ids()[i]));
                 ++request) {
                auto target = index_of(rstd_try(graph.requested(linked.ids()[i], request)));
                if (rstd_try(graph.is_deferred(linked.ids()[i], request)))
                    deferred.push(usize(target));
                else {
                    auto phase = record.instance.script().module_requests()[request].phase;
                    if (phase != ImportPhase::Source)
                        record.requests.push({target, phase == ImportPhase::Defer});
                }
            }
            if (!deferred.is_empty()) {
                auto evaluate = [this, weak = linked.storage_.downgrade(),
                                 targets = rstd::move(deferred)](
                                    HostContext, Value, slice<Value> arguments,
                                    slice<Value>) -> Result<Completion, Diagnostic> {
                    auto storage = weak.upgrade();
                    if (!storage)
                        return Ok(type_error("deferred module graph was released"_str));
                    LinkedModuleGraph graph;
                    graph.storage_ = storage.unwrap();
                    if (arguments.len() == usize(1) && arguments[usize()].is_Object()) {
                        auto object = arguments[usize()].as_Object().id;
                        for (auto target : targets)
                            if (id(graph.records()[target].instance.namespace_object_) == object)
                                return evaluate_deferred(graph, target);
                    }
                    return Ok(type_error("expected a deferred dependency namespace"_str));
                };
                auto function = make_host_function("evaluate"_str, 1, rstd::move(evaluate));
                auto meta = rstd_try(module_import_meta(record.instance));
                if (!function || !heap_
                                      .define_data_property(
                                          id(meta), {string("evaluate"_str), function->value()})
                                      .unwrap_or(false))
                    return Err(Diagnostic{DiagnosticKind::HostError,
                                          {},
                                          "cannot install deferred module evaluator"_str});
            }
        }
        for (usize i{first_new}; i < linked.records().len(); ++i) {
            auto &record = linked.records()[i];
            if (!record.instance.has_source_text())
                continue;
            ContextGuard context(*this);
            activate_module(record.instance.environment_.value(), record.instance.realm_id());
            context_->set_active_script(Some(ScriptOrModule(record.instance.script_or_module())))
                .unwrap();
            instantiate_functions(record.instance.script(), record.instance.script().global_scope(),
                                  record.instance.environment_.value(), false, false, true)
                .unwrap();
        }
        for (usize i{first_new}; i < linked.records().len(); ++i) {
            auto &record = linked.records()[i];
            Vec<ModuleNamespaceExport> exports;
            auto names = rstd_try(graph.get_exported_names(linked.ids()[i]));
            for (const auto &name : names) {
                auto resolution = rstd_try(graph.resolve_export(linked.ids()[i], name));
                if (resolution.is_Missing() || resolution.is_Ambiguous())
                    continue;
                if (resolution.is_Namespace()) {
                    auto &target = linked.records()[index_of(resolution.as_Namespace().module)];
                    exports.push(ModuleNamespaceExport{
                        JsString(name), target.instance.environment_.value(), JsString{},
                        Some(target.instance.namespace_object_.value().as_Object().id)});
                } else {
                    auto &target = linked.records()[index_of(resolution.as_Binding().module)];
                    exports.push(ModuleNamespaceExport{
                        JsString(name), target.instance.environment_.value(),
                        JsString(resolution.as_Binding().name), None<ObjectId>()});
                }
            }
            heap_
                .set_module_namespace_exports(
                    record.instance.namespace_object_.value().as_Object().id, rstd::move(exports))
                .unwrap();
            if (record.deferred_namespace)
                heap_
                    .copy_deferred_exports(id(record.instance.namespace_object_),
                                           id(*record.deferred_namespace))
                    .unwrap();
        }
        return Ok(rstd::empty{});
    }

    auto link_module_graph(const ModuleGraph &graph, ModuleId root)
        -> Result<LinkedModuleGraph, Diagnostic> {
        LinkedModuleGraph linked;
        rstd_try(extend_module_graph(linked, graph, root));
        for (usize i{}; i < linked.ids().len(); ++i)
            if (linked.ids()[i] == root) {
                linked.set_root(i);
                return Ok(rstd::move(linked));
            }
        rstd::panic("module graph root is not reachable");
    }

  private:
    auto evaluate_module_body(ModuleInstance &module, RunOptions options, bool reset_limits)
        -> Result<Execution, Diagnostic> {
        if (!owns_realm(module.realm_id()))
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "module belongs to another runtime"_str});
        if (module.is_host()) {
            if (!module.evaluated_) {
                for (const auto &entry : module.host_values_)
                    heap_
                        .set_binding(module.environment_.value(), entry.name, entry.value.value(),
                                     true)
                        .unwrap();
                module.evaluated_ = true;
            }
            return Ok(Execution(heap_.root(Value{}).unwrap(), Completion::normal(Value{})));
        }
        if (module.is_json()) {
            if (!module.evaluated_) {
                heap_
                    .set_binding(module.environment_.value(), string("default"_str),
                                 module.json_value_->value(), true)
                    .unwrap();
                module.evaluated_ = true;
            }
            return Ok(Execution(heap_.root(Value{}).unwrap(), Completion::normal(Value{})));
        }
        if (module.has_top_level_await())
            return Err(Diagnostic{DiagnosticKind::UnsupportedFeature,
                                  {},
                                  "top-level await evaluation is not implemented"_str});
        if (module.failure_.is_some())
            return Err(Diagnostic(*module.failure_));
        if (module.evaluated_) {
            auto result = module.error_.is_some() ? Completion::throw_(module.error_->value())
                                                  : Completion::normal(Value{});
            return Ok(Execution(heap_.root(*result.value()).unwrap(), rstd::move(result)));
        }
        EntryGuard active(*this);
        ContextGuard context(*this);
        activate_module(module.environment_.value(), module.realm_id());
        context_->set_active_script(Some(ScriptOrModule(module.script_or_module()))).unwrap();
        if (reset_limits)
            initialize_limits(options);
        auto executed = evaluate_script_body(module.script());
        if (executed.is_err()) {
            module.failure_ = Some(executed.unwrap_err());
            return Err(Diagnostic(*module.failure_));
        }
        auto result = executed.unwrap();
        module.evaluated_ = true;
        if (result.kind() == CompletionKind::Throw)
            module.error_ = Some(heap_.root(*result.value()).unwrap());
        result = module.error_.is_some() ? Completion::throw_(module.error_->value())
                                         : Completion::normal(Value{});
        return Ok(Execution(heap_.root(*result.value()).unwrap(), rstd::move(result)));
    }

    static auto module_completion(const Execution &execution) -> Completion {
        const auto &result = execution.completion();
        return result.kind() == CompletionKind::Throw ? Completion::throw_(*result.value())
                                                      : Completion::normal(Value{});
    }
    auto settle_module_capability(LinkedModuleGraph &graph, usize index, bool reject, Value value)
        -> Result<rstd::empty, Diagnostic> {
        auto &record = graph.records()[index];
        if (record.top_level_capability.is_none())
            return Ok(rstd::empty{});
        OperationContext context{*this};
        auto capability = *record.top_level_capability;
        rstd_try(builtins::promise::call_one(
            context, reject ? capability.reject : capability.resolve, value, {}));
        return Ok(rstd::empty{});
    }
    auto execute_async_module(LinkedModuleGraph &graph, usize index)
        -> Result<rstd::empty, Diagnostic> {
        auto &module = graph.records()[index].instance;
        EntryGuard active(*this);
        ContextGuard restore(*this);
        activate_module(module.environment_.value(), module.realm_id());
        context_->set_active_script(Some(ScriptOrModule(module.script_or_module()))).unwrap();
        Option<Rc<bytecode::Code>> prepared;
        if (options_.bytecode) {
            prepared = rstd_try(prepare_bytecode(module.script(), None()));
            if (prepared.is_none())
                rstd_try(bytecode_fallback(module.script(), None()));
        }
        OperationContext operations{*this};
        auto created = rstd_try(
            builtins::promise::capability(operations, realm().promise_constructor().value(), {}));
        rstd_assert(created.is_Capability());
        auto capability = created.as_Capability().value;
        auto roots = builtins::promise::retain(operations, capability);
        auto execution = heap_.make_async_execution(capability).unwrap();
        auto execution_value = execution.value();
        auto job = module_jobs_.len();
        module_jobs_.push(Some(ModuleJob{graph.storage_, usize(index), rstd::move(execution)}));
        auto fulfilled = make_builtin(NativeFunction::Closure, ""_str, 0,
                                      NativeClosure::ModuleExecution(job, false));
        auto rejected = make_builtin(NativeFunction::Closure, ""_str, 1,
                                     NativeClosure::ModuleExecution(job, true));
        (void)builtins::promise::perform_then(operations, capability.promise, fulfilled.value(),
                                              rejected.value());
        auto body = prepared.is_some()
                        ? InterpreterExecution(bytecode::Execution(Rc<bytecode::Code>(*prepared),
                                                                   context_->snapshot(), true))
                        : InterpreterExecution(
                              StatementExecution::script(module.script(), context_->snapshot()));
        auto result = drive_async(execution_value, rstd::move(body), {});
        if (result.is_err()) {
            module_jobs_[job] = None<ModuleJob>();
            return Err(result.unwrap_err());
        }
        return Ok(rstd::empty{});
    }
    void gather_available_module_ancestors(LinkedModuleGraph &graph, usize index,
                                           Vec<usize> &ready) {
        for (auto parent : graph.records()[index].async_parents) {
            auto &record = graph.records()[parent];
            if (graph.records()[record.cycle_root].instance.error_.is_some())
                continue;
            bool found = false;
            for (auto member : ready)
                found |= member == parent;
            if (found)
                continue;
            rstd_assert(record.pending_async_dependencies != usize());
            --record.pending_async_dependencies;
            if (record.pending_async_dependencies == usize()) {
                ready.push(usize(parent));
                if (!record.instance.has_top_level_await())
                    gather_available_module_ancestors(graph, parent, ready);
            }
        }
    }
    auto reject_async_module(LinkedModuleGraph &graph, usize index, Value error)
        -> Result<rstd::empty, Diagnostic> {
        auto &record = graph.records()[index];
        if (record.status == LinkedModuleGraph::EvaluationStatus::Evaluated)
            return Ok(rstd::empty{});
        record.status = LinkedModuleGraph::EvaluationStatus::Evaluated;
        record.async_order = None<usize>();
        record.instance.evaluated_ = true;
        record.instance.error_ = Some(heap_.root(error).unwrap());
        rstd_try(settle_module_capability(graph, index, true, error));
        for (auto parent : record.async_parents)
            rstd_try(reject_async_module(graph, parent, error));
        return Ok(rstd::empty{});
    }
    void fail_async_module(LinkedModuleGraph &graph, usize index, const Diagnostic &error) {
        auto &record = graph.records()[index];
        if (record.instance.failure_.is_some())
            return;
        record.status = LinkedModuleGraph::EvaluationStatus::Evaluated;
        record.async_order = None<usize>();
        record.instance.failure_ = Some(Diagnostic(error));
        record.top_level_capability = None<PromiseCapability>();
        record.capability_roots = {};
        for (auto parent : record.async_parents)
            fail_async_module(graph, parent, error);
    }
    auto fulfill_async_module(LinkedModuleGraph &graph, usize index)
        -> Result<rstd::empty, Diagnostic> {
        auto &record = graph.records()[index];
        if (record.status == LinkedModuleGraph::EvaluationStatus::Evaluated)
            return Ok(rstd::empty{});
        record.status = LinkedModuleGraph::EvaluationStatus::Evaluated;
        record.async_order = None<usize>();
        record.instance.evaluated_ = true;
        rstd_try(settle_module_capability(graph, index, false, Value{}));
        Vec<usize> ready;
        gather_available_module_ancestors(graph, index, ready);
        for (usize i{}; i < ready.len(); ++i) {
            usize earliest = i;
            for (usize j{i + usize(1)}; j < ready.len(); ++j)
                if (*graph.records()[ready[j]].async_order <
                    *graph.records()[ready[earliest]].async_order)
                    earliest = j;
            auto current = ready[i];
            ready[i] = ready[earliest];
            ready[earliest] = current;
        }
        for (auto parent : ready) {
            if (graph.records()[parent].status == LinkedModuleGraph::EvaluationStatus::Evaluated)
                continue;
            if (graph.records()[parent].instance.has_top_level_await()) {
                auto started = execute_async_module(graph, parent);
                if (started.is_err()) {
                    auto error = started.unwrap_err();
                    fail_async_module(graph, parent, error);
                    return Err(rstd::move(error));
                }
                continue;
            }
            auto executed = evaluate_module_body(graph.records()[parent].instance, options_, false);
            if (executed.is_err()) {
                auto error = executed.unwrap_err();
                fail_async_module(graph, parent, error);
                return Err(rstd::move(error));
            }
            auto completion = module_completion(executed.unwrap());
            if (completion.abrupt()) {
                rstd_try(reject_async_module(graph, parent, *completion.value()));
                continue;
            }
            graph.records()[parent].status = LinkedModuleGraph::EvaluationStatus::Evaluated;
            graph.records()[parent].async_order = None<usize>();
            rstd_try(settle_module_capability(graph, parent, false, Value{}));
        }
        return Ok(rstd::empty{});
    }
    auto resume_module_execution(usize job, bool reject, Value value)
        -> Result<Completion, Diagnostic> {
        if (job >= module_jobs_.len() || module_jobs_[job].is_none())
            return Ok(Completion::normal(Value{}));
        auto registered = module_jobs_[job].take().unwrap();
        LinkedModuleGraph graph;
        graph.storage_ = rstd::move(registered.storage);
        if (reject)
            rstd_try(reject_async_module(graph, registered.index, value));
        else
            rstd_try(fulfill_async_module(graph, registered.index));
        return Ok(Completion::normal(Value{}));
    }
    auto evaluate_graph_record(LinkedModuleGraph &graph, usize index, Vec<usize> &stack,
                               usize &next_index, unsigned depth)
        -> Result<Completion, Diagnostic> {
        if (depth > options_.max_depth)
            return Err(Diagnostic{
                DiagnosticKind::ResourceLimit, {}, "module dependency depth exceeded"_str});
        if (graph.records()[index].status == LinkedModuleGraph::EvaluationStatus::Evaluating)
            return Ok(Completion::normal(Value{}));
        if (graph.records()[index].status == LinkedModuleGraph::EvaluationStatus::Evaluated ||
            graph.records()[index].status == LinkedModuleGraph::EvaluationStatus::EvaluatingAsync) {
            if (graph.records()[index].instance.failure_.is_some())
                return Err(Diagnostic(*graph.records()[index].instance.failure_));
            if (graph.records()[index].instance.error_.is_some())
                return Ok(Completion::throw_(graph.records()[index].instance.error_->value()));
            return Ok(Completion::normal(Value{}));
        }
        graph.records()[index].status = LinkedModuleGraph::EvaluationStatus::Evaluating;
        graph.records()[index].dfs_index = next_index;
        graph.records()[index].ancestor_index = next_index++;
        graph.records()[index].pending_async_dependencies = usize();
        stack.push(usize(index));
        Vec<usize> dependencies;
        for (auto request : graph.records()[index].requests) {
            if (request.defer)
                gather_async(graph, request.target, dependencies);
            else
                dependencies.push(usize(request.target));
        }
        for (auto dependency : dependencies) {
            auto evaluated = evaluate_graph_record(graph, dependency, stack, next_index, depth + 1);
            auto completion = rstd_try(rstd::move(evaluated));
            if (completion.abrupt())
                return Ok(rstd::move(completion));
            auto required_index = dependency;
            if (graph.records()[required_index].status ==
                LinkedModuleGraph::EvaluationStatus::Evaluating) {
                if (graph.records()[required_index].ancestor_index <
                    graph.records()[index].ancestor_index)
                    graph.records()[index].ancestor_index =
                        graph.records()[required_index].ancestor_index;
            } else {
                required_index = graph.records()[required_index].cycle_root;
                if (graph.records()[required_index].instance.error_.is_some())
                    return Ok(Completion::throw_(
                        graph.records()[required_index].instance.error_->value()));
            }
            auto &required = graph.records()[required_index];
            if (required.async_order.is_some()) {
                ++graph.records()[index].pending_async_dependencies;
                required.async_parents.push(usize(index));
            }
        }
        if (graph.records()[index].pending_async_dependencies != usize() ||
            graph.records()[index].instance.has_top_level_await()) {
            graph.records()[index].async_order = Some(++next_module_async_order_);
            if (graph.records()[index].pending_async_dependencies == usize())
                rstd_try(execute_async_module(graph, index));
        } else {
            auto evaluated =
                rstd_try(evaluate_module_body(graph.records()[index].instance, options_, false));
            auto completion = module_completion(evaluated);
            if (completion.abrupt())
                return Ok(rstd::move(completion));
        }
        if (graph.records()[index].ancestor_index == graph.records()[index].dfs_index) {
            for (;;) {
                auto member = stack.pop().unwrap();
                auto &finished = graph.records()[member];
                finished.status = finished.async_order.is_some()
                                      ? LinkedModuleGraph::EvaluationStatus::EvaluatingAsync
                                      : LinkedModuleGraph::EvaluationStatus::Evaluated;
                finished.cycle_root = index;
                if (member == index)
                    break;
            }
        }
        return Ok(Completion::normal(Value{}));
    }

    auto evaluate_graph_entry(LinkedModuleGraph &graph, usize index)
        -> Result<Completion, Diagnostic> {
        Vec<usize> stack;
        usize next_index{};
        auto evaluated = evaluate_graph_record(graph, index, stack, next_index, 0);
        if (evaluated.is_err()) {
            auto error = evaluated.unwrap_err();
            for (auto member : stack) {
                auto &unfinished = graph.records()[member];
                unfinished.status = LinkedModuleGraph::EvaluationStatus::Evaluated;
                unfinished.instance.failure_ = Some(Diagnostic(error));
            }
            graph.records()[index].instance.failure_ = Some(Diagnostic(error));
            return Err(rstd::move(error));
        }
        auto result = evaluated.unwrap();
        if (result.abrupt())
            for (auto member : stack) {
                auto &unfinished = graph.records()[member];
                unfinished.status = LinkedModuleGraph::EvaluationStatus::Evaluated;
                unfinished.async_order = None<usize>();
                unfinished.instance.evaluated_ = true;
                unfinished.instance.error_ = Some(heap_.root(*result.value()).unwrap());
            }
        return Ok(rstd::move(result));
    }

    static auto module_cycle_evaluated(const LinkedModuleGraph &graph, usize index) -> bool {
        const auto &record = graph.records()[index];
        return graph.records()[record.cycle_root].status ==
               LinkedModuleGraph::EvaluationStatus::Evaluated;
    }
    static void gather_async(const LinkedModuleGraph &graph, usize index, Vec<usize> &out) {
        using Status = LinkedModuleGraph::EvaluationStatus;
        Vec<usize> pending;
        pending.push(usize(index));
        rstd::collections::HashSet<usize> visited;
        while (!pending.is_empty()) {
            auto next = pending.pop().unwrap();
            if (!visited.insert(usize(next)))
                continue;
            const auto &record = graph.records()[next];
            if (record.status == Status::Evaluating || module_cycle_evaluated(graph, next))
                continue;
            if (record.instance.has_top_level_await()) {
                out.push(usize(next));
                continue;
            }
            for (auto i = record.requests.len(); i > usize();)
                pending.push(usize(record.requests[--i].target));
        }
    }
    auto evaluate_deferred(LinkedModuleGraph &graph, usize index)
        -> Result<Completion, Diagnostic> {
        using Status = LinkedModuleGraph::EvaluationStatus;
        if (!owns_realm(graph.records()[index].instance.realm_id()))
            return Ok(type_error("module belongs to another runtime"_str));
        // A nested synchronous walk may not join an active DFS stack or start async work.
        Vec<usize> pending;
        pending.push(usize(index));
        rstd::collections::HashSet<usize> visited;
        while (!pending.is_empty()) {
            auto next = pending.pop().unwrap();
            if (!visited.insert(usize(next)))
                continue;
            const auto &record = graph.records()[next];
            if (record.status == Status::Evaluating)
                return Ok(type_error("cannot synchronously evaluate a module cycle"_str));
            if (module_cycle_evaluated(graph, next))
                continue;
            if (record.status == Status::EvaluatingAsync || record.instance.has_top_level_await())
                return Ok(
                    type_error("cannot synchronously evaluate a graph with top-level await"_str));
            for (auto request : record.requests)
                pending.push(usize(request.target));
        }
        CounterGuard evaluating(active_module_evaluations_);
        auto result = rstd_try(evaluate_graph_entry(graph, index));
        if (result.abrupt())
            return Ok(rstd::move(result));
        return Ok(Completion::normal(graph.records()[index].instance.namespace_object_.value()));
    }

  public:
    auto evaluate_module(ModuleInstance &module, RunOptions options = {})
        -> Result<Execution, Diagnostic> {
        return evaluate_module_body(module, options, true);
    }

    auto evaluate_linked_module_async(LinkedModuleGraph &graph, usize index, RunOptions options)
        -> Result<Execution, Diagnostic> {
        if (active_module_evaluations_ != 0)
            return Err(Diagnostic{DiagnosticKind::HostError,
                                  {},
                                  "module graph evaluation is already in progress"_str});
        CounterGuard evaluating(active_module_evaluations_);
        for (const auto &record : graph.records()) {
            if (!owns_realm(record.instance.realm_id()))
                return Err(Diagnostic{
                    DiagnosticKind::HostError, {}, "module graph belongs to another runtime"_str});
        }
        if (graph.records()[index].status == LinkedModuleGraph::EvaluationStatus::Evaluating)
            return Err(Diagnostic{DiagnosticKind::HostError,
                                  {},
                                  "module graph evaluation is already in progress"_str});
        if (graph.records()[index].status != LinkedModuleGraph::EvaluationStatus::Linked)
            index = graph.records()[index].cycle_root;
        if (graph.records()[index].instance.failure_.is_some())
            return Err(Diagnostic(*graph.records()[index].instance.failure_));
        if (graph.records()[index].top_level_capability.is_some()) {
            auto promise = graph.records()[index].top_level_capability->promise;
            return Ok(Execution(heap_.root(promise).unwrap(), Completion::normal(promise)));
        }
        ContextGuard evaluation(*this);
        set_current_realm(graph.records()[index].instance.realm_id());
        initialize_limits(options);
        OperationContext context{*this};
        auto created = rstd_try(
            builtins::promise::capability(context, realm().promise_constructor().value(), {}));
        rstd_assert(created.is_Capability());
        auto capability = created.as_Capability().value;
        graph.records()[index].top_level_capability = Some(PromiseCapability(capability));
        graph.records()[index].capability_roots = builtins::promise::retain(context, capability);
        auto evaluated = evaluate_graph_entry(graph, index);
        if (!evaluated) {
            graph.records()[index].top_level_capability = None<PromiseCapability>();
            graph.records()[index].capability_roots = {};
            return Err(evaluated.unwrap_err());
        }
        auto result = evaluated.unwrap();
        if (result.abrupt())
            rstd_try(settle_module_capability(graph, index, true, *result.value()));
        else if (graph.records()[index].status == LinkedModuleGraph::EvaluationStatus::Evaluated)
            rstd_try(settle_module_capability(graph, index, false, Value{}));
        return Ok(Execution(heap_.root(capability.promise).unwrap(),
                            Completion::normal(capability.promise)));
    }
    auto evaluate_linked_module(LinkedModuleGraph &graph, usize index, RunOptions options)
        -> Result<Execution, Diagnostic> {
        auto evaluated = rstd_try(evaluate_linked_module_async(graph, index, options));
        auto promise = *evaluated.completion().value();
        auto state = heap_.promise_snapshot(promise.as_Object().id).unwrap();
        auto result =
            state.state == PromiseState::Rejected
                ? Completion::throw_(state.result)
                : Completion::normal(state.state == PromiseState::Pending ? promise : Value{});
        return Ok(Execution(heap_.root(*result.value()).unwrap(), rstd::move(result)));
    }

    auto evaluate_module_graph_async(LinkedModuleGraph &graph, RunOptions options = {})
        -> Result<Execution, Diagnostic> {
        return evaluate_linked_module_async(graph, graph.root(), options);
    }
    auto import_deferred(LinkedModuleGraph &graph, ModuleId module, RunOptions options)
        -> Result<ImportResult, Diagnostic> {
        usize index{};
        while (index < graph.ids().len() && graph.ids()[index] != module)
            ++index;
        if (index == graph.ids().len() || !owns_realm(graph.records()[index].instance.realm_id()))
            return Err(Diagnostic{DiagnosticKind::HostError, {}, "unlinked deferred module"_str});
        auto object = deferred_namespace(graph, index, true);
        Vec<usize> dependencies;
        gather_async(graph, index, dependencies);
        if (dependencies.is_empty())
            return Ok(ImportResult{Completion::normal(object), {}});
        OperationContext context{*this};
        auto created = rstd_try(
            builtins::promise::capability(context, realm().promise_constructor().value(), {}));
        if (created.is_Abrupt())
            return Ok(ImportResult{rstd::move(created.as_Abrupt().completion), {}});
        auto capability = created.as_Capability().value;
        auto roots = builtins::promise::retain(context, capability);
        auto remaining = make_rc<usize>(dependencies.len());
        Vec<Value> captures;
        captures.push(Value(capability.resolve));
        auto fulfilled = make_host_function(
            ""_str, 1,
            [remaining](HostContext context, Value, slice<Value>,
                        slice<Value> captures) -> Result<Completion, Diagnostic> {
                auto counter = remaining;
                if (--*counter.get() == usize())
                    return context->call(captures[usize()], Value{}, {});
                return Ok(Completion::normal(Value{}));
            },
            rstd::move(captures));
        if (!fulfilled)
            return Err(Diagnostic{
                DiagnosticKind::HostError, {}, "cannot create async module reaction"_str});
        for (auto dep : dependencies) {
            auto execution = rstd_try(evaluate_linked_module_async(graph, dep, options));
            (void)builtins::promise::perform_then(context, *execution.completion().value(),
                                                  fulfilled->value(), capability.reject);
        }
        return Ok(ImportResult{Completion::normal(object), Some(Value(capability.promise))});
    }
    auto evaluate_module_graph_module_async(LinkedModuleGraph &graph, ModuleId module,
                                            RunOptions options = {})
        -> Result<Execution, Diagnostic> {
        for (usize i{}; i < graph.ids().len(); ++i)
            if (graph.ids()[i] == module)
                return evaluate_linked_module_async(graph, i, options);
        return Err(
            Diagnostic{DiagnosticKind::HostError, {}, "module is not linked in this graph"_str});
    }
    auto evaluate_module_graph(LinkedModuleGraph &graph, RunOptions options = {})
        -> Result<Execution, Diagnostic> {
        return evaluate_linked_module(graph, graph.root(), options);
    }
    auto evaluate_module_graph_module(LinkedModuleGraph &graph, ModuleId module,
                                      RunOptions options = {}) -> Result<Execution, Diagnostic> {
        for (usize i{}; i < graph.ids().len(); ++i)
            if (graph.ids()[i] == module)
                return evaluate_linked_module(graph, i, options);
        return Err(
            Diagnostic{DiagnosticKind::HostError, {}, "module is not linked in this graph"_str});
    }

    auto read_module_graph_export(const LinkedModuleGraph &graph, const JsString &name)
        -> Result<Execution, Diagnostic> {
        const auto &record = graph.records()[graph.root()];
        return read_module_export(record.instance, name);
    }
    auto read_module_graph_export_for(const LinkedModuleGraph &graph, ModuleId module,
                                      const JsString &name) -> Result<Execution, Diagnostic> {
        for (usize i{}; i < graph.ids().len(); ++i)
            if (graph.ids()[i] == module)
                return read_module_export(graph.records()[i].instance, name);
        return Err(
            Diagnostic{DiagnosticKind::HostError, {}, "module is not linked in this graph"_str});
    }
    auto module_graph_namespace(const LinkedModuleGraph &graph) -> Result<Execution, Diagnostic> {
        const auto &record = graph.records()[graph.root()];
        return module_namespace(record.instance);
    }
    auto module_graph_namespace_for(const LinkedModuleGraph &graph, ModuleId module)
        -> Result<Execution, Diagnostic> {
        for (usize i{}; i < graph.ids().len(); ++i)
            if (graph.ids()[i] == module)
                return module_namespace(graph.records()[i].instance);
        return Err(
            Diagnostic{DiagnosticKind::HostError, {}, "module is not linked in this graph"_str});
    }
    auto module_namespace(const ModuleInstance &module) -> Result<Execution, Diagnostic> {
        if (!owns_realm(module.realm_id()))
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "module belongs to another runtime"_str});
        auto value = module.namespace_object_.value();
        return Ok(Execution(heap_.root(value).unwrap(), Completion::normal(value)));
    }
    auto module_import_meta(const ModuleInstance &module) -> Result<Root, Diagnostic> {
        if (!owns_realm(module.realm_id()))
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "module belongs to another runtime"_str});
        return Ok(heap_.module_import_meta(module.environment_.value()).unwrap());
    }

    auto read_module_export(const ModuleInstance &module, const JsString &name)
        -> Result<Execution, Diagnostic> {
        if (!owns_realm(module.realm_id()))
            return Err(
                Diagnostic{DiagnosticKind::HostError, {}, "module belongs to another runtime"_str});
        auto target =
            heap_.module_namespace_export(module.namespace_object_.value().as_Object().id, name)
                .unwrap();
        if (target.is_none())
            return Err(Diagnostic{DiagnosticKind::HostError, {}, "unknown module export"_str});
        auto result = namespace_export_value(*target);
        return Ok(Execution(heap_.root(*result.value()).unwrap(), rstd::move(result)));
    }

    auto run(const Script &script, RunOptions options = {}) -> Result<Execution, Diagnostic> {
        if (script.is_module())
            return Err(Diagnostic{
                DiagnosticKind::UnsupportedFeature, {}, "use the module evaluation interface"_str});
        bool reset_limits = active_entries_ == 0;
        EntryGuard active(*this);
        ContextGuard context(*this);
        context_->set_lexical(heap_.root(realm().environment().lexical()).unwrap()).unwrap();
        context_->set_variable(None()).unwrap();
        context_->set_private_environment(PrivateEnvironment{});
        context_->set_strict(script.strict());
        context_->set_generator_kind(GeneratorKind::None);
        context_->set_active_script(Some(ScriptOrModule(Script(script), realm().identity())))
            .unwrap();
        if (reset_limits)
            initialize_limits(options);
        auto declarations = realm().environment().instantiate(script.global_scope());
        auto result = Completion::normal();
        if (declarations.is_err())
            result = binding_error(declarations.unwrap_err());
        else {
            instantiate_functions(script, script.global_scope(), context_->lexical().value(), true)
                .unwrap();
            realm().environment().instantiate_variables(script.global_scope());
            result = rstd_try(evaluate_script_body(script));
        }
        result = rstd::move(result).update_empty(Value{});
        auto root = heap_.root(*result.value()).unwrap();
        return Ok(Execution(rstd::move(root), rstd::move(result)));
    }
};

} // namespace vecjs
