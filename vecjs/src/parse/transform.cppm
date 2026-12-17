module vecjs:parse.transform;
import :parse.ast;
import rstd;
import rstd.json;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs {

// The parser owns every boundary. Unchanged regions retain their original UTF-16 text.
class ModuleTransform {
    struct Edit {
        Span span;
        String text;
        bool factory{};
    };
    Vec<Edit> edits_;
    Vec<Span> boundaries_;
    ref<str> runtime_;
    rstd::collections::HashSet<String> names_;
    usize item_{};
    Option<usize> import_at_;

    static auto quote(const JsString &value) -> String {
        return JsString::from_units(rstd::json::quote_string(value.units())).to_utf8_lossy();
    }
    auto alias() const -> String {
        if (!import_at_)
            return "jsx"_Str;
        auto name = "$jsx"_Str;
        for (usize i(1); names_.contains(name); ++i)
            name = rstd::format("$jsx{}", i);
        return name;
    }

  public:
    explicit ModuleTransform(ref<str> runtime) : runtime_(runtime) {}

    void identifier(const JsString &name) {
        // A nested parameter or even a free reference may shadow the generated import.
        if (!runtime_.is_empty() && name.length() >= usize(4) && name.at(usize()) == u16('$'))
            names_.insert(name.to_utf8_lossy());
    }
    void module_item(usize start) { item_ = start; }
    void implicit_semicolon(Span between) { boundaries_.push(rstd::move(between)); }
    void replace(Span span, String text) { edits_.push({span, rstd::move(text)}); }
    void insert(usize at, String text) { replace({at, at}, rstd::move(text)); }
    void erase(Span span) { replace(span, " "_Str); }
    void declaration(Span span) {
        // A list of individually erased import/export names can consume the whole declaration.
        while (!edits_.is_empty() && edits_[edits_.len() - usize(1)].span.begin >= span.begin)
            (void)edits_.pop();
        replace(span, ";"_Str);
    }
    void assertion(usize operand, Span span) {
        // Keep the parsed grouping in e.g. a + b as number * c.
        auto index = edits_.len();
        while (index > usize() && edits_[index - usize(1)].span.begin >= operand)
            --index;
        edits_.insert(index, Edit{{operand, operand}, "("_Str});
        replace(span, ")"_Str);
    }

    void open(Span span, const Vec<JsString> &path, bool literal) {
        if (!runtime_.is_empty() && !import_at_)
            import_at_ = Some(usize(item_));
        auto tag = path.is_empty() ? "null"_Str
                   : literal       ? quote(path[usize()])
                                   : path[usize()].to_utf8_lossy();
        for (usize i(1); i < path.len(); ++i) {
            tag.push_str("["_str);
            tag.push_str(quote(path[i]).as_str());
            tag.push_str("]"_str);
        }
        tag.push_str(",{"_str);
        edits_.push({span, rstd::move(tag), true});
    }
    void attribute(Span span, const JsString &name) {
        auto key = "["_Str;
        key.push_str(quote(name).as_str());
        key.push_str("]:"_str);
        replace(span, rstd::move(key));
    }
    void text(Span span, const JsString &value) { replace(span, quote(value)); }
    auto children(Span delimiter) -> usize {
        auto index = edits_.len();
        replace(delimiter, {});
        return index;
    }
    void finish_children(usize index, usize count) {
        if (count != usize())
            edits_[index].text = count == usize(1) ? "children:"_Str : "children:["_Str;
    }
    void close(Span span, usize site, bool array) {
        auto end = array ? "]}"_Str : "}"_Str;
        end.push_str(rstd::format(",{}))", site).as_str());
        replace(span, rstd::move(end));
    }

    auto finish(const Source &source) const -> JsString {
        if (edits_.is_empty())
            return source.text();
        auto input = source.text().units();
        auto output = Vec<u16>::with_capacity(input.len());
        auto name = alias();
        auto inject = import_at_;
        usize offset{};
        usize boundary{};
        auto copy = [&](usize end) {
            output.extend_from_slice(input.subslice(offset, end - offset));
            offset = end;
        };
        auto write = [&](ref<str> text) {
            output.extend_from_slice(JsString::from_utf8(text).units());
        };
        auto copy_until = [&](usize end) {
            // Insert immediately before the first top-level item that requests the runtime.
            if (inject && *inject <= end) {
                copy(inject.take().unwrap());
                write("import {jsx as "_str);
                write(name.as_str());
                write("} from "_str);
                write(quote(JsString::from_utf8(runtime_)).as_str());
                write(";\n"_str);
            }
            copy(end);
        };
        for (const auto &edit : edits_) {
            // A rewritten expression can start with '(' or become callable across a newline.
            while (boundary < boundaries_.len() && boundaries_[boundary].end < edit.span.begin)
                ++boundary;
            if (boundary < boundaries_.len() && boundaries_[boundary].end == edit.span.begin &&
                (edit.factory || edit.text.as_str() == "("_str)) {
                copy_until(boundaries_[boundary++].begin);
                output.push(u16(';'));
            }
            copy_until(edit.span.begin);
            if (edit.factory) {
                write("("_str);
                write(name.as_str());
                write("("_str);
            }
            write(edit.text.as_str());
            offset = edit.span.end;
            if (boundary < boundaries_.len() && boundaries_[boundary].begin == offset) {
                if (edit.text.as_str() != ";"_str)
                    output.push(u16(';'));
                ++boundary;
            }
        }
        copy_until(input.len());
        return JsString::from_units(rstd::move(output));
    }
};
} // namespace vecjs
