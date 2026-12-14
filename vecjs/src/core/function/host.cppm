export module vecjs:core.function.host;
export import :execution.completion;
export import :parse.source;
export import :core.object;
export import :core.array.shared;
import rstd;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;

export namespace vecjs {
struct HostTaskId {
    rstd::uint64_t heap;
    rstd::uint64_t sequence;
    auto operator==(const HostTaskId &) const -> bool = default;
};

struct HostServices {
    static constexpr bool direct = true;
    template <class Self, class = void> struct Api {
        using Trait = HostServices;
        auto get(Value object, PropertyKey key) -> Result<Completion, Diagnostic> {
            return rstd::trait_call<0>(this, object, rstd::move(key));
        }
        auto call(Value function, Value receiver, slice<Value> arguments)
            -> Result<Completion, Diagnostic> {
            return rstd::trait_call<1>(this, function, receiver, arguments);
        }
        auto construct(Value function, Value new_target, slice<Value> arguments)
            -> Result<Completion, Diagnostic> {
            return rstd::trait_call<2>(this, function, new_target, arguments);
        }
        auto to_string(Value value) -> Result<Completion, Diagnostic> {
            return rstd::trait_call<3>(this, value);
        }
        auto to_number(Value value) -> Result<Completion, Diagnostic> {
            return rstd::trait_call<4>(this, value);
        }
        auto make_object() -> Result<Completion, Diagnostic> { return rstd::trait_call<5>(this); }
        auto define(Value object, PropertyKey key, const PropertyDescriptor &descriptor)
            -> Result<Completion, Diagnostic> {
            return rstd::trait_call<6>(this, object, rstd::move(key), descriptor);
        }
        auto retain(Value value) -> Result<rstd::empty, Diagnostic> {
            return rstd::trait_call<7>(this, value);
        }
        auto tick() -> Result<rstd::empty, Diagnostic> { return rstd::trait_call<8>(this); }
        auto collect() -> void { return rstd::trait_call<9>(this); }
        auto type_error(ref<str> message) -> Completion {
            return rstd::trait_call<10>(this, message);
        }
        auto detach_array_buffer(Value buffer, Value key = {}) -> Result<Completion, Diagnostic> {
            return rstd::trait_call<11>(this, buffer, key);
        }
        auto shared_array_buffer(Value buffer)
            -> Result<Option<SharedArrayBufferData>, Diagnostic> {
            return rstd::trait_call<12>(this, buffer);
        }
        auto import_shared_array_buffer(SharedArrayBufferData data)
            -> Result<Completion, Diagnostic> {
            return rstd::trait_call<13>(this, rstd::move(data));
        }
        auto start_task(Value resolve, Value reject) -> Result<HostTaskId, Diagnostic> {
            return rstd::trait_call<14>(this, resolve, reject);
        }
        auto copy_bytes(Value value, usize maximum) -> Result<Option<Vec<u8>>, Diagnostic> {
            return rstd::trait_call<15>(this, value, maximum);
        }
        auto make_bytes(slice<u8> bytes) -> Result<Completion, Diagnostic> {
            return rstd::trait_call<16>(this, bytes);
        }
        auto make_array() -> Result<Completion, Diagnostic> { return rstd::trait_call<17>(this); }
        auto is_array(Value value) -> Result<Completion, Diagnostic> {
            return rstd::trait_call<18>(this, value);
        }
        auto object_keys(Value value) -> Result<Completion, Diagnostic> {
            return rstd::trait_call<19>(this, value);
        }
    };
    template <class T>
    using Funcs = rstd::TraitFuncs<&T::get, &T::call, &T::construct, &T::to_string, &T::to_number,
                                   &T::make_object, &T::define, &T::retain, &T::tick, &T::collect,
                                   &T::type_error, &T::detach_array_buffer, &T::shared_array_buffer,
                                   &T::import_shared_array_buffer, &T::start_task, &T::copy_bytes,
                                   &T::make_bytes, &T::make_array, &T::is_array, &T::object_keys>;
};
using HostContext = rstd::mut_ref<rstd::dyn<HostServices>>;
using HostCallback = rstd::dyn<
    rstd::Fn<Result<Completion, Diagnostic>(HostContext, Value, slice<Value>, slice<Value>)>>;
class HostFunctionCode {
    Rc<HostCallback> callback_;
    Rc<Vec<Value>> captures_;
    JsString name_;

  public:
    template <class F>
    HostFunctionCode(F &&callback, JsString name, Vec<Value> captures)
        : callback_(make_rc<HostCallback>(rstd::forward<F>(callback))),
          captures_(make_rc<Vec<Value>>(rstd::move(captures))), name_(rstd::move(name)) {}
    auto name() const -> const JsString & { return name_; }
    auto invoke(HostContext context, Value receiver, slice<Value> arguments) const
        -> Result<Completion, Diagnostic> {
        return callback_.deref()->operator()(context, receiver, arguments, captures_->as_slice());
    }
    template <class Owned, class Shared>
    void visit_symbol_ownership(Owned &, Shared &shared) const {
        shared(captures_.get(), captures_.strong_count(), [&](auto &visit) {
            for (const auto &value : *captures_)
                if (value.is_Symbol())
                    visit(value.as_Symbol().value);
        });
    }
    template <class Visit> void trace(Visit &visit) const {
        for (const auto &value : *captures_)
            visit(value);
    }
};
} // namespace vecjs
