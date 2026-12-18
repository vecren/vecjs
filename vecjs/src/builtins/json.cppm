module;
#include <rstd/macro.hpp>

export module vecjs:builtins.json;
import :builtins.common;
import :core.value.number;
import rstd;
import rstd.json;
import :parse.json;
using namespace rstd::prelude;
using namespace rstd::literals;

export namespace vecjs::builtins::json_stringify {
struct Serialized {
    Option<JsString> value;
    Option<Completion> abrupt;

    static auto output(JsString value) -> Serialized { return {Some(rstd::move(value)), None()}; }
    static auto missing() -> Serialized { return {}; }
    static auto failure(Completion value) -> Serialized {
        return {None(), Some(rstd::move(value))};
    }
};
struct State {
    Option<Root> replacer;
    Option<Vec<JsString>> property_list;
    JsString gap;
    JsString indent;
    Vec<Root> stack;
};

inline auto quote(const JsString &value) -> JsString {
    return JsString::from_units(rstd::json::quote_string(value.units()));
}

template <class Context>
auto property(Context &context, State &state, const JsString &key, Value holder, Span span,
              unsigned depth) -> Result<Serialized, Diagnostic>;

template <class Context>
auto container(Context &context, State &state, Value value, bool array, Span span, unsigned depth)
    -> Result<Serialized, Diagnostic> {
    if (depth > 1024)
        return Err(
            Diagnostic{DiagnosticKind::ResourceLimit, span, "JSON nesting limit exceeded"_str});
    for (const auto &entry : state.stack)
        if (entry.value().as_Object().id == value.as_Object().id)
            return Ok(Serialized::failure(context.type_error("cyclic JSON value"_str)));
    state.stack.push(context.heap().root(value).unwrap());
    auto previous_indent = state.indent;
    state.indent = state.indent.concat(state.gap);
    Vec<JsString> partial;
    if (array) {
        auto length = rstd_try(coercion::length_of_array_like(context, value, span));
        if (length.abrupt())
            return Ok(Serialized::failure(rstd::move(length)));
        for (double index = 0; index < length.value()->as_Number().value; ++index) {
            rstd_try(context.tick(span));
            auto item =
                rstd_try(property(context, state, number::to_string(index), value, span, depth));
            if (item.abrupt.is_some())
                return Ok(rstd::move(item));
            partial.push(item.value.is_some() ? rstd::move(*item.value) : text("null"_str));
        }
    } else {
        Vec<JsString> keys;
        if (state.property_list.is_some()) {
            for (const auto &key : *state.property_list)
                keys.push(JsString(key));
        } else {
            auto own = rstd_try(context.own_keys(value, span));
            if (own.is_Abrupt())
                return Ok(Serialized::failure(rstd::move(own.as_Abrupt().value)));
            for (const auto &key : own.as_Keys().values) {
                if (!key.is_string())
                    continue;
                auto descriptor = rstd_try(context.own_property(value, key, span));
                if (descriptor.is_Abrupt())
                    return Ok(Serialized::failure(rstd::move(descriptor.as_Abrupt().value)));
                if (descriptor.as_Property().value.is_some() &&
                    descriptor.as_Property().value->enumerable)
                    keys.push(JsString(key.string()));
            }
        }
        for (const auto &key : keys) {
            rstd_try(context.tick(span));
            auto item = rstd_try(property(context, state, key, value, span, depth));
            if (item.abrupt.is_some())
                return Ok(rstd::move(item));
            if (item.value.is_none())
                continue;
            auto member = quote(key).concat(text(":"_str));
            if (!state.gap.empty())
                member = member.concat(text(" "_str));
            partial.push(member.concat(*item.value));
        }
    }
    auto result = text(array ? "["_str : "{"_str);
    if (!partial.is_empty()) {
        if (!state.gap.empty())
            result = result.concat(text("\n"_str)).concat(state.indent);
        for (usize index; index < partial.len(); ++index) {
            if (index != usize()) {
                result = result.concat(text(","_str));
                if (!state.gap.empty())
                    result = result.concat(text("\n"_str)).concat(state.indent);
            }
            result = result.concat(partial[index]);
        }
        if (!state.gap.empty())
            result = result.concat(text("\n"_str)).concat(previous_indent);
    }
    result = result.concat(text(array ? "]"_str : "}"_str));
    (void)state.stack.pop();
    state.indent = previous_indent;
    return Ok(Serialized::output(rstd::move(result)));
}

template <class Context>
auto property(Context &context, State &state, const JsString &key, Value holder, Span span,
              unsigned depth) -> Result<Serialized, Diagnostic> {
    rstd_try(context.tick(span));
    auto &heap = context.heap();
    auto owner = heap.root(holder).unwrap();
    auto read = rstd_try(context.get(owner.value(), key, span));
    if (read.abrupt())
        return Ok(Serialized::failure(rstd::move(read)));
    auto value = heap.root(*read.value()).unwrap();
    if (value.value().is_Object() || value.value().is_BigInt()) {
        auto method = rstd_try(context.get(value.value(), text("toJSON"_str), span));
        if (method.abrupt())
            return Ok(Serialized::failure(rstd::move(method)));
        auto to_json = heap.root(*method.value()).unwrap();
        if (context.is_callable(to_json.value())) {
            Vec<Value> arguments;
            arguments.push(Value::String(key));
            auto called =
                rstd_try(context.call(to_json.value(), value.value(), arguments.as_slice(), span));
            if (called.abrupt())
                return Ok(Serialized::failure(rstd::move(called)));
            value = heap.root(*called.value()).unwrap();
        }
    }
    if (state.replacer.is_some()) {
        Vec<Value> arguments;
        arguments.push(Value::String(key));
        arguments.push(Value(value.value()));
        auto replaced = rstd_try(
            context.call(state.replacer->value(), owner.value(), arguments.as_slice(), span));
        if (replaced.abrupt())
            return Ok(Serialized::failure(rstd::move(replaced)));
        value = heap.root(*replaced.value()).unwrap();
    }
    if (value.value().is_Object()) {
        auto boxed = heap.primitive_value(value.value().as_Object().id).unwrap();
        if (boxed.is_some()) {
            if (boxed->is_Number()) {
                auto converted = rstd_try(coercion::to_number(context, value.value(), span));
                if (converted.abrupt())
                    return Ok(Serialized::failure(rstd::move(converted)));
                value = heap.root(*converted.value()).unwrap();
            } else if (boxed->is_String()) {
                auto converted = rstd_try(coercion::to_string(context, value.value(), span));
                if (converted.abrupt())
                    return Ok(Serialized::failure(rstd::move(converted)));
                value = heap.root(*converted.value()).unwrap();
            } else if (boxed->is_Boolean() || boxed->is_BigInt()) {
                value = heap.root(*boxed).unwrap();
            }
        }
    }
    if (value.value().is_Null())
        return Ok(Serialized::output(text("null"_str)));
    if (value.value().is_Boolean())
        return Ok(
            Serialized::output(text(value.value().as_Boolean().value ? "true"_str : "false"_str)));
    if (value.value().is_String())
        return Ok(Serialized::output(quote(value.value().as_String().value)));
    if (value.value().is_Number()) {
        double number_value = value.value().as_Number().value;
        return Ok(Serialized::output(f64(number_value).is_finite() ? number::to_string(number_value)
                                                                   : text("null"_str)));
    }
    if (value.value().is_BigInt())
        return Ok(Serialized::failure(context.type_error("cannot serialize BigInt"_str)));
    if (heap.is_raw_json(value.value())) {
        auto raw = rstd_try(context.get(value.value(), text("rawJSON"_str), span));
        if (raw.abrupt())
            return Ok(Serialized::failure(rstd::move(raw)));
        return Ok(Serialized::output(raw.value()->as_String().value));
    }
    if (value.value().is_Object() && !context.is_callable(value.value())) {
        auto is_array = rstd_try(context.is_array(value.value(), span));
        if (is_array.abrupt())
            return Ok(Serialized::failure(rstd::move(is_array)));
        return container(context, state, value.value(), is_array.value()->as_Boolean().value, span,
                         depth + 1);
    }
    return Ok(Serialized::missing());
}

template <class Context>
auto invoke(Context &context, slice<Value> args, Span span) -> Result<Completion, Diagnostic> {
    auto &heap = context.heap();
    auto input = heap.root(argument(args, 0)).unwrap();
    auto replacer = heap.root(argument(args, 1)).unwrap();
    auto space = heap.root(argument(args, 2)).unwrap();
    State state;
    if (replacer.value().is_Object()) {
        if (context.is_callable(replacer.value())) {
            state.replacer = Some(heap.root(replacer.value()).unwrap());
        } else {
            auto array = rstd_try(context.is_array(replacer.value(), span));
            if (array.abrupt())
                return Ok(rstd::move(array));
            if (array.value()->as_Boolean().value) {
                Vec<JsString> keys;
                auto length =
                    rstd_try(coercion::length_of_array_like(context, replacer.value(), span));
                if (length.abrupt())
                    return Ok(rstd::move(length));
                for (double index = 0; index < length.value()->as_Number().value; ++index) {
                    rstd_try(context.tick(span));
                    auto read =
                        rstd_try(context.get(replacer.value(), number::to_string(index), span));
                    if (read.abrupt())
                        return Ok(rstd::move(read));
                    auto item = heap.root(*read.value()).unwrap();
                    Option<JsString> key;
                    if (item.value().is_String())
                        key = Some(JsString(item.value().as_String().value));
                    else if (item.value().is_Number())
                        key = Some(number::to_string(item.value().as_Number().value));
                    else if (item.value().is_Object()) {
                        auto boxed = heap.primitive_value(item.value().as_Object().id).unwrap();
                        if (boxed.is_some() && (boxed->is_String() || boxed->is_Number())) {
                            auto converted =
                                rstd_try(coercion::to_string(context, item.value(), span));
                            if (converted.abrupt())
                                return Ok(rstd::move(converted));
                            key = Some(JsString(converted.value()->as_String().value));
                        }
                    }
                    if (key.is_none())
                        continue;
                    bool duplicate = false;
                    for (const auto &existing : keys)
                        if (existing == *key) {
                            duplicate = true;
                            break;
                        }
                    if (!duplicate)
                        keys.push(rstd::move(*key));
                }
                state.property_list = Some(rstd::move(keys));
            }
        }
    }
    if (space.value().is_Object()) {
        auto boxed = heap.primitive_value(space.value().as_Object().id).unwrap();
        if (boxed.is_some()) {
            if (boxed->is_Number()) {
                auto converted = rstd_try(coercion::to_number(context, space.value(), span));
                if (converted.abrupt())
                    return Ok(rstd::move(converted));
                space = heap.root(*converted.value()).unwrap();
            } else if (boxed->is_String()) {
                auto converted = rstd_try(coercion::to_string(context, space.value(), span));
                if (converted.abrupt())
                    return Ok(rstd::move(converted));
                space = heap.root(*converted.value()).unwrap();
            }
        }
    }
    if (space.value().is_Number()) {
        double count = number::to_integer(space.value().as_Number().value);
        if (count > 10)
            count = 10;
        Vec<u16> units;
        for (unsigned i = 0; i < static_cast<unsigned>(count > 0 ? count : 0); ++i)
            units.push(u16(' '));
        state.gap = JsString::from_units(rstd::move(units));
    } else if (space.value().is_String()) {
        const auto &value = space.value().as_String().value;
        state.gap =
            value.substring(usize(), value.length() <= usize(10) ? value.length() : usize(10));
    }
    auto wrapper = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    data(heap, wrapper.value().as_Object().id, ""_str, input.value(), true);
    auto result = rstd_try(property(context, state, text(""_str), wrapper.value(), span, 0));
    if (result.abrupt.is_some())
        return Ok(rstd::move(*result.abrupt));
    return normal(result.value.is_some() ? Value::String(*result.value) : Value{});
}
} // namespace vecjs::builtins::json_stringify
export namespace vecjs::builtins::json {
inline auto handles(NativeFunction function) -> bool {
    return function >= NativeFunction::JsonParse && function <= NativeFunction::JsonIsRaw;
}

struct Snapshot {
    const vecjs::json::Document &document;
    Vec<Value> values;
    template <class Visit, class Env> void trace(Visit &visit, Env &) const {
        for (const auto &value : values)
            visit(value);
    }
};

template <class Context>
auto realize(Context &context, const vecjs::json::Document &document, usize index, Span span,
             Snapshot *snapshot = nullptr) -> Result<Root, Diagnostic> {
    rstd_try(context.tick(span));
    auto &heap = context.heap();
    const auto &node = document.node(index);
    switch (node.kind) {
    case vecjs::json::Kind::Null:
        return Ok(heap.root(Value::Null()).unwrap());
    case vecjs::json::Kind::Boolean:
        return Ok(heap.root(Value::Boolean(node.boolean)).unwrap());
    case vecjs::json::Kind::Number:
        return Ok(heap.root(Value::Number(node.number)).unwrap());
    case vecjs::json::Kind::String:
        return Ok(heap.root(Value::String(node.string)).unwrap());
    case vecjs::json::Kind::Array: {
        auto result =
            heap.make_array(static_cast<rstd::uint32_t>(node.elements.len().to_primitive()),
                            Some(context.intrinsics().array_prototype))
                .unwrap();
        auto id = result.value().as_Object().id;
        for (usize i; i < node.elements.len(); ++i) {
            auto value = rstd_try(realize(context, document, node.elements[i], span, snapshot));
            if (snapshot)
                snapshot->values[node.elements[i]] = value.value();
            (void)heap
                .define_data_property(id, {number::to_string(static_cast<double>(i.to_primitive())),
                                           value.value(), true, true, true})
                .unwrap();
        }
        return Ok(rstd::move(result));
    }
    case vecjs::json::Kind::Object: {
        auto result = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
        auto id = result.value().as_Object().id;
        for (const auto &member : node.members) {
            auto value = rstd_try(realize(context, document, member.value, span, snapshot));
            if (snapshot)
                snapshot->values[member.value] = value.value();
            (void)heap.define_data_property(id, {member.name, value.value(), true, true, true})
                .unwrap();
        }
        return Ok(rstd::move(result));
    }
    }
    rstd::unreachable();
}

template <class Context>
auto internalize(Context &context, Value holder, const JsString &name, Value reviver, Span span,
                 unsigned depth, const Snapshot &snapshot, Option<usize> index)
    -> Result<Completion, Diagnostic> {
    rstd_try(context.tick(span));
    if (depth > 1024)
        return Err(
            Diagnostic{DiagnosticKind::ResourceLimit, span, "JSON reviver depth exceeded"_str});
    auto &heap = context.heap();
    auto owner = heap.root(holder).unwrap();
    auto current = rstd_try(context.get(owner.value(), name, span));
    if (current.abrupt())
        return Ok(rstd::move(current));
    auto val = heap.root(*current.value()).unwrap();
    if (index && !same_value(val.value(), snapshot.values[*index]))
        index = None();
    if (val.value().is_Object()) {
        auto *original = index ? &snapshot.document.node(*index) : nullptr;
        auto array = rstd_try(context.is_array(val.value(), span));
        if (array.abrupt())
            return Ok(rstd::move(array));
        auto replace = [&](const JsString &key,
                           Option<usize> child) -> Result<Completion, Diagnostic> {
            auto new_element = rstd_try(
                internalize(context, val.value(), key, reviver, span, depth + 1, snapshot, child));
            if (new_element.abrupt())
                return Ok(rstd::move(new_element));
            if (new_element.value()->is_Undefined()) {
                auto deleted = rstd_try(context.delete_property(val.value(), key, span));
                if (deleted.abrupt())
                    return Ok(rstd::move(deleted));
            } else {
                auto retained = heap.root(*new_element.value()).unwrap();
                PropertyDescriptor descriptor;
                descriptor.value = Some(Value(retained.value()));
                descriptor.writable = Some(true);
                descriptor.enumerable = Some(true);
                descriptor.configurable = Some(true);
                auto defined =
                    rstd_try(context.define(val.value().as_Object().id, key, descriptor, span));
                if (defined.abrupt())
                    return Ok(rstd::move(defined));
            }
            return normal(Value{});
        };
        if (array.value()->as_Boolean().value) {
            auto length = rstd_try(coercion::length_of_array_like(context, val.value(), span));
            if (length.abrupt())
                return Ok(rstd::move(length));
            for (double i = 0; i < length.value()->as_Number().value; ++i) {
                rstd_try(context.tick(span));
                Option<usize> child;
                if (original && i < double(original->elements.len().to_primitive()))
                    child = Some(usize(original->elements[usize(i)]));
                auto replaced = rstd_try(replace(number::to_string(i), child));
                if (replaced.abrupt())
                    return Ok(rstd::move(replaced));
            }
        } else {
            auto own = rstd_try(context.own_keys(val.value(), span));
            if (own.is_Abrupt())
                return Ok(rstd::move(own.as_Abrupt().value));
            Vec<JsString> keys;
            for (const auto &key : own.as_Keys().values) {
                if (!key.is_string())
                    continue;
                auto property = rstd_try(context.own_property(val.value(), key, span));
                if (property.is_Abrupt())
                    return Ok(rstd::move(property.as_Abrupt().value));
                if (property.as_Property().value.is_some() &&
                    property.as_Property().value->enumerable)
                    keys.push(JsString(key.string()));
            }
            rstd::collections::HashMap<PropertyKey, usize> members;
            if (original)
                for (const auto &member : original->members)
                    (void)members.insert(PropertyKey(member.name), member.value);
            for (const auto &key : keys) {
                auto original_key = members.get(PropertyKey(key));
                auto child = original_key ? Some(usize(**original_key)) : None<usize>();
                auto replaced = rstd_try(replace(key, child));
                if (replaced.abrupt())
                    return Ok(rstd::move(replaced));
            }
        }
    }
    auto info = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    if (index) {
        auto source = snapshot.document.source(*index);
        if (source)
            data(heap, info.value().as_Object().id, "source"_str, Value::String(*source), true);
    }
    Vec<Value> arguments;
    arguments.push(Value::String(name));
    arguments.push(Value(val.value()));
    arguments.push(info.value());
    return context.call(reviver, owner.value(), arguments.as_slice(), span);
}

template <class Context>
auto invoke(Context &context, NativeFunction function, slice<Value> args, Span span)
    -> Result<Completion, Diagnostic> {
    if (function == NativeFunction::JsonStringify)
        return json_stringify::invoke(context, args, span);
    auto input = context.heap().root(argument(args, 0)).unwrap();
    if (function == NativeFunction::JsonIsRaw)
        return normal(Value::Boolean(context.heap().is_raw_json(input.value())));
    auto retained_reviver = context.heap().root(argument(args, 1)).unwrap();
    auto text_value = rstd_try(coercion::to_string(context, input.value(), span));
    if (text_value.abrupt())
        return Ok(rstd::move(text_value));
    using Mode = vecjs::json::ParseMode;
    auto mode = function == NativeFunction::JsonRaw             ? Mode::Raw
                : context.is_callable(retained_reviver.value()) ? Mode::WithSource
                                                                : Mode::Value;
    const auto &source = text_value.value()->as_String().value;
    auto parsed = vecjs::json::parse_text(source, context.run_options().max_json_nodes, mode);
    if (parsed.is_err()) {
        if (parsed.unwrap_err().kind == vecjs::json::ErrorKind::Limit)
            return Err(
                Diagnostic{DiagnosticKind::ResourceLimit, span, "JSON text limit exceeded"_str});
        return Ok(context.syntax_error("invalid JSON text"_str));
    }
    if (mode == Mode::Raw)
        return normal(context.heap().make_raw_json(source).unwrap().value());
    auto document = parsed.unwrap();
    if (mode == Mode::Value) {
        auto unfiltered = rstd_try(realize(context, document, document.root(), span));
        return normal(unfiltered.value());
    }
    Snapshot snapshot{document, {}};
    snapshot.values.resize(document.count(), Value{});
    auto active = context.heap().retain_active(snapshot);
    auto unfiltered = rstd_try(realize(context, document, document.root(), span, &snapshot));
    snapshot.values[document.root()] = unfiltered.value();
    auto root = context.heap().make_object(Some(context.intrinsics().object_prototype)).unwrap();
    data(context.heap(), root.value().as_Object().id, ""_str, unfiltered.value(), true);
    return internalize(context, root.value(), text(""_str), retained_reviver.value(), span, 0,
                       snapshot, Some(document.root()));
}

template <class Context> void initialize(Context &context, ObjectId global) {
    auto &heap = context.heap();
    auto object = heap.make_object(Some(context.intrinsics().object_prototype)).unwrap();
    method(context, object.value().as_Object().id, NativeFunction::JsonParse, "parse"_str, 2);
    method(context, object.value().as_Object().id, NativeFunction::JsonRaw, "rawJSON"_str, 1);
    method(context, object.value().as_Object().id, NativeFunction::JsonIsRaw, "isRawJSON"_str, 1);
    method(context, object.value().as_Object().id, NativeFunction::JsonStringify, "stringify"_str,
           3);
    (void)heap
        .define_data_property(object.value().as_Object().id,
                              {context.symbols().well_known(WellKnownSymbol::ToStringTag),
                               Value::String(text("JSON"_str)), false, false, true})
        .unwrap();
    data(heap, global, "JSON"_str, object.value());
}
} // namespace vecjs::builtins::json
