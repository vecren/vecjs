module;
#include <rstd/macro.hpp>

export module vecjs:core.value.symbol;
export import :core.value.string;
import rstd;
using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
enum class WellKnownSymbol {
    AsyncIterator,
    HasInstance,
    IsConcatSpreadable,
    Iterator,
    Match,
    MatchAll,
    Replace,
    Search,
    Species,
    Split,
    ToPrimitive,
    ToStringTag,
    Unscopables,
    AsyncDispose,
    Dispose,
    Count
};
inline auto symbol_name(WellKnownSymbol symbol) -> ref<str> {
    const ref<str> names[] = {"asyncIterator"_str, "hasInstance"_str,  "isConcatSpreadable"_str,
                              "iterator"_str,      "match"_str,        "matchAll"_str,
                              "replace"_str,       "search"_str,       "species"_str,
                              "split"_str,         "toPrimitive"_str,  "toStringTag"_str,
                              "unscopables"_str,   "asyncDispose"_str, "dispose"_str};
    rstd_assert(symbol < WellKnownSymbol::Count);
    return names[static_cast<unsigned>(symbol)];
}
class JsSymbol {
    struct Data {
        rstd::uint64_t identity;
        Option<JsString> description;
        bool registered{};
    };
    friend class SymbolRegistry;
    Rc<Data> data_;
    explicit JsSymbol(Rc<Data> data) : data_(rstd::move(data)) {}
    JsSymbol(rstd::uint64_t identity, Option<JsString> description)
        : data_(make_rc<Data>(Data{identity, rstd::move(description)})) {}

  public:
    class Weak;
    auto downgrade() const -> Weak;
    auto can_be_held_weakly() const -> bool { return !data_.get()->registered; }
    static auto create(Option<JsString> description = None()) -> JsSymbol {
        static rstd::uint64_t next = static_cast<unsigned>(WellKnownSymbol::Count) + 1;
        auto identity = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
        if (identity <= static_cast<unsigned>(WellKnownSymbol::Count))
            rstd::panic("symbol identity exhausted");
        return JsSymbol(identity, rstd::move(description));
    }
    static auto well_known(WellKnownSymbol symbol) -> JsSymbol {
        auto description =
            JsString::from_utf8("Symbol."_str).concat(JsString::from_utf8(symbol_name(symbol)));
        return JsSymbol(static_cast<unsigned>(symbol) + 1, Some(rstd::move(description)));
    }
    auto identity_hash() const -> rstd::uint64_t { return data_.get()->identity; }
    auto description() const -> const Option<JsString> & { return data_.get()->description; }
    auto descriptive_string() const -> JsString {
        return JsString::from_utf8("Symbol("_str)
            .concat(description().is_some() ? *description() : JsString{})
            .concat(JsString::from_utf8(")"_str));
    }
    friend auto operator==(const JsSymbol &a, const JsSymbol &b) -> bool {
        return a.data_.get()->identity == b.data_.get()->identity;
    }
};
class JsSymbol::Weak {
    rstd::rc::Weak<Data> data_;
    rstd::uint64_t identity_;
    friend class JsSymbol;
    explicit Weak(const JsSymbol &symbol)
        : data_(symbol.data_.downgrade()), identity_(symbol.identity_hash()) {}

  public:
    auto identity_hash() const -> rstd::uint64_t { return identity_; }
    auto strong_references() const -> usize { return data_.strong_count(); }
    auto is_well_known() const -> bool {
        return identity_ <= static_cast<unsigned>(WellKnownSymbol::Count);
    }
    auto upgrade() const -> Option<JsSymbol> {
        if (identity_ <= static_cast<unsigned>(WellKnownSymbol::Count))
            return Some(JsSymbol::well_known(static_cast<WellKnownSymbol>(identity_ - 1)));
        auto data = data_.upgrade();
        if (data.is_none())
            return None();
        return Some(JsSymbol(rstd::move(*data)));
    }
};
inline auto JsSymbol::downgrade() const -> Weak { return Weak(*this); }
class SymbolRegistry {
    struct Entry {
        JsString key;
        JsSymbol symbol;
    };
    struct Storage {
        Vec<JsSymbol> known;
        Vec<Entry> registered;
    };
    Rc<Storage> storage_;

  public:
    SymbolRegistry() : storage_(make_rc<Storage>()) {
        for (unsigned i = 0; i < static_cast<unsigned>(WellKnownSymbol::Count); ++i)
            storage_.get()->known.push(JsSymbol::well_known(static_cast<WellKnownSymbol>(i)));
    }
    auto well_known(WellKnownSymbol symbol) const -> JsSymbol {
        rstd_assert(symbol < WellKnownSymbol::Count);
        return storage_.get()->known[usize(static_cast<unsigned>(symbol))];
    }
    auto for_key(const JsString &key) -> JsSymbol {
        for (const auto &entry : storage_.get()->registered)
            if (entry.key == key)
                return entry.symbol;
        auto symbol = JsSymbol::create(Some(JsString(key)));
        symbol.data_.get()->registered = true;
        storage_.get()->registered.push(Entry{key, symbol});
        return symbol;
    }
    auto key_for(const JsSymbol &symbol) const -> Option<JsString> {
        for (const auto &entry : storage_.get()->registered)
            if (entry.symbol == symbol)
                return Some(JsString(entry.key));
        return None();
    }
};
} // namespace vecjs
