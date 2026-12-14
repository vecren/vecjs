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
    Vec<Node> nodes_;
    usize root_{};
    friend class Parser;

  public:
    auto root() const -> usize { return root_; }
    auto node(usize index) const -> const Node & { return nodes_[index]; }
    auto count() const -> usize { return nodes_.len(); }
};
} // namespace vecjs::json

namespace vecjs::json {
class Parser {
    rstd::json::Reader reader_;
    unsigned depth_{};
    Document document_;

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
        if (document_.nodes_.len() >= usize(1000000))
            return Err(error(ErrorKind::Limit));
        auto index = document_.nodes_.len();
        document_.nodes_.push(rstd::move(node));
        return Ok(index);
    }
    auto read_value() -> Result<usize, Error> {
        auto kind = rstd_try(read(reader_.value_kind()));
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
        ++depth_;
        auto result = read_value();
        --depth_;
        return result;
    }

  public:
    explicit Parser(const JsString &source) : reader_(source.units(), {.max_depth = usize(1025)}) {}
    auto parse() -> Result<Document, Error> {
        auto root = rstd_try(value());
        rstd_try(read(reader_.finish()));
        document_.root_ = root;
        return Ok(rstd::move(document_));
    }
};
} // namespace vecjs::json

export namespace vecjs::json {
auto parse_text(const JsString &source) -> Result<Document, Error> {
    return Parser(source).parse();
}
} // namespace vecjs::json
