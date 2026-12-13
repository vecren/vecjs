module;
#include <rstd/macro.hpp>

export module vecjs:core.array.shared;
import rstd;
import :core.array.buffer;
export import :execution.agent.event;
using rstd::sync::Arc;
using rstd::sync::Condvar;
using rstd::sync::Mutex;
using rstd::time::Duration;
using rstd::time::Instant;
using namespace rstd::prelude;

export namespace vecjs {
struct SharedArrayBufferSnapshot {
    usize byte_length;
    usize max_byte_length;
    bool growable;
};

class SharedArrayBufferData {
    struct WaitRecord {
        usize offset;
        // Access is serialized by the shared buffer's State mutex.
        mutable AtomicWaitStatus status{AtomicWaitStatus::Waiting};
        Instant start{Instant::now()};
        Option<Duration> timeout;
        Condvar notification;
        Option<AtomicWaitTarget> target;

        WaitRecord(usize position, Option<Duration> duration, Option<AtomicWaitTarget> receiver)
            : offset(position), timeout(duration), target(rstd::move(receiver)) {}
        auto expired() const -> bool { return timeout.is_some() && start.elapsed() >= *timeout; }
        auto event() const -> AgentEvent { return AgentEvent::WaitResolved(target->token, status); }
        void publish() const {
            if (target.is_some())
                (void)target->queue.enqueue(event());
        }
    };
    using Waiter = Arc<WaitRecord>;
    struct State {
        ArrayBufferData bytes;
        usize length;
        Option<usize> maximum;
        Vec<Waiter> waiters;

        State(usize initial, Option<usize> max)
            : bytes(max.is_some() ? *max : initial, None<usize>()), length(initial), maximum(max) {}

        auto contains(usize offset, unsigned width) const -> bool {
            return width != 0 && width <= 8 && offset <= length && usize(width) <= length - offset;
        }
        void remove_waiter(const Waiter &record) {
            for (usize i{}; i < waiters.len(); ++i) {
                if (Waiter::ptr_eq(waiters[i], record)) {
                    (void)waiters.remove(i);
                    return;
                }
            }
        }
    };
    using Storage = Arc<Mutex<State>>;
    Storage storage_;

    explicit SharedArrayBufferData(Storage storage) : storage_(rstd::move(storage)) {}

    static auto memory_order() -> Mutex<rstd::empty> & {
        static Mutex<rstd::empty> order;
        return order;
    }

  public:
    class WaitHandle;
    class WaitCancellation {
        Storage storage_;
        Waiter record_;
        WaitCancellation(Storage storage, Waiter record)
            : storage_(rstd::move(storage)), record_(rstd::move(record)) {}
        friend class WaitHandle;

      public:
        auto share() const -> WaitCancellation {
            return WaitCancellation(storage_.clone(), record_.clone());
        }
        void cancel() const {
            auto state = storage_->lock_mut().unwrap();
            if (record_->status == AtomicWaitStatus::Waiting) {
                record_->status = AtomicWaitStatus::Cancelled;
                state->remove_waiter(record_);
                record_->notification.notify_all();
            }
        }
    };
    class WaitHandle {
        Storage storage_;
        Waiter record_;
        bool enqueued_{};

        WaitHandle(Storage storage, Waiter record, bool enqueued)
            : storage_(rstd::move(storage)), record_(rstd::move(record)), enqueued_(enqueued) {}
        friend class SharedArrayBufferData;

        void expire(State &state) const {
            if (record_->status == AtomicWaitStatus::Waiting && record_->expired()) {
                record_->status = AtomicWaitStatus::TimedOut;
                state.remove_waiter(record_);
                record_->publish();
                record_->notification.notify_all();
            }
        }

      public:
        WaitHandle(const WaitHandle &) = delete;
        WaitHandle(WaitHandle &&) = default;
        auto operator=(const WaitHandle &) -> WaitHandle & = delete;
        auto operator=(WaitHandle &&other) -> WaitHandle & {
            if (this != &other) {
                cancel();
                storage_ = rstd::move(other.storage_);
                record_ = rstd::move(other.record_);
                enqueued_ = other.enqueued_;
            }
            return *this;
        }
        ~WaitHandle() { cancel(); }
        auto was_enqueued() const -> bool { return enqueued_; }
        auto cancellation() const -> WaitCancellation {
            return WaitCancellation(storage_.clone(), record_.clone());
        }

        auto poll() const -> AtomicWaitStatus {
            auto state = storage_->lock_mut().unwrap();
            expire(*state);
            return record_->status;
        }
        auto remaining() const -> Option<Duration> {
            auto state = storage_->lock_mut().unwrap();
            expire(*state);
            if (record_->status != AtomicWaitStatus::Waiting)
                return Some(Duration::from_secs(u64()));
            if (record_->timeout.is_none())
                return None<Duration>();
            return Some(record_->timeout->checked_sub(record_->start.elapsed())
                            .unwrap_or(Duration::from_secs(u64())));
        }
        auto wait() const -> AtomicWaitStatus {
            auto state = storage_->lock_mut().unwrap();
            while (record_->status == AtomicWaitStatus::Waiting) {
                expire(*state);
                if (record_->status != AtomicWaitStatus::Waiting)
                    break;
                if (record_->timeout.is_some()) {
                    auto left = record_->timeout->checked_sub(record_->start.elapsed());
                    if (left.is_none())
                        continue;
                    (void)record_->notification.wait_timeout(state, *left);
                } else {
                    record_->notification.wait(state);
                }
            }
            return record_->status;
        }
        void cancel() const {
            if (!storage_)
                return;
            cancellation().cancel();
        }
    };

    SharedArrayBufferData(usize length, Option<usize> maximum)
        : storage_([&] {
              rstd_assert(maximum.is_none() || length <= *maximum);
              return Storage::make(length, maximum);
          }()) {}

    auto share() const -> SharedArrayBufferData { return SharedArrayBufferData(storage_.clone()); }
    auto same_data(const SharedArrayBufferData &other) const -> bool {
        return Storage::ptr_eq(storage_, other.storage_);
    }
    auto snapshot() const -> SharedArrayBufferSnapshot {
        auto order = memory_order().lock().unwrap();
        auto state = storage_->lock().unwrap();
        return {state->length, state->maximum.is_some() ? *state->maximum : state->length,
                state->maximum.is_some()};
    }
    auto grow(usize length) const -> bool {
        auto order = memory_order().lock().unwrap();
        auto state = storage_->lock_mut().unwrap();
        if (state->maximum.is_none() || length < state->length || length > *state->maximum)
            return false;
        state->length = length;
        return true;
    }
    auto atomic_access(usize offset, unsigned width, bool little_endian, AtomicOperation operation,
                       rstd::uint64_t operand = 0, rstd::uint64_t expected = 0) const
        -> Option<rstd::uint64_t> {
        auto order = memory_order().lock().unwrap();
        auto state = storage_->lock_mut().unwrap();
        if (!state->contains(offset, width))
            return None<rstd::uint64_t>();
        return state->bytes.atomic_access(offset, width, little_endian, operation, operand,
                                          expected);
    }
    auto prepare_wait(usize offset, unsigned width, bool little_endian, rstd::uint64_t expected,
                      Option<Duration> timeout,
                      Option<AtomicWaitTarget> target = None<AtomicWaitTarget>()) const
        -> Option<WaitHandle> {
        if ((width != 4 && width != 8) || offset.to_primitive() % 4)
            return None<WaitHandle>();
        auto order = memory_order().lock().unwrap();
        auto state = storage_->lock_mut().unwrap();
        if (!state->contains(offset, width))
            return None<WaitHandle>();
        auto record = Waiter::make(offset, timeout, rstd::move(target));
        auto value = state->bytes.read_bits(offset, width, little_endian).unwrap();
        auto mask = width == 8 ? ~rstd::uint64_t(0) : rstd::uint64_t(0xffffffff);
        if (value != (expected & mask)) {
            record->status = AtomicWaitStatus::NotEqual;
        } else if (record->target.is_none() ? record->expired()
                                            : timeout.is_some() && timeout->is_zero()) {
            record->status = AtomicWaitStatus::TimedOut;
        } else {
            state->waiters.push(record.clone());
        }
        bool enqueued = record->status == AtomicWaitStatus::Waiting;
        return Some(WaitHandle(storage_.clone(), rstd::move(record), enqueued));
    }

  private:
    auto notify(usize offset, usize count, const AgentEventQueue *agent) const
        -> AtomicNotification {
        auto state = storage_->lock_mut().unwrap();
        AtomicNotification result{};
        for (usize i{}; i < state->waiters.len();) {
            auto record = state->waiters[i].clone();
            if (record->expired()) {
                record->status = AtomicWaitStatus::TimedOut;
            } else if (record->offset == offset && result.count < count) {
                record->status = AtomicWaitStatus::Ok;
                ++result.count;
            } else {
                ++i;
                continue;
            }
            (void)state->waiters.remove(i);
            if (agent && record->status == AtomicWaitStatus::Ok && record->target.is_some() &&
                record->target->queue.same_queue(*agent))
                result.local.push(record->event());
            else
                record->publish();
            record->notification.notify_all();
        }
        return result;
    }

  public:
    auto notify(usize offset, usize count) const -> usize {
        return notify(offset, count, nullptr).count;
    }
    auto notify_agent(usize offset, usize count, const AgentEventQueue &agent) const
        -> AtomicNotification {
        return notify(offset, count, &agent);
    }
    auto read(usize index) const -> Option<u8> {
        auto state = storage_->lock().unwrap();
        return index < state->length ? state->bytes.read(index) : None<u8>();
    }
    auto write(usize index, u8 value) const -> bool {
        auto state = storage_->lock_mut().unwrap();
        return index < state->length && state->bytes.write(index, value);
    }
    auto read_bits(usize offset, unsigned width, bool little_endian) const
        -> Option<rstd::uint64_t> {
        auto state = storage_->lock().unwrap();
        return state->contains(offset, width) ? state->bytes.read_bits(offset, width, little_endian)
                                              : None<rstd::uint64_t>();
    }
    auto write_bits(usize offset, unsigned width, bool little_endian, rstd::uint64_t bits) const
        -> bool {
        auto state = storage_->lock_mut().unwrap();
        return state->contains(offset, width) &&
               state->bytes.write_bits(offset, width, little_endian, bits);
    }
};
} // namespace vecjs
