module vecjs:parse.transform;
import :parse.ast;
import :parse.emit;
import :parse.shake;
import rstd;
import rstd.json;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs {

// The parser owns every boundary. Unchanged regions retain their original UTF-16 text.
class ModuleTransform : private PreparedModule::Storage {
    using Edit = PreparedModule::Edit;
    bool record_tokens_;
    bool record_items_;
    ref<str> runtime_;
    rstd::collections::HashSet<String> names_;
    usize item_{};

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
    ModuleTransform(ref<str> runtime, bool tokens, bool items)
        : record_tokens_(tokens), record_items_(items), runtime_(runtime) {}

    void token(Span span) {
        if (!record_tokens_)
            return;
        // Speculative type arguments may have rewound the lexer.
        while (!tokens_.is_empty() && tokens_[tokens_.len() - usize(1)].end > span.begin)
            (void)tokens_.pop();
        tokens_.push(Span(span));
    }

    void identifier(const JsString &name) {
        // A nested parameter or even a free reference may shadow the generated import.
        if (!runtime_.is_empty() && name.length() >= usize(4) && name.at(usize()) == u16('$'))
            names_.insert(name.to_utf8_lossy());
    }
    void module_item(usize start, usize expressions, usize exports, usize statements) {
        item_ = start;
        if (record_items_)
            items_.push(PreparedModule::Item{start, expressions, exports, statements});
    }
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

    auto finish(Script script) -> PreparedModule {
        alias_ = alias();
        if (import_at_)
            injection_ = rstd::format("import {{jsx as {}}} from {};\n", alias_,
                                      quote(JsString::from_utf8(runtime_)));
        return PreparedModule(rstd::move(script), rstd::move(*this));
    }
};

auto PreparedModule::emit(TransformOptions options) const -> TransformedModule {
    const auto &edits = data_->edits_;
    const auto &boundaries = data_->boundaries_;
    Vec<Span> removed;
    if (options.tree_shaking)
        removed = ModuleShaker::removed(script_, data_->items_.as_slice(), options.used_exports);
    if (edits.is_empty() && removed.is_empty() && !options.minify && !options.sourcemap)
        return {script_, script_.source().text(), {}};
    ModuleWriter writer(script_.source(), data_->tokens_.as_slice(), options);
    auto inject = data_->import_at_;
    auto copy_until = [&](usize end) {
        if (inject && *inject <= end) {
            writer.copy(inject.take().unwrap());
            writer.insert(data_->injection_.as_str());
        }
        writer.copy(end);
    };
    usize boundary{}, index{}, dead{};
    while (index < edits.len() || dead < removed.len()) {
        if (dead < removed.len() &&
            (index == edits.len() || removed[dead].begin <= edits[index].span.begin)) {
            auto span = removed[dead++];
            copy_until(span.begin);
            writer.insert(";"_str);
            writer.skip(span.end);
            while (index < edits.len() && edits[index].span.begin < span.end)
                ++index;
            continue;
        }
        const auto &edit = edits[index++];
        // A rewritten expression can start with '(' or become callable across a newline.
        while (boundary < boundaries.len() && boundaries[boundary].end < edit.span.begin)
            ++boundary;
        if (boundary < boundaries.len() && boundaries[boundary].end == edit.span.begin &&
            (edit.factory || edit.text.as_str() == "("_str)) {
            copy_until(boundaries[boundary++].begin);
            writer.insert(";"_str);
        }
        copy_until(edit.span.begin);
        auto at = Some(usize(edit.span.begin));
        if (edit.factory) {
            writer.insert("("_str, at);
            writer.insert(data_->alias_.as_str(), at);
            writer.insert("("_str, at);
        }
        writer.insert(edit.text.as_str(), at);
        writer.skip(edit.span.end);
        if (boundary < boundaries.len() && boundaries[boundary].begin == edit.span.end) {
            if (edit.text.as_str() != ";"_str)
                writer.insert(";"_str);
            ++boundary;
        }
    }
    copy_until(script_.source().text().length());
    return writer.finish(script_);
}
} // namespace vecjs
