module;
#include <rstd/macro.hpp>
export module vecjs:core.heap.symbols;
export import :core.value.symbol;
import rstd;
using namespace rstd::prelude;
export namespace vecjs {
class SymbolMarking {
    struct Entry {
        JsSymbol::Weak symbol;
        usize owned;
        bool marked{};
    };
    struct Shared {
        const void *identity;
        usize references;
        usize owners;
        Vec<rstd::uint64_t> symbols;
    };
    Vec<Shared> shared_;
    Vec<Entry> entries_;
    usize revision_;
    auto index(rstd::uint64_t identity) const -> Option<usize> {
        for (usize i; i < entries_.len(); ++i)
            if (entries_[i].symbol.identity_hash() == identity)
                return Some(usize(i));
        return None();
    }

  public:
    auto has_candidates() const -> bool { return !entries_.is_empty(); }
    void candidate(const JsSymbol::Weak &symbol) {
        if (index(symbol.identity_hash()).is_none())
            entries_.push(Entry{symbol, {}, false});
    }
    void owned(const JsSymbol &symbol) {
        auto found = index(symbol.identity_hash());
        if (found.is_some())
            ++entries_[*found].owned;
    }
    template <class Trace> void shared(const void *identity, usize references, const Trace &trace) {
        for (auto &entry : shared_)
            if (entry.identity == identity) {
                ++entry.owners;
                return;
            }
        Shared entry{identity, references, usize(1), {}};
        auto visit = [&](const JsSymbol &symbol) {
            owned(symbol);
            entry.symbols.push(symbol.identity_hash());
        };
        trace(visit);
        shared_.push(rstd::move(entry));
    }
    void mark(rstd::uint64_t identity) {
        auto found = index(identity);
        if (found.is_some() && !entries_[*found].marked) {
            entries_[*found].marked = true;
            ++revision_;
        }
    }
    void mark_external() {
        for (const auto &entry : shared_) {
            rstd_assert(entry.references >= entry.owners);
            if (entry.references > entry.owners)
                for (auto symbol : entry.symbols)
                    mark(symbol);
        }
        for (const auto &entry : entries_) {
            if (entry.symbol.is_well_known()) {
                mark(entry.symbol.identity_hash());
                continue;
            }
            rstd_assert(entry.symbol.strong_references() >= entry.owned);
            if (entry.symbol.strong_references() > entry.owned)
                mark(entry.symbol.identity_hash());
        }
    }
    auto marked(rstd::uint64_t identity) const -> bool {
        auto found = index(identity);
        return found.is_some() && entries_[*found].marked;
    }
    auto revision() const -> usize { return revision_; }
};
} // namespace vecjs
