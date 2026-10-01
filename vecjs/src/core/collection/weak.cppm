export module vecjs:core.collection.weak;
export import :core.value.core;
import rstd;
using rstd::collections::HashMap;
using namespace rstd::prelude;

export namespace vecjs::collection {
struct WeakIdentity {
    ObjectId value;
    friend auto operator==(const WeakIdentity &, const WeakIdentity &) -> bool = default;
    static auto from(const Value &key) -> WeakIdentity {
        return key.is_Object() ? WeakIdentity{key.as_Object().id}
                               : WeakIdentity{{0, {}, key.as_Symbol().value.identity_hash()}};
    }
};
} // namespace vecjs::collection
export namespace rstd {
template <>
struct Impl<hash::Hash, vecjs::collection::WeakIdentity>
    : ImplBase<vecjs::collection::WeakIdentity> {
    template <class H>
        requires Impled<H, hash::Hasher>
    void hash(H &state) const noexcept {
        hash::write_value(state, this->self().value.heap);
        hash::write_value(state, this->self().value.slot);
        hash::write_value(state, this->self().value.generation);
    }
};
} // namespace rstd
export namespace vecjs::collection {
class WeakTarget {
    WeakIdentity identity_;
    Option<JsSymbol::Weak> symbol_;

  public:
    explicit WeakTarget(const Value &value)
        : identity_(WeakIdentity::from(value)),
          symbol_(value.is_Symbol() ? Some(value.as_Symbol().value.downgrade())
                                    : None<JsSymbol::Weak>()) {}
    auto identity() const -> WeakIdentity { return identity_; }
    auto value() const -> Option<Value> {
        if (symbol_.is_none())
            return Some(Value::Object(identity_.value));
        auto symbol = symbol_->upgrade();
        return symbol.is_some() ? Some(Value::Symbol(rstd::move(*symbol))) : None<Value>();
    }
    template <class Visit> void visit_symbol(Visit &visit) const {
        if (symbol_.is_some())
            visit(*symbol_);
    }
};
class WeakTable {
    struct Entry {
        WeakTarget key;
        Value value;
    };
    Vec<Option<Entry>> entries_;
    Vec<usize> free_;
    HashMap<WeakIdentity, usize> index_;
    template <class Alive> static auto live(const Entry &entry, Alive &alive) -> bool {
        return alive(entry.key.identity());
    }

  public:
    template <class Visit> void visit_symbol_keys(Visit &visit) const {
        for (const auto &entry : entries_)
            if (entry.is_some())
                entry->key.visit_symbol(visit);
    }
    template <class Visit> void visit_owned_symbols(Visit &visit) const {
        for (const auto &entry : entries_)
            if (entry.is_some() && entry->value.is_Symbol())
                visit(entry->value.as_Symbol().value);
    }
    auto get(const Value &key) const -> Option<Value> {
        auto found = index_.get(WeakIdentity::from(key));
        return found.is_some() ? Some(Value(entries_[**found]->value)) : None<Value>();
    }
    void set(const Value &key, Value value) {
        auto identity = WeakIdentity::from(key);
        auto found = index_.get(identity);
        if (found.is_some()) {
            entries_[**found]->value = rstd::move(value);
            return;
        }
        auto entry = Some(Entry{WeakTarget(key), rstd::move(value)});
        usize position;
        if (free_.is_empty()) {
            position = entries_.len();
            entries_.push(rstd::move(entry));
        } else {
            position = free_.pop().unwrap();
            entries_[position] = rstd::move(entry);
        }
        (void)index_.insert(identity, position);
    }
    auto remove(const Value &key) -> bool {
        auto found = index_.remove(WeakIdentity::from(key));
        if (found.is_none())
            return false;
        entries_[*found] = None();
        free_.push(usize(*found));
        return true;
    }
    template <class Alive, class Visit> void trace_values(Alive &alive, Visit &visit) const {
        for (const auto &entry : entries_)
            if (entry.is_some() && live(*entry, alive))
                visit(entry->value);
    }
    template <class Alive> void sweep(Alive &alive) {
        for (usize position; position < entries_.len(); ++position) {
            auto &entry = entries_[position];
            if (entry.is_some() && !live(*entry, alive)) {
                (void)index_.remove(entry->key.identity());
                entry = None();
                free_.push(usize(position));
            }
        }
    }
};
} // namespace vecjs::collection
