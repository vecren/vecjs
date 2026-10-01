export module vecjs:execution.interpreter.suspension;
export import :core.value.core;

export namespace vecjs {
enum class SuspensionKind { Yield, Await };
struct ExecutionSuspension {
    Value value;
    bool iterator_result{};
    SuspensionKind kind{SuspensionKind::Yield};
};
} // namespace vecjs
