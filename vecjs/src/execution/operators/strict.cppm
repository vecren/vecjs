export module vecjs:execution.operators.strict;
import :core.value.core;
import :parse.token;

export namespace vecjs::operators {
inline auto is_strict_comparison(Punctuator op) -> bool {
    return op == Punctuator::StrictEqual || op == Punctuator::StrictNotEqual;
}

inline auto strict_comparison(Punctuator op, const Value &left, const Value &right) -> bool {
    return strict_equal(left, right) == (op == Punctuator::StrictEqual);
}
} // namespace vecjs::operators
