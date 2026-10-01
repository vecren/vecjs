export module vecjs:core.regexp.flags;
export import :core.value.string;
import rstd;
using namespace rstd::prelude;

export namespace vecjs::regexp {
enum class FlagError { Invalid, Duplicate, UnicodeConflict };

class Flags {
    JsString original_;
    unsigned bits_{};
    Flags(JsString original, unsigned bits) : original_(rstd::move(original)), bits_(bits) {}

  public:
    static auto parse(const JsString &input) -> Result<Flags, FlagError>;
    auto original() const -> const JsString & { return original_; }
    auto contains(unsigned code_unit) const -> bool {
        const char ordered[] = "dgimsuvy";
        for (unsigned index = 0; index < 8; ++index)
            if (code_unit == static_cast<unsigned>(ordered[index]))
                return (bits_ & (1u << index)) != 0;
        return false;
    }
    auto unicode_mode() const -> bool { return contains('u') || contains('v'); }
};

auto Flags::parse(const JsString &input) -> Result<Flags, FlagError> {
    const char ordered[] = "dgimsuvy";
    unsigned bits = 0;
    for (auto unit : input.units()) {
        unsigned index = 0;
        while (index < 8 && unit.to_primitive() != static_cast<unsigned>(ordered[index]))
            ++index;
        if (index == 8)
            return Err(FlagError::Invalid);
        if (bits & (1u << index))
            return Err(FlagError::Duplicate);
        bits |= 1u << index;
    }
    if ((bits & (1u << 5)) && (bits & (1u << 6)))
        return Err(FlagError::UnicodeConflict);
    return Ok(Flags(input, bits));
}
auto parse_flags(const JsString &input) -> Result<Flags, FlagError> { return Flags::parse(input); }

struct CodePoint {
    u32 value;
    usize begin;
    usize end;
};
auto decode_code_points(const JsString &source, const Flags &flags) -> Vec<CodePoint> {
    Vec<CodePoint> result;
    auto units = source.units();
    for (usize index{}; index < units.len(); ++index) {
        auto begin = index;
        unsigned cp = units[index].to_primitive();
        if (flags.unicode_mode() && cp >= 0xd800 && cp <= 0xdbff &&
            index + usize(1) < units.len()) {
            unsigned trail = units[index + usize(1)].to_primitive();
            if (trail >= 0xdc00 && trail <= 0xdfff) {
                cp = 0x10000 + ((cp - 0xd800) << 10) + trail - 0xdc00;
                ++index;
            }
        }
        result.push(CodePoint{u32(cp), begin, index + usize(1)});
    }
    return result;
}
} // namespace vecjs::regexp
