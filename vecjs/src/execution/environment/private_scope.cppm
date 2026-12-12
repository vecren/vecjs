module;
#include <rstd/macro.hpp>

export module vecjs:execution.environment.private_scope;
export import :core.value.string;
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
    Rc<Vec<PrivateName>> names_;
    explicit PrivateEnvironment(Vec<PrivateName> names)
        : names_(make_rc<Vec<PrivateName>>(rstd::move(names))) {}

  public:
    PrivateEnvironment() : names_(make_rc<Vec<PrivateName>>()) {}
    auto same_identity(const PrivateEnvironment &other) const -> bool {
        return names_.get() == other.names_.get();
    }
    auto extend(slice<JsString> identifiers) const -> PrivateEnvironment {
        Vec<PrivateName> names;
        for (const auto &identifier : identifiers) {
            bool duplicate = false;
            for (const auto &name : names)
                duplicate |= name.identifier() == identifier;
            if (!duplicate)
                names.push(PrivateName::create(JsString(identifier)));
        }
        for (const auto &outer : *names_) {
            bool shadowed = false;
            for (const auto &name : names)
                shadowed |= name.identifier() == outer.identifier();
            if (!shadowed)
                names.push(PrivateName(outer));
        }
        return PrivateEnvironment(rstd::move(names));
    }
    auto resolve(const JsString &identifier) const -> Option<PrivateName> {
        for (const auto &name : *names_)
            if (name.identifier() == identifier)
                return Some(PrivateName(name));
        return None();
    }
    auto visible_identifiers() const -> Vec<JsString> {
        Vec<JsString> result;
        for (const auto &name : *names_)
            result.push(JsString(name.identifier()));
        return result;
    }
};
} // namespace vecjs
