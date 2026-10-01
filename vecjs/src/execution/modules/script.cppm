export module vecjs:execution.modules.script;
export import :parse.ast;
export import :execution.realm.id;
import rstd;

using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::prelude;

export namespace vecjs {
class ScriptOrModule {
    struct Storage {
        Script script;
        RealmId realm;
        Storage(Script script, RealmId realm) : script(rstd::move(script)), realm(realm) {}
    };
    Rc<Storage> storage_;

  public:
    ScriptOrModule(Script script, RealmId realm)
        : storage_(make_rc<Storage>(rstd::move(script), realm)) {}
    ScriptOrModule(const ScriptOrModule &) = default;
    ScriptOrModule(ScriptOrModule &&) = default;
    auto operator=(const ScriptOrModule &) -> ScriptOrModule & = default;
    auto operator=(ScriptOrModule &&) -> ScriptOrModule & = default;
    auto script() const -> const Script & { return storage_->script; }
    auto realm_id() const -> RealmId { return storage_->realm; }
    auto same_identity(const ScriptOrModule &other) const -> bool {
        return storage_.get() == other.storage_.get();
    }
};
} // namespace vecjs
