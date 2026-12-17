export module vecjs.host:modules.hot;

import vecjs;
import :modules.loader;

using namespace rstd::prelude;

export namespace vecjs::host {

class HotSession {
  public:
    using Setup = auto (*)(void *, Runtime &, FileModuleLoader &) -> Result<rstd::empty, String>;

  private:
    struct Generation {
        Runtime runtime;
        FileModuleLoader loader;
        Option<LinkedModuleGraph> graph;
        Option<Execution> controller;
        Vec<u8> package;

        auto dispatch(ref<str> action, ref<str> name, Value value = {})
            -> Result<Execution, String>;
        auto start(const Script &bootstrap, const JsString &snapshot, bool replacing)
            -> Result<rstd::empty, String>;
        auto snapshot() -> Result<JsString, String>;
        ~Generation();
    };
    using Storage = ::alloc::boxed::Box<Generation>;
    Option<Storage> active_;
    Option<Script> bootstrap_;
    usize revision_{};
    Setup setup_{};
    void *context_{};
    bool busy_{};

  public:
    explicit HotSession(Setup setup = nullptr, void *context = nullptr)
        : setup_(setup), context_(context) {}
    ~HotSession() { close(); }
    HotSession(const HotSession &) = delete;
    auto operator=(const HotSession &) -> HotSession & = delete;
    // Only JSON state crosses runtimes. A rejected update leaves the active graph intact.
    auto update(slice<u8> package) -> Result<bool, String>;
    auto revision() const -> usize { return revision_; }
    auto export_json(ref<str> name) -> Result<String, String>;
    void close();
};
} // namespace vecjs::host
