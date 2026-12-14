export module vecjs:core.unicode.normalization;
import liunicode;
using namespace rstd::prelude;
export namespace vecjs::normalization {
auto normalize(slice<unsigned> points, bool compatibility, bool composed) -> Vec<unsigned> {
    using N = liunicode::Normalization;
    return liunicode::normalize(points, compatibility ? (composed ? N::NFKC : N::NFKD)
                                                      : (composed ? N::NFC : N::NFD))
        .unwrap();
}
} // namespace vecjs::normalization
