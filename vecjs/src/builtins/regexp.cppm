module;
#include <rstd/macro.hpp>

export module vecjs:builtins.regexp;
import :builtins.common;
import :core.regexp.escape;
import :core.value.number;
import :core.array.iterator.core;
import rstd;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::regexp {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::RegExp && function <= NativeFunction::RegExpCapture9Get;
}

class LegacyStatics {
    JsString subject_;
    Option<JsString> input_override_;
    Span match_{};
    Span last_{};
    Span captures_[9]{};
    bool valid_{true};

  public:
    void update(const JsString &input, const vecjs::regexp::Match &match) {
        subject_ = input;
        input_override_ = None();
        valid_ = true;
        match_ = match.full;
        const auto count = match.captures.len();
        for (unsigned i = 0; i < 9; ++i) {
            auto index = usize(i);
            captures_[i] = index < count && match.captures[index] ? *match.captures[index] : Span{};
        }
        last_ = count != usize() && match.captures[count - usize(1)]
                    ? *match.captures[count - usize(1)]
                    : Span{};
    }
    void invalidate() {
        subject_ = JsString{};
        input_override_ = None();
        valid_ = false;
    }
    void set_input(JsString input) { input_override_ = Some(rstd::move(input)); }
    auto get(NativeFunction function) const -> Option<JsString> {
        if (function == NativeFunction::RegExpInputGet && input_override_)
            return Some(JsString(*input_override_));
        if (!valid_)
            return None();
        Span range{};
        switch (function) {
        case NativeFunction::RegExpInputGet:
            return Some(JsString(subject_));
        case NativeFunction::RegExpLastMatchGet:
            range = match_;
            break;
        case NativeFunction::RegExpLastParenGet:
            range = last_;
            break;
        case NativeFunction::RegExpLeftContextGet:
            range = Span{usize(), match_.begin};
            break;
        case NativeFunction::RegExpRightContextGet:
            range = Span{match_.end, subject_.length()};
            break;
        default:
            if (function < NativeFunction::RegExpCapture1Get ||
                function > NativeFunction::RegExpCapture9Get)
                return None();
            range = captures_[static_cast<unsigned>(function) -
                              static_cast<unsigned>(NativeFunction::RegExpCapture1Get)];
            break;
        }
        return Some(subject_.substring(range.begin, range.end));
    }
};

inline auto escaped_source(const JsString &source) -> JsString {
    if (source.empty())
        return text("(?:)"_str);
    Vec<u16> result;
    unsigned backslashes{};
    bool in_class = false;
    for (auto unit : source.units()) {
        unsigned cp = unit.to_primitive();
        bool escaped = (backslashes & 1) != 0;
        if (!escaped && (cp == '[' || cp == ']'))
            in_class = cp == '[';
        if (cp == '/' && !escaped && !in_class)
            result.push(u16('\\'));
        if (cp == '\n' || cp == '\r' || cp == 0x2028 || cp == 0x2029) {
            if (!escaped)
                result.push(u16('\\'));
            if (cp == '\n' || cp == '\r')
                result.push(u16(cp == '\n' ? 'n' : 'r'));
            else {
                result.push(u16('u'));
                result.push(u16('2'));
                result.push(u16('0'));
                result.push(u16('2'));
                result.push(u16(cp == 0x2028 ? '8' : '9'));
            }
        } else {
            result.push(u16(cp));
        }
        backslashes = cp == '\\' ? backslashes + 1 : 0;
    }
    return JsString::from_units(rstd::move(result));
}

inline auto flag_character(NativeFunction function) -> unsigned {
    switch (function) {
    case NativeFunction::RegExpHasIndicesGet:
        return 'd';
    case NativeFunction::RegExpGlobalGet:
        return 'g';
    case NativeFunction::RegExpIgnoreCaseGet:
        return 'i';
    case NativeFunction::RegExpMultilineGet:
        return 'm';
    case NativeFunction::RegExpDotAllGet:
        return 's';
    case NativeFunction::RegExpUnicodeGet:
        return 'u';
    case NativeFunction::RegExpUnicodeSetsGet:
        return 'v';
    case NativeFunction::RegExpStickyGet:
        return 'y';
    default:
        return 0;
    }
}

inline auto contains_code_unit(const JsString &value, unsigned code_unit) -> bool {
    for (auto unit : value.units())
        if (unit.to_primitive() == code_unit)
            return true;
    return false;
}
inline auto advance_string_index(const JsString &input, double index, bool unicode) -> double {
    double next = index + 1;
    if (unicode && next < static_cast<double>(input.length().to_primitive())) {
        auto offset = usize(static_cast<rstd::size_t>(index));
        if (input.code_point_at(offset) > 0xffff)
            ++next;
    }
    return next;
}

class IteratorGuard {
    Heap &heap_;
    ObjectId id_;
    Option<rstd::uint64_t> next_;

  public:
    IteratorGuard(Heap &heap, ObjectId id) : heap_(heap), id_(id) {}
    ~IteratorGuard() { heap_.finish_iterator(id_, next_).unwrap(); }
    void yield(rstd::uint64_t next) { next_ = Some(next); }
};

template <class Context>
auto builtin_exec(Context &context, Value receiver, const JsString &input, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (!heap.has_regexp_matcher(receiver))
        return Ok(context.type_error("incompatible RegExp receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    auto read = rstd_try(context.get(receiver, text("lastIndex"_str), span));
    if (read.abrupt())
        return Ok(rstd::move(read));
    auto converted = rstd_try(coercion::to_number(context, *read.value(), span));
    if (converted.abrupt())
        return Ok(rstd::move(converted));
    double last_index = number::to_length(converted.value()->as_Number().value);
    auto id = retained.value().as_Object().id;
    bool global = heap.regexp_has_flag(id, 'g').unwrap();
    bool sticky = heap.regexp_has_flag(id, 'y').unwrap();
    bool indices = heap.regexp_has_flag(id, 'd').unwrap();
    if (!global && !sticky)
        last_index = 0;
    const auto &limits = context.run_options();
    auto matched = heap.regexp_search(id, input, usize(static_cast<rstd::uint64_t>(last_index)),
                                      limits.max_regexp_steps, limits.max_regexp_states);
    if (matched.is_err()) {
        auto failure = matched.unwrap_err();
        if (failure.is_Match()) {
            if (failure.as_Match().value == vecjs::regexp::MatchError::Limit)
                return Err(Diagnostic{DiagnosticKind::ResourceLimit, span,
                                      "regular expression matching limit exceeded"_str});
            return Err(Diagnostic{DiagnosticKind::UnsupportedFeature, span,
                                  "regular expression matching is not supported"_str});
        }
        return Ok(context.type_error("incompatible RegExp receiver"_str));
    }
    auto match = matched.unwrap();
    if (match.is_none()) {
        if (global || sticky) {
            auto reset =
                rstd_try(context.set(receiver, text("lastIndex"_str), Value::Number(0), span));
            if (reset.abrupt())
                return Ok(rstd::move(reset));
        }
        return normal(Value::Null());
    }
    if (global || sticky) {
        auto written = rstd_try(
            context.set(receiver, text("lastIndex"_str),
                        Value::Number(static_cast<double>(match->full.end.to_primitive())), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
    }
    auto names = heap.regexp_named_captures(id).unwrap();
    auto result =
        heap.make_array(static_cast<rstd::uint32_t>(match->captures.len().to_primitive() + 1),
                        Some(context.intrinsics().array_prototype))
            .unwrap();
    auto result_id = result.value().as_Object().id;
    data(heap, result_id, "index"_str,
         Value::Number(static_cast<double>(match->full.begin.to_primitive())), true);
    data(heap, result_id, "input"_str, Value::String(input), true);
    auto define_named = [&](ObjectId owner, Option<ObjectId> indices_id) {
        Vec<JsString> matched_names;
        for (const auto &name : names) {
            const auto &capture = match->captures[usize(name.capture - 1)];
            bool already_matched = false;
            for (const auto &matched_name : matched_names)
                if (matched_name == name.name) {
                    already_matched = true;
                    break;
                }
            if (capture.is_none() && already_matched)
                continue;
            Value value;
            if (indices_id.is_some()) {
                value = heap.get(*indices_id, number::to_string(static_cast<double>(name.capture)))
                            .unwrap();
            } else if (capture.is_some()) {
                value = Value::String(input.substring(capture->begin, capture->end));
            }
            (void)heap.define_data_property(owner, {name.name, value, true, true, true}).unwrap();
            if (capture.is_some() && !already_matched)
                matched_names.push(JsString(name.name));
        }
    };
    if (names.is_empty()) {
        data(heap, result_id, "groups"_str, Value{}, true);
    } else {
        auto groups = heap.make_object().unwrap();
        define_named(groups.value().as_Object().id, None<ObjectId>());
        data(heap, result_id, "groups"_str, groups.value(), true);
    }
    auto element = [&](usize index, Option<Span> capture) {
        Value value = capture.is_some()
                          ? Value::String(input.substring(capture->begin, capture->end))
                          : Value{};
        (void)heap
            .define_data_property(result_id,
                                  {number::to_string(static_cast<double>(index.to_primitive())),
                                   value, true, true, true})
            .unwrap();
    };
    element(usize(), Some(match->full));
    for (usize index{}; index < match->captures.len(); ++index)
        element(index + usize(1), match->captures[index]);
    if (indices) {
        auto indices_array =
            heap.make_array(static_cast<rstd::uint32_t>(match->captures.len().to_primitive() + 1),
                            Some(context.intrinsics().array_prototype))
                .unwrap();
        auto index_id = indices_array.value().as_Object().id;
        auto pair = [&](usize index, Option<Span> capture) {
            Value value;
            if (capture.is_some()) {
                auto range =
                    heap.make_array(2, Some(context.intrinsics().array_prototype)).unwrap();
                auto range_id = range.value().as_Object().id;
                (void)heap
                    .define_data_property(
                        range_id,
                        {text("0"_str),
                         Value::Number(static_cast<double>(capture->begin.to_primitive())), true,
                         true, true})
                    .unwrap();
                (void)heap
                    .define_data_property(
                        range_id, {text("1"_str),
                                   Value::Number(static_cast<double>(capture->end.to_primitive())),
                                   true, true, true})
                    .unwrap();
                value = range.value();
            }
            (void)heap
                .define_data_property(index_id,
                                      {number::to_string(static_cast<double>(index.to_primitive())),
                                       value, true, true, true})
                .unwrap();
        };
        pair(usize(), Some(match->full));
        for (usize index{}; index < match->captures.len(); ++index)
            pair(index + usize(1), match->captures[index]);
        if (names.is_empty()) {
            data(heap, index_id, "groups"_str, Value{}, true);
        } else {
            auto groups = heap.make_object().unwrap();
            define_named(groups.value().as_Object().id, Some(index_id));
            data(heap, index_id, "groups"_str, groups.value(), true);
        }
        data(heap, result_id, "indices"_str, indices_array.value(), true);
    }
    if (heap.object_realm(id).unwrap() == context.realm_id()) {
        auto &statics = context.regexp_statics();
        if (heap.regexp_legacy_enabled(id).unwrap())
            statics.update(input, *match);
        else
            statics.invalidate();
    }
    return normal(result.value());
}

template <class Context>
auto regexp_exec(Context &context, Value receiver, const JsString &input, Span span)
    -> Result<Completion, Diagnostic> {
    auto retained = context.heap().root(receiver).unwrap();
    auto selected = rstd_try(context.get(retained.value(), text("exec"_str), span));
    if (selected.abrupt())
        return Ok(rstd::move(selected));
    auto exec = context.heap().root(*selected.value()).unwrap();
    if (!context.is_callable(exec.value()))
        return builtin_exec(context, retained.value(), input, span);
    Vec<Value> arguments;
    arguments.push(Value::String(input));
    auto match = rstd_try(context.call(exec.value(), retained.value(), arguments.as_slice(), span));
    if (match.abrupt())
        return Ok(rstd::move(match));
    if (!match.value()->is_Object() && !match.value()->is_Null())
        return Ok(context.type_error("RegExp exec result must be object or null"_str));
    return Ok(rstd::move(match));
}

template <class Context, class Install>
auto initialize_pattern(Context &context, Value pattern, Value flags, Span span, Install install)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto pattern_root = heap.root(pattern).unwrap();
    auto flags_root = heap.root(flags).unwrap();
    auto source_text = rstd_try(pattern_root.value().is_Undefined()
                                    ? normal(Value::String(JsString{}))
                                    : coercion::to_string(context, pattern_root.value(), span));
    if (source_text.abrupt())
        return Ok(rstd::move(source_text));
    auto source = source_text.value()->as_String().value;
    auto flag_text = rstd_try(flags_root.value().is_Undefined()
                                  ? normal(Value::String(JsString{}))
                                  : coercion::to_string(context, flags_root.value(), span));
    if (flag_text.abrupt())
        return Ok(rstd::move(flag_text));
    auto parsed_flags = vecjs::regexp::parse_flags(flag_text.value()->as_String().value);
    if (parsed_flags.is_err())
        return Ok(context.syntax_error("invalid regular expression flags"_str));
    auto parsed = vecjs::regexp::parse_pattern(source, parsed_flags.unwrap());
    if (parsed.is_err()) {
        auto error = parsed.unwrap_err();
        if (error.kind == vecjs::regexp::PatternErrorKind::Invalid)
            return Ok(context.syntax_error("invalid regular expression pattern"_str));
        return Err(Diagnostic{error.kind == vecjs::regexp::PatternErrorKind::Limit
                                  ? DiagnosticKind::ResourceLimit
                                  : DiagnosticKind::UnsupportedFeature,
                              span, "regular expression pattern is not supported"_str});
    }
    return install(make_rc<vecjs::regexp::Program>(parsed.unwrap()));
}

template <class Context>
auto create(Context &context, Value pattern, Value flags, ObjectId prototype, Span span,
            bool legacy = true) -> Result<Completion, Diagnostic> {
    return initialize_pattern(
        context, pattern, flags, span, [&](Rc<vecjs::regexp::Program> program) {
            auto result =
                context.heap().make_regexp(rstd::move(program), Some(prototype), legacy).unwrap();
            return normal(result.value());
        });
}

template <class Context>
auto compile(Context &context, Value receiver, Value pattern, Value flags, Span span)
    -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    if (!receiver.is_Object() || !heap.regexp_legacy_enabled(receiver.as_Object().id).unwrap() ||
        heap.object_realm(receiver.as_Object().id).unwrap() != context.realm_id())
        return Ok(context.type_error("incompatible RegExp.compile receiver"_str));
    auto retained = heap.root(receiver).unwrap();
    auto install = [&](Rc<vecjs::regexp::Program> program) -> Result<Completion, Diagnostic> {
        // A non-writable lastIndex throws after the matcher has already changed.
        heap.replace_regexp_program(receiver.as_Object().id, rstd::move(program)).unwrap();
        auto reset = rstd_try(context.set(receiver, text("lastIndex"_str), Value::Number(0), span));
        if (reset.abrupt())
            return Ok(rstd::move(reset));
        return normal(retained.value());
    };
    if (heap.has_regexp_matcher(pattern)) {
        if (!flags.is_Undefined())
            return Ok(context.type_error("flags must be undefined for a RegExp pattern"_str));
        return install(heap.regexp_program(pattern.as_Object().id).unwrap());
    }
    return initialize_pattern(context, pattern, flags, span, install);
}

template <class Context>
auto create(Context &context, Value pattern, Value flags, Span span)
    -> Result<Completion, Diagnostic> {
    auto retained_pattern = context.heap().root(pattern).unwrap();
    auto retained_flags = context.heap().root(flags).unwrap();
    auto constructor = Value::Object(context.intrinsics().regexp_constructor);
    Vec<Value> arguments;
    arguments.push(retained_pattern.value());
    arguments.push(retained_flags.value());
    return context.construct(constructor, arguments.as_slice(), constructor, span);
}

template <class Context>
auto create(Context &context, Value pattern, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto retained = heap.root(pattern).unwrap();
    auto constructor = Value::Object(context.intrinsics().regexp_constructor);
    auto prototype = rstd_try(
        prototype_from_constructor(context, constructor, PrototypeIntrinsic::RegExp, span));
    if (prototype.abrupt())
        return Ok(rstd::move(prototype));
    auto prototype_root = heap.root(*prototype.value()).unwrap();
    return create(context, retained.value(), Value{}, prototype_root.value().as_Object().id, span);
}

template <class Context>
auto invoke(Context &context, NativeFunction function, Value callee, Value receiver,
            slice<Value> args, Value new_target, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto pattern = heap.root(argument(args, 0)).unwrap();
    if (function == NativeFunction::RegExpCompile)
        return compile(context, receiver, pattern.value(), argument(args, 1), span);
    if (function >= NativeFunction::RegExpInputGet &&
        function <= NativeFunction::RegExpCapture9Get) {
        if (!same_value(receiver, Value::Object(context.intrinsics().regexp_constructor)))
            return Ok(context.type_error("incompatible RegExp static receiver"_str));
        if (function == NativeFunction::RegExpInputSet) {
            auto converted = rstd_try(coercion::to_string(context, pattern.value(), span));
            if (converted.abrupt())
                return Ok(rstd::move(converted));
            context.regexp_statics().set_input(converted.value()->as_String().value);
            return normal(Value{});
        }
        auto value = context.regexp_statics().get(function);
        if (value.is_none())
            return Ok(context.type_error("invalidated RegExp static property"_str));
        return normal(Value::String(value.unwrap()));
    }
    if (function == NativeFunction::RegExpStringIteratorNext) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp string iterator"_str));
        auto retained = heap.root(receiver).unwrap();
        auto resumed = heap.resume_regexp_string_iterator(receiver.as_Object().id);
        if (resumed.is_err())
            return Ok(context.type_error("incompatible or executing RegExp string iterator"_str));
        auto snapshot = resumed.unwrap();
        if (snapshot.is_none())
            return Ok(
                iteration::result(heap, context.intrinsics().object_prototype, Value{}, true));
        IteratorGuard guard(heap, receiver.as_Object().id);
        if (snapshot->position != 0)
            return Ok(
                iteration::result(heap, context.intrinsics().object_prototype, Value{}, true));
        auto matcher = heap.root(snapshot->source).unwrap();
        auto match = rstd_try(regexp_exec(context, matcher.value(), snapshot->input, span));
        if (match.abrupt())
            return Ok(rstd::move(match));
        if (match.value()->is_Null())
            return Ok(
                iteration::result(heap, context.intrinsics().object_prototype, Value{}, true));
        auto match_root = heap.root(*match.value()).unwrap();
        if (snapshot->global) {
            auto selected = rstd_try(context.get(match_root.value(), text("0"_str), span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            auto selected_root = heap.root(*selected.value()).unwrap();
            auto matched = rstd_try(coercion::to_string(context, selected_root.value(), span));
            if (matched.abrupt())
                return Ok(rstd::move(matched));
            if (matched.value()->as_String().value.empty()) {
                auto last = rstd_try(context.get(matcher.value(), text("lastIndex"_str), span));
                if (last.abrupt())
                    return Ok(rstd::move(last));
                auto last_root = heap.root(*last.value()).unwrap();
                auto numeric = rstd_try(coercion::to_number(context, last_root.value(), span));
                if (numeric.abrupt())
                    return Ok(rstd::move(numeric));
                double next = advance_string_index(
                    snapshot->input, number::to_length(numeric.value()->as_Number().value),
                    snapshot->unicode);
                auto written = rstd_try(
                    context.set(matcher.value(), text("lastIndex"_str), Value::Number(next), span));
                if (written.abrupt())
                    return Ok(rstd::move(written));
            }
        }
        guard.yield(snapshot->global ? 0 : 1);
        return Ok(iteration::result(heap, context.intrinsics().object_prototype, match_root.value(),
                                    false));
    }
    if (function == NativeFunction::RegExpMatchAll) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        auto converted = rstd_try(coercion::to_string(context, pattern.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        auto constructor = rstd_try(
            species_constructor(context, retained.value(),
                                Value::Object(context.intrinsics().regexp_constructor), span));
        if (constructor.abrupt())
            return Ok(rstd::move(constructor));
        auto constructor_root = heap.root(*constructor.value()).unwrap();
        auto flags = rstd_try(context.get(retained.value(), text("flags"_str), span));
        if (flags.abrupt())
            return Ok(rstd::move(flags));
        auto flags_root = heap.root(*flags.value()).unwrap();
        auto converted_flags = rstd_try(coercion::to_string(context, flags_root.value(), span));
        if (converted_flags.abrupt())
            return Ok(rstd::move(converted_flags));
        auto flag_string = converted_flags.value()->as_String().value;
        Vec<Value> arguments;
        arguments.push(retained.value());
        arguments.push(Value::String(flag_string));
        auto created = rstd_try(context.construct(constructor_root.value(), arguments.as_slice(),
                                                  constructor_root.value(), span));
        if (created.abrupt())
            return Ok(rstd::move(created));
        auto matcher = heap.root(*created.value()).unwrap();
        auto last = rstd_try(context.get(retained.value(), text("lastIndex"_str), span));
        if (last.abrupt())
            return Ok(rstd::move(last));
        auto last_root = heap.root(*last.value()).unwrap();
        auto numeric = rstd_try(coercion::to_number(context, last_root.value(), span));
        if (numeric.abrupt())
            return Ok(rstd::move(numeric));
        double index = number::to_length(numeric.value()->as_Number().value);
        auto written = rstd_try(
            context.set(matcher.value(), text("lastIndex"_str), Value::Number(index), span));
        if (written.abrupt())
            return Ok(rstd::move(written));
        bool global = contains_code_unit(flag_string, 'g');
        bool unicode = contains_code_unit(flag_string, 'u') || contains_code_unit(flag_string, 'v');
        return normal(
            heap.make_regexp_string_iterator(matcher.value(), rstd::move(input), global, unicode,
                                             context.intrinsics().regexp_string_iterator_prototype)
                .unwrap()
                .value());
    }
    if (function == NativeFunction::RegExpSpeciesGet)
        return normal(receiver);
    if (function == NativeFunction::RegExpToString) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        auto source = rstd_try(context.get(retained.value(), text("source"_str), span));
        if (source.abrupt())
            return Ok(rstd::move(source));
        auto source_root = heap.root(*source.value()).unwrap();
        auto source_text = rstd_try(coercion::to_string(context, source_root.value(), span));
        if (source_text.abrupt())
            return Ok(rstd::move(source_text));
        auto source_string = source_text.value()->as_String().value;
        auto flags = rstd_try(context.get(retained.value(), text("flags"_str), span));
        if (flags.abrupt())
            return Ok(rstd::move(flags));
        auto flags_text = rstd_try(coercion::to_string(context, *flags.value(), span));
        if (flags_text.abrupt())
            return Ok(rstd::move(flags_text));
        return normal(Value::String(text("/"_str)
                                        .concat(source_string)
                                        .concat(text("/"_str))
                                        .concat(flags_text.value()->as_String().value)));
    }
    if (function == NativeFunction::RegExpSourceGet) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto source = heap.regexp_source(receiver.as_Object().id).unwrap();
        if (source.is_some())
            return normal(Value::String(escaped_source(*source)));
        if (receiver.as_Object().id == context.intrinsics().regexp_prototype)
            return normal(Value::String(text("(?:)"_str)));
        return Ok(context.type_error("incompatible RegExp receiver"_str));
    }
    unsigned flag = flag_character(function);
    if (flag) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        if (!heap.has_regexp_matcher(receiver)) {
            if (receiver.as_Object().id == context.intrinsics().regexp_prototype)
                return normal(Value{});
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        }
        return normal(Value::Boolean(heap.regexp_has_flag(receiver.as_Object().id, flag).unwrap()));
    }
    if (function == NativeFunction::RegExpFlagsGet) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        struct FlagProperty {
            ref<str> name;
            unsigned code;
        };
        const FlagProperty properties[] = {{"hasIndices"_str, 'd'},  {"global"_str, 'g'},
                                           {"ignoreCase"_str, 'i'},  {"multiline"_str, 'm'},
                                           {"dotAll"_str, 's'},      {"unicode"_str, 'u'},
                                           {"unicodeSets"_str, 'v'}, {"sticky"_str, 'y'}};
        Vec<u16> result;
        for (const auto &entry : properties) {
            auto selected = rstd_try(context.get(retained.value(), text(entry.name), span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            if (selected.value()->to_boolean())
                result.push(u16(entry.code));
        }
        return normal(Value::String(JsString::from_units(rstd::move(result))));
    }
    if (function == NativeFunction::RegExpSearch) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        auto converted = rstd_try(coercion::to_string(context, pattern.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        auto previous = rstd_try(context.get(retained.value(), text("lastIndex"_str), span));
        if (previous.abrupt())
            return Ok(rstd::move(previous));
        auto previous_root = heap.root(*previous.value()).unwrap();
        if (!same_value(previous_root.value(), Value::Number(0))) {
            auto reset = rstd_try(
                context.set(retained.value(), text("lastIndex"_str), Value::Number(0), span));
            if (reset.abrupt())
                return Ok(rstd::move(reset));
        }
        auto matched = rstd_try(regexp_exec(context, retained.value(), input, span));
        if (matched.abrupt())
            return Ok(rstd::move(matched));
        auto result = heap.root(*matched.value()).unwrap();
        auto current = rstd_try(context.get(retained.value(), text("lastIndex"_str), span));
        if (current.abrupt())
            return Ok(rstd::move(current));
        if (!same_value(*current.value(), previous_root.value())) {
            auto restored = rstd_try(
                context.set(retained.value(), text("lastIndex"_str), previous_root.value(), span));
            if (restored.abrupt())
                return Ok(rstd::move(restored));
        }
        if (result.value().is_Null())
            return normal(Value::Number(-1));
        return context.get(result.value(), text("index"_str), span);
    }
    if (function == NativeFunction::RegExpMatch) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        auto converted = rstd_try(coercion::to_string(context, pattern.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        auto flags = rstd_try(context.get(retained.value(), text("flags"_str), span));
        if (flags.abrupt())
            return Ok(rstd::move(flags));
        auto flags_root = heap.root(*flags.value()).unwrap();
        auto flags_text = rstd_try(coercion::to_string(context, flags_root.value(), span));
        if (flags_text.abrupt())
            return Ok(rstd::move(flags_text));
        auto selected_flags = flags_text.value()->as_String().value;
        if (!contains_code_unit(selected_flags, 'g'))
            return regexp_exec(context, retained.value(), input, span);
        bool unicode =
            contains_code_unit(selected_flags, 'u') || contains_code_unit(selected_flags, 'v');
        auto reset =
            rstd_try(context.set(retained.value(), text("lastIndex"_str), Value::Number(0), span));
        if (reset.abrupt())
            return Ok(rstd::move(reset));
        auto matches = heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
        usize index;
        for (;;) {
            rstd_try(context.tick(span));
            auto executed = rstd_try(regexp_exec(context, retained.value(), input, span));
            if (executed.abrupt())
                return Ok(rstd::move(executed));
            if (executed.value()->is_Null())
                return index == usize() ? normal(Value::Null()) : normal(matches.value());
            auto result = heap.root(*executed.value()).unwrap();
            auto selected = rstd_try(context.get(result.value(), text("0"_str), span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            auto selected_root = heap.root(*selected.value()).unwrap();
            auto converted_match =
                rstd_try(coercion::to_string(context, selected_root.value(), span));
            if (converted_match.abrupt())
                return Ok(rstd::move(converted_match));
            auto match_string = converted_match.value()->as_String().value;
            (void)heap
                .define_data_property(matches.value().as_Object().id,
                                      {number::to_string(static_cast<double>(index.to_primitive())),
                                       Value::String(match_string), true, true, true})
                .unwrap();
            if (match_string.empty()) {
                auto last = rstd_try(context.get(retained.value(), text("lastIndex"_str), span));
                if (last.abrupt())
                    return Ok(rstd::move(last));
                auto numeric = rstd_try(coercion::to_number(context, *last.value(), span));
                if (numeric.abrupt())
                    return Ok(rstd::move(numeric));
                double next = advance_string_index(
                    input, number::to_length(numeric.value()->as_Number().value), unicode);
                auto written = rstd_try(context.set(retained.value(), text("lastIndex"_str),
                                                    Value::Number(next), span));
                if (written.abrupt())
                    return Ok(rstd::move(written));
            }
            ++index;
        }
    }
    if (function == NativeFunction::RegExpReplace) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        auto replace_value = heap.root(argument(args, 1)).unwrap();
        auto converted = rstd_try(coercion::to_string(context, pattern.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        bool functional = context.is_callable(replace_value.value());
        JsString replacement_text;
        if (!functional) {
            auto value = rstd_try(coercion::to_string(context, replace_value.value(), span));
            if (value.abrupt())
                return Ok(rstd::move(value));
            replacement_text = value.value()->as_String().value;
        }
        auto flags = rstd_try(context.get(retained.value(), text("flags"_str), span));
        if (flags.abrupt())
            return Ok(rstd::move(flags));
        auto flags_root = heap.root(*flags.value()).unwrap();
        auto flags_value = rstd_try(coercion::to_string(context, flags_root.value(), span));
        if (flags_value.abrupt())
            return Ok(rstd::move(flags_value));
        auto flag_text = flags_value.value()->as_String().value;
        bool global = contains_code_unit(flag_text, 'g');
        bool unicode = contains_code_unit(flag_text, 'u') || contains_code_unit(flag_text, 'v');
        if (global) {
            auto reset = rstd_try(
                context.set(retained.value(), text("lastIndex"_str), Value::Number(0), span));
            if (reset.abrupt())
                return Ok(rstd::move(reset));
        }
        Vec<Root> results;
        for (;;) {
            rstd_try(context.tick(span));
            auto executed = rstd_try(regexp_exec(context, retained.value(), input, span));
            if (executed.abrupt())
                return Ok(rstd::move(executed));
            if (executed.value()->is_Null())
                break;
            results.push(heap.root(*executed.value()).unwrap());
            if (!global)
                break;
            auto selected = rstd_try(
                context.get(results[results.len() - usize(1)].value(), text("0"_str), span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            auto selected_root = heap.root(*selected.value()).unwrap();
            auto match_value = rstd_try(coercion::to_string(context, selected_root.value(), span));
            if (match_value.abrupt())
                return Ok(rstd::move(match_value));
            if (match_value.value()->as_String().value.empty()) {
                auto last = rstd_try(context.get(retained.value(), text("lastIndex"_str), span));
                if (last.abrupt())
                    return Ok(rstd::move(last));
                auto numeric = rstd_try(coercion::to_number(context, *last.value(), span));
                if (numeric.abrupt())
                    return Ok(rstd::move(numeric));
                double next = advance_string_index(
                    input, number::to_length(numeric.value()->as_Number().value), unicode);
                auto written = rstd_try(context.set(retained.value(), text("lastIndex"_str),
                                                    Value::Number(next), span));
                if (written.abrupt())
                    return Ok(rstd::move(written));
            }
        }
        JsString output;
        usize next_source;
        for (const auto &result : results) {
            rstd_try(context.tick(span));
            auto length_value =
                rstd_try(coercion::length_of_array_like(context, result.value(), span));
            if (length_value.abrupt())
                return Ok(rstd::move(length_value));
            auto length = number::to_length(length_value.value()->as_Number().value);
            auto selected = rstd_try(context.get(result.value(), text("0"_str), span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            auto selected_root = heap.root(*selected.value()).unwrap();
            auto match_value = rstd_try(coercion::to_string(context, selected_root.value(), span));
            if (match_value.abrupt())
                return Ok(rstd::move(match_value));
            auto matched = match_value.value()->as_String().value;
            auto index_value = rstd_try(context.get(result.value(), text("index"_str), span));
            if (index_value.abrupt())
                return Ok(rstd::move(index_value));
            auto index_root = heap.root(*index_value.value()).unwrap();
            auto integer = rstd_try(coercion::to_integer(context, index_root.value(), span));
            if (integer.abrupt())
                return Ok(rstd::move(integer));
            double raw_position = integer.value()->as_Number().value;
            double input_length = static_cast<double>(input.length().to_primitive());
            auto position =
                usize(static_cast<rstd::size_t>(raw_position < 0              ? 0
                                                : raw_position > input_length ? input_length
                                                                              : raw_position));
            Vec<Option<JsString>> captures;
            for (double number = 1; number < length; ++number) {
                rstd_try(context.tick(span));
                auto capture =
                    rstd_try(context.get(result.value(), number::to_string(number), span));
                if (capture.abrupt())
                    return Ok(rstd::move(capture));
                if (capture.value()->is_Undefined()) {
                    captures.push(None<JsString>());
                } else {
                    auto capture_root = heap.root(*capture.value()).unwrap();
                    auto text_value =
                        rstd_try(coercion::to_string(context, capture_root.value(), span));
                    if (text_value.abrupt())
                        return Ok(rstd::move(text_value));
                    captures.push(Some(JsString(text_value.value()->as_String().value)));
                }
            }
            auto groups = rstd_try(context.get(result.value(), text("groups"_str), span));
            if (groups.abrupt())
                return Ok(rstd::move(groups));
            auto groups_root = heap.root(*groups.value()).unwrap();
            JsString inserted;
            if (functional) {
                Vec<Value> arguments;
                arguments.push(Value::String(matched));
                for (const auto &capture : captures)
                    arguments.push(capture.is_some() ? Value::String(*capture) : Value{});
                arguments.push(Value::Number(static_cast<double>(position.to_primitive())));
                arguments.push(Value::String(input));
                if (!groups_root.value().is_Undefined())
                    arguments.push(groups_root.value());
                auto replaced = rstd_try(
                    context.call(replace_value.value(), Value{}, arguments.as_slice(), span));
                if (replaced.abrupt())
                    return Ok(rstd::move(replaced));
                auto replaced_root = heap.root(*replaced.value()).unwrap();
                auto text_value =
                    rstd_try(coercion::to_string(context, replaced_root.value(), span));
                if (text_value.abrupt())
                    return Ok(rstd::move(text_value));
                inserted = text_value.value()->as_String().value;
            } else {
                if (!groups_root.value().is_Undefined()) {
                    auto object = rstd_try(context.to_object(groups_root.value(), span));
                    if (object.abrupt())
                        return Ok(rstd::move(object));
                    groups_root = heap.root(*object.value()).unwrap();
                }
                auto substituted = rstd_try(
                    get_substitution(context, matched, input, position, captures.as_slice(),
                                     groups_root.value(), replacement_text, span));
                if (substituted.abrupt())
                    return Ok(rstd::move(substituted));
                inserted = substituted.value()->as_String().value;
            }
            if (position >= next_source) {
                output = output.concat(input.substring(next_source, position)).concat(inserted);
                next_source = position + matched.length();
            }
        }
        if (next_source < input.length())
            output = output.concat(input.substring(next_source, input.length()));
        return normal(Value::String(rstd::move(output)));
    }
    if (function == NativeFunction::RegExpSplit) {
        if (!receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        auto limit_root = heap.root(argument(args, 1)).unwrap();
        auto converted = rstd_try(coercion::to_string(context, pattern.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        auto constructor = rstd_try(
            species_constructor(context, retained.value(),
                                Value::Object(context.intrinsics().regexp_constructor), span));
        if (constructor.abrupt())
            return Ok(rstd::move(constructor));
        auto constructor_root = heap.root(*constructor.value()).unwrap();
        auto flags = rstd_try(context.get(retained.value(), text("flags"_str), span));
        if (flags.abrupt())
            return Ok(rstd::move(flags));
        auto flags_root = heap.root(*flags.value()).unwrap();
        auto flag_text = rstd_try(coercion::to_string(context, flags_root.value(), span));
        if (flag_text.abrupt())
            return Ok(rstd::move(flag_text));
        auto flag_string = flag_text.value()->as_String().value;
        bool unicode = contains_code_unit(flag_string, 'u') || contains_code_unit(flag_string, 'v');
        if (!contains_code_unit(flag_string, 'y'))
            flag_string = flag_string.concat(text("y"_str));
        Vec<Value> arguments;
        arguments.push(retained.value());
        arguments.push(Value::String(flag_string));
        auto created = rstd_try(context.construct(constructor_root.value(), arguments.as_slice(),
                                                  constructor_root.value(), span));
        if (created.abrupt())
            return Ok(rstd::move(created));
        auto splitter = heap.root(*created.value()).unwrap();
        auto array = heap.make_array(0, Some(context.intrinsics().array_prototype)).unwrap();
        auto output = heap.root(array.value()).unwrap();
        auto output_id = output.value().as_Object().id;
        rstd::uint32_t maximum = 0xffffffffu;
        auto limit = limit_root.value();
        if (!limit.is_Undefined()) {
            auto converted_limit = rstd_try(coercion::to_number(context, limit, span));
            if (converted_limit.abrupt())
                return Ok(rstd::move(converted_limit));
            maximum = number::to_uint32(converted_limit.value()->as_Number().value);
        }
        if (maximum == 0)
            return normal(output.value());
        rstd::uint32_t length_a{};
        auto append = [&](Value item) {
            (void)heap
                .define_data_property(output_id, {number::to_string(static_cast<double>(length_a)),
                                                  rstd::move(item), true, true, true})
                .unwrap();
            ++length_a;
        };
        if (input.empty()) {
            auto executed = rstd_try(regexp_exec(context, splitter.value(), input, span));
            if (executed.abrupt())
                return Ok(rstd::move(executed));
            if (executed.value()->is_Null())
                append(Value::String(input));
            return normal(output.value());
        }
        auto size = input.length();
        usize p;
        usize q;
        while (q < size) {
            rstd_try(context.tick(span));
            auto written =
                rstd_try(context.set(splitter.value(), text("lastIndex"_str),
                                     Value::Number(static_cast<double>(q.to_primitive())), span));
            if (written.abrupt())
                return Ok(rstd::move(written));
            auto executed = rstd_try(regexp_exec(context, splitter.value(), input, span));
            if (executed.abrupt())
                return Ok(rstd::move(executed));
            if (executed.value()->is_Null()) {
                q = usize(static_cast<rstd::size_t>(
                    advance_string_index(input, static_cast<double>(q.to_primitive()), unicode)));
                continue;
            }
            auto match = heap.root(*executed.value()).unwrap();
            auto last = rstd_try(context.get(splitter.value(), text("lastIndex"_str), span));
            if (last.abrupt())
                return Ok(rstd::move(last));
            auto last_root = heap.root(*last.value()).unwrap();
            auto numeric = rstd_try(coercion::to_number(context, last_root.value(), span));
            if (numeric.abrupt())
                return Ok(rstd::move(numeric));
            double raw_end = number::to_length(numeric.value()->as_Number().value);
            auto end =
                usize(static_cast<rstd::size_t>(raw_end < static_cast<double>(size.to_primitive())
                                                    ? raw_end
                                                    : static_cast<double>(size.to_primitive())));
            if (end == p) {
                q = usize(static_cast<rstd::size_t>(
                    advance_string_index(input, static_cast<double>(q.to_primitive()), unicode)));
                continue;
            }
            append(Value::String(input.substring(p, q)));
            if (length_a == maximum)
                return normal(output.value());
            p = end;
            auto length = rstd_try(coercion::length_of_array_like(context, match.value(), span));
            if (length.abrupt())
                return Ok(rstd::move(length));
            double captures = number::to_length(length.value()->as_Number().value);
            for (double index = 1; index < captures; ++index) {
                rstd_try(context.tick(span));
                auto capture = rstd_try(context.get(match.value(), number::to_string(index), span));
                if (capture.abrupt())
                    return Ok(rstd::move(capture));
                append(*capture.value());
                if (length_a == maximum)
                    return normal(output.value());
            }
            q = p;
        }
        append(Value::String(input.substring(p, size)));
        return normal(output.value());
    }
    if (function == NativeFunction::RegExpExec || function == NativeFunction::RegExpTest) {
        if (function == NativeFunction::RegExpExec && !heap.has_regexp_matcher(receiver))
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        if (function == NativeFunction::RegExpTest && !receiver.is_Object())
            return Ok(context.type_error("incompatible RegExp receiver"_str));
        auto retained = heap.root(receiver).unwrap();
        auto converted = rstd_try(coercion::to_string(context, pattern.value(), span));
        if (converted.abrupt())
            return Ok(rstd::move(converted));
        auto input = converted.value()->as_String().value;
        if (function == NativeFunction::RegExpExec)
            return builtin_exec(context, retained.value(), input, span);
        auto match = rstd_try(regexp_exec(context, retained.value(), input, span));
        if (match.abrupt())
            return Ok(rstd::move(match));
        return normal(Value::Boolean(!match.value()->is_Null()));
    }
    if (function == NativeFunction::RegExpEscape) {
        if (!pattern.value().is_String())
            return Ok(context.type_error("RegExp.escape requires a string"_str));
        return normal(Value::String(vecjs::regexp::escape(pattern.value().as_String().value)));
    }
    auto flags = heap.root(argument(args, 1)).unwrap();
    auto is_regexp = rstd_try(coercion::is_regexp(context, pattern.value(), span));
    if (is_regexp.abrupt())
        return Ok(rstd::move(is_regexp));
    bool pattern_is_regexp = is_regexp.value()->as_Boolean().value;
    if (new_target.is_Undefined() && pattern_is_regexp && flags.value().is_Undefined()) {
        auto constructor = rstd_try(context.get(pattern.value(), text("constructor"_str), span));
        if (constructor.abrupt())
            return Ok(rstd::move(constructor));
        if (same_value(callee, *constructor.value()))
            return normal(pattern.value());
    }
    auto target = new_target.is_Undefined() ? callee : new_target;
    auto target_root = heap.root(target).unwrap();
    auto source_root = heap.root(pattern.value()).unwrap();
    auto flags_root = heap.root(flags.value()).unwrap();
    if (pattern.value().is_Object()) {
        auto source = heap.regexp_source(pattern.value().as_Object().id).unwrap();
        if (source.is_some()) {
            source_root = heap.root(Value::String(*source)).unwrap();
            if (flags.value().is_Undefined())
                flags_root =
                    heap.root(Value::String(
                                  *heap.regexp_flags(pattern.value().as_Object().id).unwrap()))
                        .unwrap();
        } else if (pattern_is_regexp) {
            auto selected = rstd_try(context.get(pattern.value(), text("source"_str), span));
            if (selected.abrupt())
                return Ok(rstd::move(selected));
            source_root = heap.root(*selected.value()).unwrap();
            if (flags.value().is_Undefined()) {
                auto selected_flags =
                    rstd_try(context.get(pattern.value(), text("flags"_str), span));
                if (selected_flags.abrupt())
                    return Ok(rstd::move(selected_flags));
                flags_root = heap.root(*selected_flags.value()).unwrap();
            }
        }
    }
    auto prototype = rstd_try(
        prototype_from_constructor(context, target_root.value(), PrototypeIntrinsic::RegExp, span));
    if (prototype.abrupt())
        return Ok(rstd::move(prototype));
    auto prototype_root = heap.root(*prototype.value()).unwrap();
    return create(
        context, source_root.value(), flags_root.value(), prototype_root.value().as_Object().id,
        span,
        same_value(target_root.value(), Value::Object(context.intrinsics().regexp_constructor)));
}

template <class Context> void initialize(Context &context, ObjectId constructor) {
    method(context, constructor, NativeFunction::RegExpEscape, "escape"_str, 1);
    auto prototype = context.intrinsics().regexp_prototype;
    method(context, prototype, NativeFunction::RegExpCompile, "compile"_str, 2);
    method(context, prototype, NativeFunction::RegExpExec, "exec"_str, 1);
    method(context, prototype, NativeFunction::RegExpTest, "test"_str, 1);
    method(context, prototype, NativeFunction::RegExpToString, "toString"_str, 0);
    auto search = context.make_function(NativeFunction::RegExpSearch, "[Symbol.search]"_str, 1);
    (void)context.heap()
        .define_data_property(prototype, {context.symbols().well_known(WellKnownSymbol::Search),
                                          search.value(), true, false, true})
        .unwrap();
    auto match = context.make_function(NativeFunction::RegExpMatch, "[Symbol.match]"_str, 1);
    (void)context.heap()
        .define_data_property(prototype, {context.symbols().well_known(WellKnownSymbol::Match),
                                          match.value(), true, false, true})
        .unwrap();
    auto replace = context.make_function(NativeFunction::RegExpReplace, "[Symbol.replace]"_str, 2);
    (void)context.heap()
        .define_data_property(prototype, {context.symbols().well_known(WellKnownSymbol::Replace),
                                          replace.value(), true, false, true})
        .unwrap();
    auto split = context.make_function(NativeFunction::RegExpSplit, "[Symbol.split]"_str, 2);
    (void)context.heap()
        .define_data_property(prototype, {context.symbols().well_known(WellKnownSymbol::Split),
                                          split.value(), true, false, true})
        .unwrap();
    auto match_all =
        context.make_function(NativeFunction::RegExpMatchAll, "[Symbol.matchAll]"_str, 1);
    (void)context.heap()
        .define_data_property(prototype, {context.symbols().well_known(WellKnownSymbol::MatchAll),
                                          match_all.value(), true, false, true})
        .unwrap();
    method(context, context.intrinsics().regexp_string_iterator_prototype,
           NativeFunction::RegExpStringIteratorNext, "next"_str, 0);
    (void)context.heap()
        .define_data_property(context.intrinsics().regexp_string_iterator_prototype,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("RegExp String Iterator"_str)), false, false,
                               true})
        .unwrap();
    auto accessor = [&](ObjectId owner, PropertyKey key, NativeFunction function, ref<str> name) {
        auto getter = context.make_function(function, name, 0);
        (void)context.heap()
            .define_accessor_property(owner,
                                      {rstd::move(key), getter.value(), Value{}, false, true})
            .unwrap();
    };
    auto input = [&](ref<str> name, ref<str> getter_name, ref<str> setter_name) {
        auto getter = context.make_function(NativeFunction::RegExpInputGet, getter_name, 0);
        auto setter = context.make_function(NativeFunction::RegExpInputSet, setter_name, 1);
        (void)context.heap()
            .define_accessor_property(constructor,
                                      {text(name), getter.value(), setter.value(), false, true})
            .unwrap();
    };
    input("input"_str, "get input"_str, "set input"_str);
    input("$_"_str, "get $_"_str, "set $_"_str);
    accessor(constructor, text("lastMatch"_str), NativeFunction::RegExpLastMatchGet,
             "get lastMatch"_str);
    accessor(constructor, text("$&"_str), NativeFunction::RegExpLastMatchGet, "get $&"_str);
    accessor(constructor, text("lastParen"_str), NativeFunction::RegExpLastParenGet,
             "get lastParen"_str);
    accessor(constructor, text("$+"_str), NativeFunction::RegExpLastParenGet, "get $+"_str);
    accessor(constructor, text("leftContext"_str), NativeFunction::RegExpLeftContextGet,
             "get leftContext"_str);
    accessor(constructor, text("$`"_str), NativeFunction::RegExpLeftContextGet, "get $`"_str);
    accessor(constructor, text("rightContext"_str), NativeFunction::RegExpRightContextGet,
             "get rightContext"_str);
    accessor(constructor, text("$'"_str), NativeFunction::RegExpRightContextGet, "get $'"_str);
    accessor(constructor, text("$1"_str), NativeFunction::RegExpCapture1Get, "get $1"_str);
    accessor(constructor, text("$2"_str), NativeFunction::RegExpCapture2Get, "get $2"_str);
    accessor(constructor, text("$3"_str), NativeFunction::RegExpCapture3Get, "get $3"_str);
    accessor(constructor, text("$4"_str), NativeFunction::RegExpCapture4Get, "get $4"_str);
    accessor(constructor, text("$5"_str), NativeFunction::RegExpCapture5Get, "get $5"_str);
    accessor(constructor, text("$6"_str), NativeFunction::RegExpCapture6Get, "get $6"_str);
    accessor(constructor, text("$7"_str), NativeFunction::RegExpCapture7Get, "get $7"_str);
    accessor(constructor, text("$8"_str), NativeFunction::RegExpCapture8Get, "get $8"_str);
    accessor(constructor, text("$9"_str), NativeFunction::RegExpCapture9Get, "get $9"_str);
    accessor(constructor, context.symbols().well_known(WellKnownSymbol::Species),
             NativeFunction::RegExpSpeciesGet, "get [Symbol.species]"_str);
    accessor(prototype, text("source"_str), NativeFunction::RegExpSourceGet, "get source"_str);
    accessor(prototype, text("flags"_str), NativeFunction::RegExpFlagsGet, "get flags"_str);
    accessor(prototype, text("hasIndices"_str), NativeFunction::RegExpHasIndicesGet,
             "get hasIndices"_str);
    accessor(prototype, text("global"_str), NativeFunction::RegExpGlobalGet, "get global"_str);
    accessor(prototype, text("ignoreCase"_str), NativeFunction::RegExpIgnoreCaseGet,
             "get ignoreCase"_str);
    accessor(prototype, text("multiline"_str), NativeFunction::RegExpMultilineGet,
             "get multiline"_str);
    accessor(prototype, text("dotAll"_str), NativeFunction::RegExpDotAllGet, "get dotAll"_str);
    accessor(prototype, text("unicode"_str), NativeFunction::RegExpUnicodeGet, "get unicode"_str);
    accessor(prototype, text("unicodeSets"_str), NativeFunction::RegExpUnicodeSetsGet,
             "get unicodeSets"_str);
    accessor(prototype, text("sticky"_str), NativeFunction::RegExpStickyGet, "get sticky"_str);
}
} // namespace vecjs::builtins::regexp
