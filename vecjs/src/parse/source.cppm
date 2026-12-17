module;
#include <rstd/macro.hpp>

export module vecjs:parse.source;
export import :core.value.string;
export import rstd.parse;
import rstd;

using rstd::rc::make_rc;
using rstd::rc::Rc;
using namespace rstd::literals;
using namespace rstd::prelude;

export namespace vecjs {

using Span = rstd::parse::Span;

struct SourcePosition {
    usize line{1};
    usize column{1};
};

constexpr auto line_terminator(unsigned cp) -> bool {
    return cp == 0xa || cp == 0xd || cp == 0x2028 || cp == 0x2029;
}

constexpr auto whitespace(unsigned cp) -> bool {
    return cp == 0x9 || cp == 0xb || cp == 0xc || cp == 0x20 || cp == 0xa0 || cp == 0x1680 ||
           (cp >= 0x2000 && cp <= 0x200a) || cp == 0x202f || cp == 0x205f || cp == 0x3000 ||
           cp == 0xfeff;
}

class Source {
    JsString text_;
    Rc<String> name_;
    usize host_id_{};

    Source(const Source &) = default;

  public:
    explicit Source(JsString text, String name = {}, usize host_id = {})
        : text_(rstd::move(text)), host_id_(host_id) {
        if (!name.is_empty())
            name_ = make_rc<String>(rstd::move(name));
    }
    Source(Source &&) = default;
    auto operator=(Source &&) -> Source & = default;

    auto clone() const -> Source { return Source(*this); }
    auto text() const -> const JsString & { return text_; }
    auto name() const -> ref<str> { return name_ ? name_->as_str() : ""_str; }
    auto host_id() const -> usize { return host_id_; }

    auto position(usize offset) const -> SourcePosition {
        rstd_assert(offset <= text_.length());
        SourcePosition result;
        for (usize i{}; i < offset; ++i) {
            auto cp = text_.at(i).to_primitive();
            if (line_terminator(cp)) {
                if (cp != '\n' || i == usize() || text_.at(i - usize(1)) != u16('\r'))
                    ++result.line;
                result.column = usize(1);
            } else
                ++result.column;
        }
        return result;
    }

    auto slice(Span span) const -> JsString {
        rstd_assert(span.begin <= span.end && span.end <= text_.length());
        return text_.substring(span.begin, span.end);
    }
};

enum class DiagnosticKind { SyntaxError, UnsupportedFeature, ResourceLimit, HostError };

struct Diagnostic {
    DiagnosticKind kind{DiagnosticKind::SyntaxError};
    Span span;
    ref<str> message;
    Rc<Source> source{};
    void set_source(const Source &value) {
        if (!source)
            source = make_rc<Source>(value.clone());
    }
};

} // namespace vecjs
