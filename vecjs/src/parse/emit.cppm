module vecjs:parse.emit;
import :parse.ast;
import :parse.lexer;
import rstd;

using namespace rstd::prelude;
using namespace rstd::literals;

namespace vecjs {

class ModuleMappings {
    struct Position {
        usize line{}, column{};
        bool cr{};
        void advance(unsigned c) {
            if (line_terminator(c)) {
                if (!cr || c != '\n')
                    ++line;
                column = usize();
            } else
                ++column;
            cr = c == '\r';
        }
    };
    const Source &source_;
    String mappings_;
    Position original_, generated_;
    usize offset_{}, previous_line_{}, previous_column_{}, previous_generated_{};
    bool segment_{};

    void delta(usize value, usize previous) {
        constexpr auto alphabet =
            "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
        auto magnitude = (value < previous ? previous - value : value - previous).to_primitive();
        auto bits = (magnitude << 1) | (value < previous);
        do {
            auto digit = bits & 31;
            bits >>= 5;
            mappings_.push(static_cast<char32_t>(alphabet[digit | (bits ? 32 : 0)]));
        } while (bits);
    }

  public:
    explicit ModuleMappings(const Source &source) : source_(source) {}

    void mark(Option<usize> at) {
        if (!at && !segment_)
            return;
        if (segment_)
            mappings_.push(U',');
        segment_ = true;
        delta(generated_.column, previous_generated_);
        previous_generated_ = generated_.column;
        if (!at)
            return;
        while (offset_ < *at)
            original_.advance(source_.text().at(offset_++).to_primitive());
        mappings_.push(U'A');
        delta(original_.line, previous_line_);
        delta(original_.column, previous_column_);
        previous_line_ = original_.line;
        previous_column_ = original_.column;
    }
    void advance(unsigned c) {
        auto line = generated_.line;
        generated_.advance(c);
        if (line != generated_.line) {
            mappings_.push(U';');
            previous_generated_ = usize();
            segment_ = false;
        }
    }
    auto finish(ref<str> name) -> SourceMap {
        if (name.is_empty())
            name = source_.name().is_empty() ? "<input>"_str : source_.name();
        return {String::make(name), source_.text().to_utf8_lossy(), rstd::move(mappings_)};
    }
};

class ModuleWriter {
    slice<u16> input_;
    slice<Span> tokens_;
    Vec<u16> output_;
    ModuleMappings mappings_;
    TransformOptions options_;
    usize offset_{}, token_{};
    bool space_{}, newline_{};

    void flush(unsigned next) {
        if (!space_)
            return;
        if (!output_.is_empty()) {
            auto last = output_[output_.len() - usize(1)].to_primitive();
            bool line = newline_ && last != ';' && last != '{' && last != ',' && next != '}';
            if (line || Lexer::requires_separator(last, next)) {
                unsigned c = line ? '\n' : ' ';
                output_.push(u16(c));
                if (options_.sourcemap)
                    mappings_.advance(c);
            }
        }
        space_ = newline_ = false;
    }
    void write(slice<u16> text, Option<usize> origin, bool original = false) {
        if (text.is_empty())
            return;
        flush(text[usize()].to_primitive());
        output_.extend_from_slice(text);
        if (options_.sourcemap) {
            mappings_.mark(origin);
            for (usize i{}; i < text.len(); ++i) {
                auto cp = text[i].to_primitive();
                mappings_.advance(cp);
                auto next = i + usize(1);
                if (original && line_terminator(cp) && next < text.len() &&
                    !(cp == '\r' && text[next] == u16('\n')))
                    mappings_.mark(Some(*origin + next));
            }
        }
    }
    void trivia(slice<u16> text) {
        if (!options_.minify) {
            output_.extend_from_slice(text);
            if (options_.sourcemap)
                for (auto unit : text)
                    mappings_.advance(unit.to_primitive());
            return;
        }
        bool line = false, checked = false;
        for (usize i{}; i < text.len(); ++i) {
            auto c = text[i].to_primitive();
            line |= line_terminator(c);
            if (!checked && (c == '#' || c == '!' || c == '@')) {
                auto gap = JsString::from_slice(text).to_utf8_lossy();
                auto value = gap.as_str();
                if (value.starts_with("#!"_str) || value.contains("/*!"_str) ||
                    value.contains("//!"_str) || value.contains("@license"_str) ||
                    value.contains("@preserve"_str)) {
                    write(text, Some(usize(offset_)), true);
                    return;
                }
                checked = true;
            }
        }
        space_ = true;
        newline_ |= line;
    }

  public:
    ModuleWriter(const Source &source, slice<Span> tokens, TransformOptions options)
        : input_(source.text().units()), tokens_(tokens),
          output_(Vec<u16>::with_capacity(input_.len())), mappings_(source), options_(options) {}
    void skip(usize end) { offset_ = end; }
    void copy(usize end) {
        if (!options_.minify && !options_.sourcemap) {
            output_.extend_from_slice(input_.subslice(offset_, end - offset_));
            offset_ = end;
            return;
        }
        while (offset_ < end) {
            while (token_ < tokens_.len() && tokens_[token_].end <= offset_)
                ++token_;
            if (token_ == tokens_.len() || tokens_[token_].begin > offset_) {
                auto stop = token_ < tokens_.len() && tokens_[token_].begin < end
                                ? tokens_[token_].begin
                                : end;
                trivia(input_.subslice(offset_, stop - offset_));
                offset_ = stop;
            } else {
                auto stop = tokens_[token_].end < end ? tokens_[token_].end : end;
                write(input_.subslice(offset_, stop - offset_), Some(usize(offset_)), true);
                offset_ = stop;
            }
        }
    }
    void insert(ref<str> text, Option<usize> origin = None()) {
        if (options_.minify && text == " "_str)
            space_ = true;
        else
            write(JsString::from_utf8(text).units(), origin);
    }
    auto finish(const Script &script) -> TransformedModule {
        return {script, JsString::from_units(rstd::move(output_)),
                options_.sourcemap ? Some(mappings_.finish(options_.source_name))
                                   : None<SourceMap>()};
    }
};

} // namespace vecjs
