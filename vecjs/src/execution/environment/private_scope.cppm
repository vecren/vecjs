module;
#include <rstd/macro.hpp>

export module vecjs:execution.environment.private_scope;
export import :core.value.string;
import :core.object;
import rstd;

using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs {
class PrivateName {
    rstd::uint64_t identity_;
    JsString identifier_;
    PrivateName(rstd::uint64_t identity, JsString identifier)
        : identity_(identity), identifier_(rstd::move(identifier)) {}

  public:
    static auto create(JsString identifier) -> PrivateName {
        static rstd::uint64_t next = 1;
        auto identity = __atomic_fetch_add(&next, 1, __ATOMIC_RELAXED);
        if (identity == 0)
            rstd::panic("private name identity exhausted");
        return PrivateName(identity, rstd::move(identifier));
    }
    auto identifier() const -> const JsString & { return identifier_; }
    auto description() const -> JsString {
        return JsString::from_utf8("#"_str).concat(identifier_);
    }
    auto operator==(const PrivateName &other) const -> bool { return identity_ == other.identity_; }
};
class PrivateEnvironment {
    struct Names {
        Vec<PrivateName> ordered;
        rstd::collections::HashMap<PropertyKey, usize> indices;
        void add(PrivateName name) {
            (void)indices.insert(PropertyKey(name.identifier()), ordered.len());
            ordered.push(rstd::move(name));
        }
    };
    Rc<Names> names_;
    explicit PrivateEnvironment(Names names) : names_(make_rc<Names>(rstd::move(names))) {}

  public:
    PrivateEnvironment() = default;
    auto same_identity(const PrivateEnvironment &other) const -> bool {
        return names_.get() == other.names_.get();
    }
    auto extend(slice<JsString> identifiers) const -> PrivateEnvironment {
        if (identifiers.is_empty())
            return *this;
        Names names;
        for (const auto &identifier : identifiers)
            if (names.indices.get(PropertyKey(identifier)).is_none())
                names.add(PrivateName::create(JsString(identifier)));
        if (names_)
            for (const auto &outer : names_->ordered)
                if (names.indices.get(PropertyKey(outer.identifier())).is_none())
                    names.add(PrivateName(outer));
        return PrivateEnvironment(rstd::move(names));
    }
    auto resolve(const JsString &identifier) const -> Option<PrivateName> {
        if (!names_)
            return None();
        if (auto index = names_->indices.get(PropertyKey(identifier)))
            return Some(PrivateName(names_->ordered[**index]));
        return None();
    }
    auto visible_identifiers() const -> Vec<JsString> {
        Vec<JsString> result;
        if (!names_)
            return result;
        for (const auto &name : names_->ordered)
            result.push(JsString(name.identifier()));
        return result;
    }
};
} // namespace vecjs
