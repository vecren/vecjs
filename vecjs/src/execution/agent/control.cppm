export module vecjs:execution.agent.control;
export import :core.array.shared;
import rstd;
using rstd::sync::Arc;
using rstd::sync::Mutex;
using namespace rstd::prelude;

export namespace vecjs {
class AgentControl {
    using Cancellation = Arc<SharedArrayBufferData::WaitCancellation>;
    struct State {
        bool stopped{};
        Vec<Cancellation> waits;
        Vec<AgentEventQueue> queues;
    };
    using Storage = Arc<Mutex<State>>;
    Storage storage_;
    explicit AgentControl(Storage storage) : storage_(rstd::move(storage)) {}

  public:
    class WaitRegistration {
        Storage storage_;
        Cancellation cancellation_;
        WaitRegistration(Storage storage, Cancellation cancellation)
            : storage_(rstd::move(storage)), cancellation_(rstd::move(cancellation)) {}
        friend class AgentControl;
        void remove() {
            if (!storage_)
                return;
            auto state = storage_->lock_mut().unwrap();
            for (usize i{}; i < state->waits.len(); ++i) {
                if (Cancellation::ptr_eq(state->waits[i], cancellation_)) {
                    (void)state->waits.remove(i);
                    return;
                }
            }
        }

      public:
        WaitRegistration(const WaitRegistration &) = delete;
        WaitRegistration(WaitRegistration &&) = default;
        auto operator=(const WaitRegistration &) -> WaitRegistration & = delete;
        auto operator=(WaitRegistration &&other) -> WaitRegistration & {
            if (this != &other) {
                remove();
                storage_ = rstd::move(other.storage_);
                cancellation_ = rstd::move(other.cancellation_);
            }
            return *this;
        }
        ~WaitRegistration() { remove(); }
    };

    AgentControl() : storage_(Storage::make()) {}
    auto share() const -> AgentControl { return AgentControl(storage_.clone()); }
    auto stop_requested() const -> bool {
        auto state = storage_->lock().unwrap();
        return state->stopped;
    }
    auto has_registered_waits() const -> bool {
        auto state = storage_->lock().unwrap();
        return !state->waits.is_empty();
    }
    auto register_wait(const SharedArrayBufferData::WaitHandle &handle) const -> WaitRegistration {
        auto cancellation = Cancellation::make(handle.cancellation());
        auto state = storage_->lock_mut().unwrap();
        if (state->stopped)
            cancellation->cancel();
        else
            state->waits.push(cancellation.clone());
        return WaitRegistration(storage_.clone(), rstd::move(cancellation));
    }
    auto wait(const SharedArrayBufferData::WaitHandle &handle) const -> AtomicWaitStatus {
        auto registration = register_wait(handle);
        return handle.wait();
    }
    void attach_job_queue(const AgentEventQueue &queue) const {
        auto state = storage_->lock_mut().unwrap();
        if (state->stopped) {
            queue.close();
            return;
        }
        for (const auto &existing : state->queues)
            if (existing.same_queue(queue))
                return;
        state->queues.push(queue.share());
    }
    void detach_job_queue(const AgentEventQueue &queue) const {
        auto state = storage_->lock_mut().unwrap();
        for (usize i{}; i < state->queues.len(); ++i) {
            if (state->queues[i].same_queue(queue)) {
                (void)state->queues.remove(i);
                return;
            }
        }
    }
    void request_stop() const {
        auto state = storage_->lock_mut().unwrap();
        if (state->stopped)
            return;
        state->stopped = true;
        for (const auto &cancellation : state->waits)
            cancellation->cancel();
        for (const auto &queue : state->queues)
            queue.close();
    }
};
} // namespace vecjs
