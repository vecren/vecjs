export module vecjs:core.collection.finalization;
export import :core.collection.weak;
export import :execution.realm.id;
import rstd;
using namespace rstd::prelude;
export namespace vecjs {
class FinalizationData {
    struct Cell {
        Option<collection::WeakTarget> target;
        Value held;
        Option<collection::WeakTarget> token;
    };
    Value callback_;
    RealmId realm_;
    Vec<Cell> cells_;
    bool pending_{};
    bool processing_{};
    auto has_dead() const -> bool {
        for (const auto &cell : cells_)
            if (cell.target.is_none())
                return true;
        return false;
    }

  public:
    FinalizationData(Value callback, RealmId realm)
        : callback_(rstd::move(callback)), realm_(realm) {}
    auto realm_id() const -> RealmId { return realm_; }
    auto callback() const -> Value { return callback_; }
    void add(Value target, Value held, Value token) {
        cells_.push(Cell{Some(collection::WeakTarget(target)), rstd::move(held),
                         token.is_Undefined() ? None<collection::WeakTarget>()
                                              : Some(collection::WeakTarget(token))});
    }
    auto remove(const Value &token) -> bool {
        auto identity = collection::WeakIdentity::from(token);
        bool removed = false;
        for (usize i; i < cells_.len();) {
            if (cells_[i].token.is_some() && cells_[i].token->identity() == identity) {
                (void)cells_.remove(i);
                removed = true;
            } else
                ++i;
        }
        if (!has_dead())
            pending_ = false;
        return removed;
    }
    template <class V> void trace(V &visit) const {
        visit(callback_);
        for (const auto &cell : cells_)
            visit(cell.held);
    }
    template <class V> void visit_owned_symbols(V &visit) const {
        auto value = [&](const Value &v) {
            if (v.is_Symbol())
                visit(v.as_Symbol().value);
        };
        trace(value);
    }
    template <class V> void visit_weak_symbols(V &visit) const {
        for (const auto &cell : cells_) {
            if (cell.target.is_some())
                cell.target->visit_symbol(visit);
            if (cell.token.is_some())
                cell.token->visit_symbol(visit);
        }
    }
    template <class Alive> void sweep(Alive &alive) {
        for (auto &cell : cells_) {
            if (cell.target.is_some() && !alive(cell.target->identity()))
                cell.target = None();
            if (cell.token.is_some() && !alive(cell.token->identity()))
                cell.token = None();
        }
        if (!processing_)
            pending_ = has_dead();
    }
    auto pending() const -> bool { return pending_; }
    auto processing() const -> bool { return processing_; }
    auto begin() -> bool {
        if (!pending_ || processing_)
            return false;
        pending_ = false;
        processing_ = true;
        return true;
    }
    auto take() -> Option<Value> {
        for (usize i; i < cells_.len(); ++i)
            if (cells_[i].target.is_none()) {
                auto cell = cells_.remove(i);
                return Some(rstd::move(cell.held));
            }
        return None();
    }
    void finish() {
        processing_ = false;
        pending_ = has_dead();
    }
};
} // namespace vecjs
