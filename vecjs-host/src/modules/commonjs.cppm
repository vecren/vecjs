export module vecjs.host:modules.commonjs;

import vecjs;
import :modules.package;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs::host::detail {
enum class CommonJsRole { Module, Factory, Runtime };
struct CommonJsEdge {
    JsString path;
    CommonJsRole role{};
    bool json{}, external{}, deferred{};
};
struct CommonJsUnit {
    struct Request {
        JsString specifier;
        CommonJsEdge target;
    };
    String code;
    Vec<Request> requests;
    Option<PreparedModule> esm{};
    explicit operator bool() const { return !code.is_empty() || !requests.is_empty(); }
    auto edge(const JsString &specifier) const -> CommonJsEdge;
    void add_import(ref<str> bindings, JsString specifier, CommonJsEdge target);
};

class CommonJsCompiler {
    struct File {
        JsString path;
        JsString body;
        Vec<JsString> exports, requests, reexports;
        bool dynamic{};
    };
    JsString root_;
    ModuleResolver resolver_;
    slice<JsString> external_;
    bool portable_;
    slice<JsString> targets_;
    BuildInputs *inputs_;
    bool dynamic_host_{};
    Vec<JsString> builtins_, names_;
    Vec<File> files_;

    auto format(const JsString &path) const -> Result<Option<bool>, String>;
    auto logical_name(const JsString &path) -> JsString;
    auto analyze(const JsString &path, const Source *source = nullptr,
                 Option<Diagnostic> *failure = nullptr) -> Result<usize, String>;
    auto infer(const JsString &path, const Script &script) -> Result<Option<usize>, String>;
    auto detect(const JsString &path, bool main, Option<Diagnostic> *failure,
                const Source *input = nullptr) -> Result<CommonJsUnit, String>;
    auto bridge(usize index, bool main) -> CommonJsUnit;
    auto factory(usize index) -> Result<CommonJsUnit, String>;
    auto runtime() const -> CommonJsUnit;

  public:
    explicit CommonJsCompiler(JsString root, ModuleResolver resolver = {},
                              slice<JsString> external = {}, bool portable = false,
                              slice<JsString> targets = {}, BuildInputs *inputs = nullptr)
        : root_(rstd::move(root)), resolver_(resolver), external_(external), portable_(portable),
          targets_(targets), inputs_(inputs) {}
    void register_builtin(const JsString &specifier) { builtins_.push(JsString(specifier)); }
    void detach_inputs() { inputs_ = nullptr; }
    void enable_dynamic_host() { dynamic_host_ = true; }
    auto prepare_entry(const JsString &path, const Source &source, const Option<Script> &script,
                       Option<Diagnostic> &failure) -> Result<CommonJsUnit, String>;
    auto search_paths(const JsString &path) const -> String;
    auto open(const JsString &path, const JsString &specifier, bool read) const
        -> Result<Option<JsString>, String>;
    auto resolve(const JsString &path, const JsString &specifier) const
        -> Result<CommonJsEdge, String>;
    auto prepare(const JsString &path, CommonJsRole role = {}, bool main = false,
                 Option<Diagnostic> *failure = nullptr) -> Result<CommonJsUnit, String>;
};
} // namespace vecjs::host::detail
