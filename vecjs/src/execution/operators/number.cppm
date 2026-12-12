export module vecjs:execution.operators.number;
import :core.value.core;
import :core.value.number;
import :parse.token;
import rstd;

export namespace vecjs::operators {
inline auto update_number(double value, bool increment) -> double {
    return value + (increment ? 1 : -1);
}

inline auto compare_numbers(Punctuator op, double left, double right) -> bool {
    switch (op) {
    case Punctuator::Equal:
    case Punctuator::StrictEqual:
        return left == right;
    case Punctuator::NotEqual:
    case Punctuator::StrictNotEqual:
        return left != right;
    case Punctuator::Less:
        return left < right;
    case Punctuator::Greater:
        return left > right;
    case Punctuator::LessEqual:
        return left <= right;
    case Punctuator::GreaterEqual:
        return left >= right;
    default:
        rstd::panic("invalid number comparison");
    }
}

inline auto assignment_operation(Punctuator op) -> Punctuator {
    switch (op) {
    case Punctuator::PlusAssign:
        return Punctuator::Plus;
    case Punctuator::MinusAssign:
        return Punctuator::Minus;
    case Punctuator::StarAssign:
        return Punctuator::Star;
    case Punctuator::SlashAssign:
        return Punctuator::Slash;
    case Punctuator::PercentAssign:
        return Punctuator::Percent;
    case Punctuator::PowerAssign:
        return Punctuator::Power;
    case Punctuator::LeftShiftAssign:
        return Punctuator::LeftShift;
    case Punctuator::RightShiftAssign:
        return Punctuator::RightShift;
    case Punctuator::UnsignedRightShiftAssign:
        return Punctuator::UnsignedRightShift;
    case Punctuator::BitAndAssign:
        return Punctuator::BitAnd;
    case Punctuator::BitOrAssign:
        return Punctuator::BitOr;
    case Punctuator::BitXorAssign:
        return Punctuator::BitXor;
    default:
        rstd::panic("invalid compound assignment");
    }
}

inline void apply_bitwise(Punctuator op, double &value, rstd::uint32_t y) {
    const auto x = number::to_uint32(value);
    auto shift = y & 31;
    rstd::uint32_t bits;
    switch (op) {
    case Punctuator::BitAnd:
        bits = x & y;
        break;
    case Punctuator::BitOr:
        bits = x | y;
        break;
    case Punctuator::BitXor:
        bits = x ^ y;
        break;
    case Punctuator::LeftShift:
        bits = x << shift;
        break;
    case Punctuator::RightShift:
        value = number::int32_from_bits(x) >> shift;
        return;
    case Punctuator::UnsignedRightShift:
        value = x >> shift;
        return;
    default:
        rstd::panic("invalid binary expression");
    }
    value = number::int32_from_bits(bits);
}

inline void apply_number_binary(Punctuator op, Value &left, double right) {
    auto &value = left.as_Number().value;
    switch (op) {
    case Punctuator::Plus:
        value += right;
        return;
    case Punctuator::Minus:
        value -= right;
        return;
    case Punctuator::Star:
        value *= right;
        return;
    case Punctuator::Slash:
        value /= right;
        return;
    case Punctuator::Percent:
        value = number::remainder(value, right);
        return;
    case Punctuator::Power:
        value = number::exponentiate(value, right);
        return;
    case Punctuator::Equal:
    case Punctuator::StrictEqual:
    case Punctuator::NotEqual:
    case Punctuator::StrictNotEqual:
    case Punctuator::Less:
    case Punctuator::Greater:
    case Punctuator::LessEqual:
    case Punctuator::GreaterEqual:
        left.replace_Boolean(compare_numbers(op, value, right));
        return;
    default:
        break;
    }
    apply_bitwise(op, value, number::to_uint32(right));
}
} // namespace vecjs::operators
