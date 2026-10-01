module;
#include <rstd/enum.hpp>
#include <rstd/macro.hpp>

export module vecjs:execution.agent.event;
import rstd;
using ::alloc::collections::VecDeque;
using rstd::sync::Arc;
using rstd::sync::Condvar;
using rstd::sync::Mutex;
using rstd::time::Duration;
using rstd::time::Instant;
using namespace rstd::prelude;

export namespace vecjs {
enum class AtomicWaitStatus { Waiting, Ok, NotEqual, TimedOut, Cancelled };
class AgentEvent {
    RSTD_ENUM(AgentEvent, (LocalJob, (usize token;)),
              (WaitResolved, (usize token; AtomicWaitStatus status;)))
};

class AgentEventQueue {
    struct State {
        VecDeque<AgentEvent> events;
        Option<AgentEvent> restored;
        Condvar available;
        bool closed{};
    };
    using Storage = Arc<Mutex<State>>;
    Storage storage_;
    explicit AgentEventQueue(Storage storage) : storage_(rstd::move(storage)) {}

  public:
    AgentEventQueue() : storage_(Storage::make()) {}
    auto share() const -> AgentEventQueue { return AgentEventQueue(storage_.clone()); }
    auto same_queue(const AgentEventQueue &other) const -> bool {
        return Storage::ptr_eq(storage_, other.storage_);
    }
    auto enqueue(AgentEvent event) const -> bool {
        auto state = storage_->lock_mut().unwrap();
        if (state->closed)
            return false;
        state->events.push_back(rstd::move(event));
        state->available.notify_all();
        return true;
    }
    auto pop() const -> Option<AgentEvent> {
        auto state = storage_->lock_mut().unwrap();
        if (state->restored.is_some())
            return state->restored.take();
        return state->events.pop_front();
    }
    // A consumer must pop its restored event before restoring another.
    auto restore_front(AgentEvent event) const -> bool {
        auto state = storage_->lock_mut().unwrap();
        if (state->closed || state->restored.is_some())
            return false;
        state->restored = Some(rstd::move(event));
        state->available.notify_all();
        return true;
    }
    auto has_events() const -> bool {
        auto state = storage_->lock().unwrap();
        return state->restored.is_some() || !state->events.is_empty();
    }
    auto wait(Option<Duration> timeout) const -> bool {
        auto start = Instant::now();
        auto state = storage_->lock_mut().unwrap();
        while (!state->closed && state->restored.is_none() && state->events.is_empty()) {
            if (timeout.is_some()) {
                auto remaining = timeout->checked_sub(start.elapsed());
                if (remaining.is_none() || remaining->is_zero())
                    break;
                (void)state->available.wait_timeout(state, *remaining);
            } else {
                state->available.wait(state);
            }
        }
        return state->restored.is_some() || !state->events.is_empty();
    }
    void close() const {
        auto state = storage_->lock_mut().unwrap();
        state->closed = true;
        state->events = {};
        state->restored = None<AgentEvent>();
        state->available.notify_all();
    }
};

struct AtomicWaitTarget {
    AgentEventQueue queue;
    usize token;
};
struct AtomicNotification {
    usize count;
    Vec<AgentEvent> local;
};
} // namespace vecjs
