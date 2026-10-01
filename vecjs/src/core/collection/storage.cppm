export module vecjs:core.collection.storage;
export import :core.value.core;
import rstd;
using rstd::collections::HashMap;
using namespace rstd::prelude;

export namespace vecjs::collection {
inline auto canonical_key(Value value) -> Value {
    if (value.is_Number() && value.as_Number().value == 0)
        return Value::Number(0);
    return value;
}
struct Key {
    Value value;
    friend auto operator==(const Key &left, const Key &right) -> bool {
        return same_value_zero(left.value, right.value);
    }
};
struct Entry {
    Value key;
    Value value;
};
} // namespace vecjs::collection
export namespace rstd {
template <> struct Impl<hash::Hash, vecjs::collection::Key> : ImplBase<vecjs::collection::Key> {
    template <class H>
        requires Impled<H, hash::Hasher>
    void hash(H &state) const noexcept {
        const auto &value = this->self().value;
        hash::write_value(state, static_cast<unsigned>(value.tag()));
        switch (value.tag()) {
        case vecjs::Value::Tag::Undefined:
        case vecjs::Value::Tag::Null:
            break;
        case vecjs::Value::Tag::Boolean:
            hash::write_value(state, static_cast<unsigned>(value.as_Boolean().value));
            break;
        case vecjs::Value::Tag::Number: {
            auto number = f64(value.as_Number().value);
            uint64_t bits = number.is_nan()   ? 0x7ff8000000000000ULL
                            : number == f64() ? 0
                                              : number.to_bits().to_primitive();
            hash::write_value(state, bits);
            break;
        }
        case vecjs::Value::Tag::BigInt:
            hash::write_value(state, value.as_BigInt().value.identity_hash());
            break;
        case vecjs::Value::Tag::String: {
            const auto &string = value.as_String().value;
            hash::write_value(state, string.length());
            for (usize index; index < string.length(); ++index)
                hash::write_value(state, string.at(index));
            break;
        }
        case vecjs::Value::Tag::Symbol:
            hash::write_value(state, value.as_Symbol().value.identity_hash());
            break;
        case vecjs::Value::Tag::Object: {
            const auto &id = value.as_Object().id;
            hash::write_value(state, id.heap);
            hash::write_value(state, id.slot);
            hash::write_value(state, id.generation);
            break;
        }
        }
    }
};
} // namespace rstd
export namespace vecjs::collection {
class OrderedTable {
    Vec<Option<Entry>> entries_;
    HashMap<Key, usize> index_;

  public:
    auto size() const -> usize { return index_.len(); }
    auto get(const Value &key) const -> Option<Value> {
        auto found = index_.get(Key{key});
        if (found.is_none())
            return None();
        return Some(Value(entries_[**found]->value));
    }
    void set(Value key, Value value) {
        key = canonical_key(rstd::move(key));
        auto found = index_.get(Key{key});
        if (found.is_some()) {
            entries_[**found]->value = rstd::move(value);
            return;
        }
        auto position = entries_.len();
        entries_.push(Some(Entry{key, rstd::move(value)}));
        (void)index_.insert(Key{rstd::move(key)}, position);
    }
    auto remove(const Value &key) -> bool {
        auto found = index_.remove(Key{key});
        if (found.is_none())
            return false;
        entries_[*found] = None();
        return true;
    }
    void clear() {
        for (auto &entry : entries_)
            entry = None();
        index_.clear();
    }
    auto next(usize &position) const -> Option<Entry> {
        while (position < entries_.len()) {
            const auto &entry = entries_[position++];
            if (entry.is_some())
                return Some(Entry(*entry));
        }
        return None();
    }
    template <class Visit> void visit_owned_symbols(Visit &visit) const {
        for (const auto &entry : entries_) {
            if (entry.is_none())
                continue;
            if (entry->key.is_Symbol()) {
                visit(entry->key.as_Symbol().value);
                // The index owns a second copy of every live key.
                visit(entry->key.as_Symbol().value);
            }
            if (entry->value.is_Symbol())
                visit(entry->value.as_Symbol().value);
        }
    }
    template <class Visit> void trace(Visit &visit) const {
        for (const auto &entry : entries_)
            if (entry.is_some()) {
                visit(entry->key);
                visit(entry->value);
            }
    }
};
class SetData {
    OrderedTable values_;

  public:
    auto size() const -> usize { return values_.size(); }
    auto has(const Value &value) const -> bool { return values_.get(value).is_some(); }
    void add(Value value) { values_.set(rstd::move(value), Value{}); }
    auto remove(const Value &value) -> bool { return values_.remove(value); }
    void clear() { values_.clear(); }
    auto next(usize &position) const -> Option<Value> {
        auto entry = values_.next(position);
        return entry.is_some() ? Some(Value(entry->key)) : None<Value>();
    }
    template <class Visit> void visit_owned_symbols(Visit &visit) const {
        values_.visit_owned_symbols(visit);
    }
    template <class Visit> void trace(Visit &visit) const { values_.trace(visit); }
};
} // namespace vecjs::collection
