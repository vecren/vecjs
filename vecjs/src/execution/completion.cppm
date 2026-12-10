module;
#include <rstd/macro.hpp>

export module vecjs:execution.completion;
export import :core.value.core;
import rstd;

using namespace rstd::prelude;

export namespace vecjs {

enum class CompletionKind { Normal, Throw, Return, Break, Continue };

class Completion {
    CompletionKind kind_;
    Option<Value> value_;
    Option<JsString> target_;

    Completion(CompletionKind kind, Option<Value> value, Option<JsString> target = None())
        : kind_(kind), value_(rstd::move(value)), target_(rstd::move(target)) {}

  public:
    static auto normal() -> Completion { return {CompletionKind::Normal, None()}; }
    static auto normal(Value value) -> Completion {
        return {CompletionKind::Normal, Some(rstd::move(value))};
    }
    static auto throw_(Value value) -> Completion {
        return {CompletionKind::Throw, Some(rstd::move(value))};
    }
    static auto return_(Value value) -> Completion {
        return {CompletionKind::Return, Some(rstd::move(value))};
    }
    static auto break_(Option<JsString> target = None()) -> Completion {
        return {CompletionKind::Break, None(), rstd::move(target)};
    }
    static auto continue_(Option<JsString> target = None()) -> Completion {
        return {CompletionKind::Continue, None(), rstd::move(target)};
    }
    template <class Visit> void trace(Visit &visit) const {
        if (value_.is_some())
            visit(*value_);
    }
    auto kind() const -> CompletionKind { return kind_; }
    auto abrupt() const -> bool { return kind_ != CompletionKind::Normal; }
    auto value() const -> const Option<Value> & { return value_; }
    auto take_value() && -> Value { return rstd::move(*value_); }
    auto target() const -> const Option<JsString> & { return target_; }
    auto update_empty(Value value) && -> Completion {
        if (value_.is_none())
            value_ = Some(rstd::move(value));
        return rstd::move(*this);
    }
};

class ValueResult {
    Value value_;
    bool thrown_{};

    ValueResult(Value &&value, bool thrown) : value_(rstd::move(value)), thrown_(thrown) {}

  public:
    static auto normal(Value value) -> ValueResult {
        return {rstd::move(value), false};
    }
    static auto from_completion(Completion &&completion) -> ValueResult {
        const bool thrown = completion.kind() == CompletionKind::Throw;
        rstd_assert(thrown || completion.kind() == CompletionKind::Normal);
        return {completion.value().is_some() ? rstd::move(completion).take_value() : Value{},
                thrown};
    }
    auto abrupt() const -> bool { return thrown_; }
    auto take_value() && -> Value { return rstd::move(value_); }
    auto into_completion() && -> Completion {
        return thrown_ ? Completion::throw_(rstd::move(value_))
                       : Completion::normal(rstd::move(value_));
    }
};

} // namespace vecjs
