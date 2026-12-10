export module vecjs:execution.operators.string;
import :core.value.core;
import :parse.token;

export namespace vecjs::operators {
inline auto try_string_add(Punctuator op, Value &left, const Value &right) -> bool {
    if (op != Punctuator::Plus || !left.is_String() || !right.is_String())
        return false;
    left.as_String().value.append(right.as_String().value);
    return true;
}
} // namespace vecjs::operators
