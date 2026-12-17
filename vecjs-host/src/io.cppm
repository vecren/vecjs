export module vecjs.host:io;

import vecjs;

using namespace rstd::prelude;
using namespace rstd::literals;
using namespace vecjs;
using rstd::path::Path;

export namespace vecjs::host {
inline auto file_parse_options(ref<str> name, ref<str> jsx_runtime = ""_str) -> ParseOptions {
    const auto syntax = name.ends_with(".jsx"_str)   ? SourceSyntax::JSX
                        : name.ends_with(".tsx"_str) ? SourceSyntax::TSX
                        : name.ends_with(".ts"_str)  ? SourceSyntax::TypeScript
                                                     : SourceSyntax::JavaScript;
    return {.syntax = syntax, .jsx_runtime = jsx_runtime};
}

template <typename W>
    requires Impled<W, rstd::io::Write>
inline void print(W &stream, ref<str> text) {
    (void)rstd::io::write_all(stream, text.as_bytes());
}

template <typename W>
    requires Impled<W, rstd::io::Write>
inline void display(W &stream, const Value &value) {
    switch (value.tag()) {
    case Value::Tag::Undefined:
        print(stream, "undefined"_str);
        break;
    case Value::Tag::Null:
        print(stream, "null"_str);
        break;
    case Value::Tag::Boolean:
        print(stream, value.as_Boolean().value ? "true"_str : "false"_str);
        break;
    case Value::Tag::Number:
        print(stream, number::to_string(value.as_Number().value).to_utf8_lossy().as_str());
        break;
    case Value::Tag::BigInt:
        print(stream, value.as_BigInt().value.to_string().to_utf8_lossy().as_str());
        break;
    case Value::Tag::String:
        print(stream, value.as_String().value.to_utf8_lossy().as_str());
        break;
    case Value::Tag::Symbol:
        print(stream, value.as_Symbol().value.descriptive_string().to_utf8_lossy().as_str());
        break;
    case Value::Tag::Object:
        print(stream, "[object Object]"_str);
        break;
    }
}

inline auto diagnostic_name(DiagnosticKind kind) -> ref<str> {
    return kind == DiagnosticKind::SyntaxError          ? "SyntaxError"_str
           : kind == DiagnosticKind::UnsupportedFeature ? "UnsupportedFeature"_str
           : kind == DiagnosticKind::HostError          ? "HostError"_str
                                                        : "ResourceLimit"_str;
}

inline auto report(const Source &fallback, Diagnostic error) -> int {
    const auto &source = error.source ? *error.source : fallback;
    auto position = source.position(error.span.begin);
    rstd::io::eprintln("{}:{}:{}: {}: {}",
                       source.name().is_empty() ? "<script>"_str : source.name(), position.line,
                       position.column, diagnostic_name(error.kind), error.message);
    return error.kind == DiagnosticKind::SyntaxError ? 2
           : error.kind == DiagnosticKind::HostError ? 5
                                                     : 3;
}

} // namespace vecjs::host

namespace vecjs::host::detail {
struct ReadFailure {
    int code;
    String message;
};

inline auto read_bytes(ref<Path> path, usize maximum_bytes) -> Result<Vec<u8>, ReadFailure> {
    auto opened = rstd::fs::File::open(path);
    if (opened.is_err())
        return Err(ReadFailure{66, rstd::format("{}", opened.unwrap_err())});
    auto file = opened.unwrap();
    Vec<u8> bytes;
    rstd::byte buffer[4096];
    for (;;) {
        auto read = file.read(mut_ref<u8[]>::from_raw_parts(buffer, usize(4096)));
        if (read.is_err())
            return Err(
                ReadFailure{74, rstd::format("could not read source: {}", read.unwrap_err())});
        auto count = read.unwrap();
        if (count == usize())
            break;
        if (count > maximum_bytes - bytes.len())
            return Err(ReadFailure{74, "module source limit exceeded"_Str});
        bytes.extend_from_slice(slice<u8>::from_raw_parts(buffer, count));
    }
    return Ok(rstd::move(bytes));
}

inline auto read_utf8(ref<Path> path, usize maximum_bytes) -> Result<String, ReadFailure> {
    auto bytes = read_bytes(path, maximum_bytes);
    if (!bytes)
        return Err(bytes.unwrap_err());
    auto result = String::from_utf8(bytes.unwrap());
    if (result.is_err())
        return Err(ReadFailure{2, "source must be valid UTF-8"_Str});
    return Ok(result.unwrap());
}

inline auto read_source(ref<Path> path, usize maximum_bytes = usize(1024 * 1024))
    -> Result<Source, ReadFailure> {
    auto result = read_utf8(path, maximum_bytes);
    if (!result)
        return Err(result.unwrap_err());
    auto file_name = path.to_str();
    String name;
    if (file_name.is_some())
        name = String::make(*file_name);
    return Ok(Source(JsString::from_utf8(result.unwrap().as_str()), rstd::move(name)));
}
} // namespace vecjs::host::detail

export namespace vecjs::host {
inline auto load_source(ref<Path> path, usize maximum_bytes = usize(1024 * 1024))
    -> Result<Source, int> {
    auto result = detail::read_source(path, maximum_bytes);
    if (!result) {
        auto failure = result.unwrap_err();
        rstd::io::eprintln("{}: {}", path.as_os_str().display(), failure.message);
        return Err(int(failure.code));
    }
    return Ok(result.unwrap());
}
} // namespace vecjs::host
