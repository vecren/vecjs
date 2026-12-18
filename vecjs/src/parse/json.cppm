module;
#include <rstd/macro.hpp>

export module vecjs:parse.json;
import :core.value.string;
import rstd;
import rstd.json;
using namespace rstd::prelude;

export namespace vecjs::json {
enum class ErrorKind { Invalid, Limit };
struct Error {
    ErrorKind kind;
    usize offset;
};
enum class Kind { Null, Boolean, Number, String, Array, Object };
enum class ParseMode { Value, WithSource, Raw };
struct Member {
    JsString name;
    usize value;
};
struct Node {
    Kind kind;
    bool boolean{};
    double number{};
    JsString string;
    Vec<usize> elements;
    Vec<Member> members;
    explicit Node(Kind value) : kind(value) {}
};
class Document {
    struct Range {
        usize start;
        usize end;
    };
    Vec<Node> nodes_;
    JsString source_;
    Vec<Range> ranges_;
    usize root_{};
    friend class Parser;

  public:
    auto root() const -> usize { return root_; }
    auto node(usize index) const -> const Node & { return nodes_[index]; }
    auto count() const -> usize { return nodes_.len(); }
    auto source(usize index) const -> Option<JsString> {
        auto kind = node(index).kind;
        if (ranges_.is_empty() || kind == Kind::Array || kind == Kind::Object)
            return None();
        const auto &range = ranges_[index];
        return Some(source_.substring(range.start, range.end));
    }
};
} // namespace vecjs::json

namespace vecjs::json {
class Parser {
    rstd::json::Reader reader_;
    unsigned depth_{};
    Document document_;
    usize max_nodes_;
    ParseMode mode_;

    auto error(ErrorKind kind = ErrorKind::Invalid) const -> Error {
        return {kind, reader_.position()};
    }
    template <class T> auto read(Result<T, rstd::json::Error> result) -> Result<T, Error> {
        return rstd::move(result).map_err([](rstd::json::Error failure) {
            return Error{failure.is_limit() ? ErrorKind::Limit : ErrorKind::Invalid,
                         failure.offset()};
        });
    }
    auto add(Node node) -> Result<usize, Error> {
        if (document_.nodes_.len() >= max_nodes_)
            return Err(error(ErrorKind::Limit));
        auto index = document_.nodes_.len();
        document_.nodes_.push(rstd::move(node));
        return Ok(index);
    }
    auto read_value(rstd::json::ValueKind kind) -> Result<usize, Error> {
        switch (kind) {
        case rstd::json::ValueKind::Null:
            rstd_try(read(reader_.parse_null()));
            return add(Node{Kind::Null});
        case rstd::json::ValueKind::Boolean: {
            Node node{Kind::Boolean};
            node.boolean = rstd_try(read(reader_.parse_bool()));
            return add(rstd::move(node));
        }
        case rstd::json::ValueKind::Number: {
            Node node{Kind::Number};
            node.number = rstd_try(read(reader_.parse_f64(rstd::json::FloatOverflow::Infinity)))
                              .to_primitive();
            return add(rstd::move(node));
        }
        case rstd::json::ValueKind::String: {
            Node node{Kind::String};
            node.string = JsString::from_units(rstd_try(read(reader_.parse_string_units())));
            return add(rstd::move(node));
        }
        case rstd::json::ValueKind::Array: {
            rstd_try(read(reader_.begin_array()));
            Node node{Kind::Array};
            bool first = true;
            while (rstd_try(read(reader_.next_array(first))))
                node.elements.push(rstd_try(value()));
            return add(rstd::move(node));
        }
        case rstd::json::ValueKind::Object: {
            rstd_try(read(reader_.begin_object()));
            Node node{Kind::Object};
            bool first = true;
            for (;;) {
                auto key = rstd_try(read(reader_.next_object_key_units(first)));
                if (key.is_none())
                    break;
                auto name = JsString::from_units(rstd::move(key).unwrap());
                auto entry = rstd_try(value());
                node.members.push(Member{rstd::move(name), entry});
            }
            return add(rstd::move(node));
        }
        }
        rstd::unreachable();
    }
    auto value() -> Result<usize, Error> {
        if (depth_ >= 1024)
            return Err(error(ErrorKind::Limit));
        auto kind = rstd_try(read(reader_.value_kind()));
        auto start = reader_.position();
        if (mode_ == ParseMode::Raw && (start != usize() || kind == rstd::json::ValueKind::Object ||
                                        kind == rstd::json::ValueKind::Array))
            return Err(error());
        ++depth_;
        auto result = read_value(kind);
        --depth_;
        if (mode_ == ParseMode::WithSource && result.is_ok())
            document_.ranges_.push(Document::Range{start, reader_.position()});
        return result;
    }

  public:
    Parser(const JsString &source, usize max_nodes, ParseMode mode)
        : reader_(source.units(), {.max_depth = usize(1025)}), max_nodes_(max_nodes), mode_(mode) {
        if (mode_ == ParseMode::WithSource)
            document_.source_ = source;
    }
    auto parse() -> Result<Document, Error> {
        auto root = rstd_try(value());
        auto end = reader_.position();
        rstd_try(read(reader_.finish()));
        if (mode_ == ParseMode::Raw && reader_.position() != end)
            return Err(error());
        document_.root_ = root;
        return Ok(rstd::move(document_));
    }
};
} // namespace vecjs::json

export namespace vecjs::json {
auto parse_text(const JsString &source, usize max_nodes = usize(1000000),
                ParseMode mode = ParseMode::Value) -> Result<Document, Error> {
    return Parser(source, max_nodes, mode).parse();
}
} // namespace vecjs::json
