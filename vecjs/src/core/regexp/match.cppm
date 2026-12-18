module;
#include <rstd/macro.hpp>

export module vecjs:core.regexp.match;
export import :parse.regexp;
export import :parse.source;
import :core.unicode.query;
import rstd;
using rstd::ascii::is_alnum;
using rstd::ascii::is_digit;
using namespace rstd::prelude;

export namespace vecjs::regexp {
enum class MatchError { Unsupported, Limit };
struct Match {
    Span full;
    Vec<Option<Span>> captures;
};
} // namespace vecjs::regexp

namespace vecjs::regexp {
enum class TaskKind { Node, Repeat, CaptureEnd };
struct Task {
    TaskKind kind;
    usize node;
    unsigned count{};
    usize previous_position{};
    usize capture_begin{};
};
struct Thread {
    usize position;
    Vec<Option<Span>> captures;
    Vec<Task> pending;
    auto clone() const -> Thread {
        Thread copied{position, {}, {}};
        for (const auto &capture : captures)
            copied.captures.push(Option<Span>(capture));
        for (const auto &task : pending)
            copied.pending.push(Task(task));
        return copied;
    }
};

class Matcher {
    const Program &program_;
    Vec<CodePoint> input_;
    usize length_;
    rstd::uint64_t steps_{};
    rstd::uint64_t limit_;
    usize max_states_;

    auto offset(usize position) const -> usize {
        return position == input_.len() ? length_ : input_[position].begin;
    }
    auto position_for_offset(usize value) const -> usize {
        for (usize position{}; position <= input_.len(); ++position)
            if (offset(position) == value)
                return position;
        return input_.len() + usize(1);
    }
    auto canonicalize(unsigned cp, const MatchFlags &flags) const -> unsigned {
        if (!flags.ignore_case)
            return cp;
        if (program_.flags().unicode_mode())
            return unicode::simple_case_fold(cp);
        unsigned upper = unicode::uppercase_single_unit(cp);
        return cp >= 128 && upper < 128 ? cp : upper;
    }
    auto same_character(unsigned left, unsigned right, const MatchFlags &flags) const -> bool {
        return canonicalize(left, flags) == canonicalize(right, flags);
    }
    auto consume_capture(Thread &thread, const Option<Span> &capture, bool backwards,
                         const MatchFlags &flags) const -> bool {
        if (capture.is_none())
            return true;
        auto begin = position_for_offset(capture->begin);
        auto end = position_for_offset(capture->end);
        if (begin > end || end > input_.len())
            return false;
        auto length = end - begin;
        if (backwards ? length > thread.position : length > input_.len() - thread.position)
            return false;
        auto position = backwards ? thread.position - length : thread.position;
        for (usize index{}; index < length; ++index)
            if (!same_character(input_[begin + index].value.to_primitive(),
                                input_[position + index].value.to_primitive(), flags))
                return false;
        thread.position = backwards ? position : position + length;
        return true;
    }
    static auto ascii_word(unsigned cp) -> bool {
        return cp == '_' || rstd::try_from<u8>(cp).ok().is_some_and(is_alnum);
    }
    auto word_character(unsigned cp, const MatchFlags &flags) const -> bool {
        return ascii_word(cp) || (program_.flags().unicode_mode() && flags.ignore_case &&
                                  ascii_word(canonicalize(cp, flags)));
    }
    auto word_at(usize position, const MatchFlags &flags) const -> bool {
        return position < input_.len() &&
               word_character(input_[position].value.to_primitive(), flags);
    }
    auto class_atom_matches(const ClassAtom &atom, unsigned cp, const MatchFlags &flags) const
        -> bool {
        bool digit = rstd::try_from<u8>(cp).ok().is_some_and(is_digit);
        bool word = word_character(cp, flags);
        bool space = whitespace(cp) || line_terminator(cp);
        switch (atom.kind) {
        case ClassAtomKind::Range:
            if (atom.begin.to_primitive() <= cp && cp <= atom.end.to_primitive())
                return true;
            if (!flags.ignore_case)
                return false;
            for (unsigned candidate = atom.begin.to_primitive();
                 candidate <= atom.end.to_primitive(); ++candidate)
                if (same_character(candidate, cp, flags))
                    return true;
            return false;
        case ClassAtomKind::Digit:
            return digit;
        case ClassAtomKind::NotDigit:
            return !digit;
        case ClassAtomKind::Word:
            return word;
        case ClassAtomKind::NotWord:
            return !word;
        case ClassAtomKind::Space:
            return space;
        case ClassAtomKind::NotSpace:
            return !space;
        case ClassAtomKind::Property:
            return flags.ignore_case
                       ? unicode::regexp_property_contains_folded(atom.property, cp, false)
                       : unicode::regexp_property_contains(atom.property, cp);
        case ClassAtomKind::NotProperty:
            if (!flags.ignore_case)
                return !unicode::regexp_property_contains(atom.property, cp);
            return program_.flags().contains('v')
                       ? !unicode::regexp_property_contains_folded(atom.property, cp, false)
                       : unicode::regexp_property_contains_folded(atom.property, cp, true);
        case ClassAtomKind::StringProperty:
            return false;
        }
        rstd::unreachable();
    }
    auto class_atom_matches_v(const ClassAtom &atom, unsigned cp, const MatchFlags &flags) const
        -> bool {
        bool canonical = unicode::simple_case_fold(cp) == cp;
        switch (atom.kind) {
        case ClassAtomKind::Property:
            return atom.property.fold_in_v
                       ? canonical &&
                             unicode::regexp_property_contains_folded(atom.property, cp, false)
                       : unicode::regexp_property_contains(atom.property, cp);
        case ClassAtomKind::NotProperty:
            return canonical &&
                   !(atom.property.fold_in_v
                         ? unicode::regexp_property_contains_folded(atom.property, cp, false)
                         : unicode::regexp_property_contains(atom.property, cp));
        case ClassAtomKind::StringProperty:
            return false;
        case ClassAtomKind::NotDigit:
        case ClassAtomKind::NotWord:
        case ClassAtomKind::NotSpace:
            return canonical && class_atom_matches(atom, cp, flags);
        default:
            return canonical && class_atom_matches(atom, cp, flags);
        }
    }
    auto class_set_matches(usize node_index, usize start, usize length, unsigned depth,
                           const MatchFlags &flags, Option<unsigned> candidate = None<unsigned>())
        -> Result<bool, MatchError> {
        rstd_try(tick());
        if (depth > 256)
            return Err(MatchError::Limit);
        if (candidate.is_none() && length == usize(1) && program_.flags().contains('v') &&
            flags.ignore_case) {
            unsigned cp = input_[start].value.to_primitive();
            for (unsigned index = 0;; ++index) {
                auto folded = unicode::regexp_fold_candidate(cp, index);
                if (folded.is_none())
                    break;
                if (rstd_try(class_set_matches(node_index, start, length, depth + 1, flags,
                                               Some(*folded))))
                    return Ok(true);
            }
            return Ok(false);
        }
        const auto &set = program_.class_set(node_index);
        switch (set.kind) {
        case ClassSetKind::Empty:
            return Ok(false);
        case ClassSetKind::Atom:
            if (set.atom.kind == ClassAtomKind::StringProperty) {
                if (candidate.is_some() && unicode::simple_case_fold(*candidate) != *candidate)
                    return Ok(false);
                Vec<u32> codepoints;
                for (usize index{}; index < length; ++index)
                    codepoints.push(u32(candidate.is_some()
                                            ? *candidate
                                            : input_[start + index].value.to_primitive()));
                return Ok(unicode::regexp_string_property_contains(
                    set.atom.property, codepoints.as_slice(), flags.ignore_case));
            }
            if (candidate.is_some())
                return Ok(class_atom_matches_v(set.atom, *candidate, flags));
            return Ok(length == usize(1) &&
                      class_atom_matches(set.atom, input_[start].value.to_primitive(), flags));
        case ClassSetKind::String:
            if (length != set.string.len())
                return Ok(false);
            if (candidate.is_some())
                return Ok(unicode::simple_case_fold(*candidate) == *candidate &&
                          unicode::simple_case_fold(set.string[usize()].to_primitive()) ==
                              *candidate);
            for (usize index{}; index < length; ++index)
                if (!same_character(input_[start + index].value.to_primitive(),
                                    set.string[index].to_primitive(), flags))
                    return Ok(false);
            return Ok(true);
        case ClassSetKind::Union:
            if (rstd_try(class_set_matches(set.left, start, length, depth + 1, flags, candidate)))
                return Ok(true);
            return class_set_matches(set.right, start, length, depth + 1, flags, candidate);
        case ClassSetKind::Intersection:
            if (!rstd_try(class_set_matches(set.left, start, length, depth + 1, flags, candidate)))
                return Ok(false);
            return class_set_matches(set.right, start, length, depth + 1, flags, candidate);
        case ClassSetKind::Subtraction:
            if (!rstd_try(class_set_matches(set.left, start, length, depth + 1, flags, candidate)))
                return Ok(false);
            return Ok(!rstd_try(
                class_set_matches(set.right, start, length, depth + 1, flags, candidate)));
        case ClassSetKind::Complement:
            return Ok(
                length == usize(1) &&
                (candidate.is_none() || unicode::simple_case_fold(*candidate) == *candidate) &&
                !rstd_try(class_set_matches(set.left, start, length, depth + 1, flags, candidate)));
        }
        rstd::unreachable();
    }
    auto tick() -> Result<rstd::empty, MatchError> {
        if (++steps_ > limit_)
            return Err(MatchError::Limit);
        return Ok(rstd::empty{});
    }
    auto branch(Vec<Thread> &alternatives, Thread thread) -> Result<rstd::empty, MatchError> {
        if (alternatives.len() >= max_states_)
            return Err(MatchError::Limit);
        alternatives.push(rstd::move(thread));
        return Ok(rstd::empty{});
    }
    auto continue_repeat(Thread &thread, usize index, const Node &node, unsigned count)
        -> Result<rstd::empty, MatchError> {
        if (count == ~0u)
            return Err(MatchError::Limit);
        if (thread.pending.len() + usize(2) > max_states_)
            return Err(MatchError::Limit);
        for (unsigned capture = node.first_capture; capture <= node.last_capture; ++capture)
            thread.captures[usize(capture - 1)] = None<Span>();
        thread.pending.push(Task{TaskKind::Repeat, index, count + 1, thread.position});
        thread.pending.push(Task{TaskKind::Node, node.left});
        return Ok(rstd::empty{});
    }
    auto execute(Thread current, bool backwards) -> Result<Option<Thread>, MatchError> {
        Vec<Thread> alternatives;
        for (;;) {
            rstd_try(tick());
            if (current.pending.is_empty())
                return Ok(Some(rstd::move(current)));
            auto task = current.pending.pop().unwrap();
            const auto &node = program_.node(task.node);
            bool matched = true;
            if (task.kind == TaskKind::CaptureEnd) {
                current.captures[usize(node.capture - 1)] =
                    backwards ? Some(Span{offset(current.position), task.capture_begin})
                              : Some(Span{task.capture_begin, offset(current.position)});
            } else if (task.kind == TaskKind::Repeat) {
                bool stop = task.count >= node.minimum;
                // An immediate absolute anchor rules out stopping at any other position.
                if (stop && !current.pending.is_empty()) {
                    const auto &next = current.pending[current.pending.len() - usize(1)];
                    if (next.kind == TaskKind::Node) {
                        const auto &anchor = program_.node(next.node);
                        if (!anchor.match_flags.multiline &&
                            ((anchor.kind == NodeKind::End && current.position != input_.len()) ||
                             (anchor.kind == NodeKind::Start && current.position != usize())))
                            stop = false;
                    }
                }
                bool again = node.unbounded || task.count < node.maximum;
                if (task.count && current.position == task.previous_position &&
                    task.count > node.minimum) {
                    matched = false;
                } else {
                    if (stop && again && node.greedy)
                        rstd_try(branch(alternatives, current.clone()));
                    if (stop && again && !node.greedy) {
                        auto continuation = current.clone();
                        rstd_try(continue_repeat(continuation, task.node, node, task.count));
                        rstd_try(branch(alternatives, rstd::move(continuation)));
                    } else if (again) {
                        rstd_try(continue_repeat(current, task.node, node, task.count));
                    } else if (!stop) {
                        matched = false;
                    }
                }
            } else {
                switch (node.kind) {
                case NodeKind::Empty:
                    break;
                case NodeKind::Literal:
                    matched =
                        backwards ? current.position != usize() : current.position < input_.len();
                    if (matched) {
                        auto index = backwards ? current.position - usize(1) : current.position;
                        matched = same_character(input_[index].value.to_primitive(),
                                                 node.value.to_primitive(), node.match_flags);
                    }
                    if (matched)
                        backwards ? --current.position : ++current.position;
                    break;
                case NodeKind::CharacterClass:
                    if (program_.flags().contains('v')) {
                        const auto &set = program_.character_class(node.left);
                        auto available =
                            backwards ? current.position : input_.len() - current.position;
                        auto maximum =
                            set.maximum_length < available ? set.maximum_length : available;
                        for (usize length{}; length <= maximum; ++length) {
                            auto begin = backwards ? current.position - length : current.position;
                            if (!rstd_try(class_set_matches(*set.expression, begin, length, 0,
                                                            node.match_flags)))
                                continue;
                            auto alternative = current.clone();
                            alternative.position = backwards ? begin : current.position + length;
                            rstd_try(branch(alternatives, rstd::move(alternative)));
                        }
                        matched = false;
                        break;
                    }
                    matched =
                        backwards ? current.position != usize() : current.position < input_.len();
                    if (matched) {
                        const auto &set = program_.character_class(node.left);
                        auto index = backwards ? current.position - usize(1) : current.position;
                        unsigned cp = input_[index].value.to_primitive();
                        bool selected = false;
                        for (const auto &atom : set.atoms)
                            if (class_atom_matches(atom, cp, node.match_flags)) {
                                selected = true;
                                break;
                            }
                        matched = set.inverted ? !selected : selected;
                        if (matched)
                            backwards ? --current.position : ++current.position;
                    }
                    break;
                case NodeKind::Any:
                    matched =
                        backwards ? current.position != usize() : current.position < input_.len();
                    if (matched) {
                        auto index = backwards ? current.position - usize(1) : current.position;
                        matched = node.match_flags.dot_all ||
                                  !line_terminator(input_[index].value.to_primitive());
                    }
                    if (matched)
                        backwards ? --current.position : ++current.position;
                    break;
                case NodeKind::Start:
                    matched =
                        current.position == usize() ||
                        (node.match_flags.multiline &&
                         line_terminator(input_[current.position - usize(1)].value.to_primitive()));
                    break;
                case NodeKind::End:
                    matched = current.position == input_.len() ||
                              (node.match_flags.multiline &&
                               line_terminator(input_[current.position].value.to_primitive()));
                    break;
                case NodeKind::WordBoundary:
                case NodeKind::NotWordBoundary: {
                    bool before = current.position != usize() &&
                                  word_at(current.position - usize(1), node.match_flags);
                    bool after = word_at(current.position, node.match_flags);
                    matched = (before != after) == (node.kind == NodeKind::WordBoundary);
                    break;
                }
                case NodeKind::PositiveLookahead:
                case NodeKind::NegativeLookahead:
                case NodeKind::PositiveLookbehind:
                case NodeKind::NegativeLookbehind: {
                    Thread probe{current.position, {}, {}};
                    for (const auto &capture : current.captures)
                        probe.captures.push(Option<Span>(capture));
                    probe.pending.push(Task{TaskKind::Node, node.left});
                    bool lookbehind = node.kind == NodeKind::PositiveLookbehind ||
                                      node.kind == NodeKind::NegativeLookbehind;
                    auto result = rstd_try(execute(rstd::move(probe), lookbehind));
                    bool positive = node.kind == NodeKind::PositiveLookahead ||
                                    node.kind == NodeKind::PositiveLookbehind;
                    matched = result.is_some() == positive;
                    if (positive && matched)
                        current.captures = rstd::move(result->captures);
                    break;
                }
                case NodeKind::Concatenate:
                    current.pending.push(Task{TaskKind::Node, backwards ? node.left : node.right});
                    current.pending.push(Task{TaskKind::Node, backwards ? node.right : node.left});
                    break;
                case NodeKind::Alternate: {
                    auto other = current.clone();
                    other.pending.push(Task{TaskKind::Node, node.right});
                    rstd_try(branch(alternatives, rstd::move(other)));
                    current.pending.push(Task{TaskKind::Node, node.left});
                    break;
                }
                case NodeKind::Repeat:
                    current.pending.push(Task{TaskKind::Repeat, task.node});
                    break;
                case NodeKind::Capture:
                    current.pending.push(
                        Task{TaskKind::CaptureEnd, task.node, 0, {}, offset(current.position)});
                    current.pending.push(Task{TaskKind::Node, node.left});
                    break;
                case NodeKind::Backreference: {
                    const auto &capture = current.captures[usize(node.capture - 1)];
                    matched = consume_capture(current, capture, backwards, node.match_flags);
                    break;
                }
                case NodeKind::NamedBackreference: {
                    Option<Span> capture;
                    for (unsigned index : program_.named_reference(node.left).captures)
                        if (current.captures[usize(index - 1)].is_some()) {
                            capture = Option<Span>(current.captures[usize(index - 1)]);
                            break;
                        }
                    matched = consume_capture(current, capture, backwards, node.match_flags);
                    break;
                }
                }
            }
            if (current.pending.len() > max_states_)
                return Err(MatchError::Limit);
            if (!matched) {
                if (alternatives.is_empty())
                    return Ok(None<Thread>());
                current = alternatives.pop().unwrap();
            }
        }
    }
    auto attempt(usize start) -> Result<Option<Match>, MatchError> {
        Thread current{start, {}, {}};
        for (unsigned capture = 0; capture < program_.capture_count(); ++capture)
            current.captures.push(None<Span>());
        current.pending.push(Task{TaskKind::Node, program_.root()});
        auto result = rstd_try(execute(rstd::move(current), false));
        if (result.is_none())
            return Ok(None<Match>());
        return Ok(Some(
            Match{Span{offset(start), offset(result->position)}, rstd::move(result->captures)}));
    }
    auto single_atom(const Node &node) const -> const ClassAtom * {
        if (node.kind != NodeKind::CharacterClass || node.match_flags.ignore_case)
            return nullptr;
        const auto &set = program_.character_class(node.left);
        if (set.expression.is_some()) {
            const auto &expr = program_.class_set(*set.expression);
            if (expr.kind != ClassSetKind::Atom || expr.atom.kind == ClassAtomKind::StringProperty)
                return nullptr;
            return &expr.atom;
        }
        return set.atoms.len() == usize(1) ? &set.atoms[usize()] : nullptr;
    }
    auto full_class_repeat(const Node &root) const -> const Node * {
        if (root.kind != NodeKind::Concatenate)
            return nullptr;
        const auto &prefix = program_.node(root.left);
        const auto &end = program_.node(root.right);
        if (prefix.kind != NodeKind::Concatenate || end.kind != NodeKind::End ||
            end.match_flags.multiline)
            return nullptr;
        const auto &begin = program_.node(prefix.left);
        const auto &repeat = program_.node(prefix.right);
        if (begin.kind != NodeKind::Start || begin.match_flags.multiline ||
            repeat.kind != NodeKind::Repeat)
            return nullptr;
        return &repeat;
    }
    auto scan_class(const Node &node, const ClassAtom &atom, usize start, const Node *repeat)
        -> Result<Option<Match>, MatchError> {
        rstd_try(tick());
        if (repeat && (start != usize() || input_.len() < usize(repeat->minimum) ||
                       (!repeat->unbounded && input_.len() > usize(repeat->maximum))))
            return Ok(None<Match>());
        const bool inverted = program_.character_class(node.left).inverted;
        const bool sticky = program_.flags().contains('y');
        auto position = position_for_offset(start);
        // One bounded scan per dispatch. Neither form has a continuation to backtrack into.
        constexpr usize batch(32);
        while (position < input_.len()) {
            rstd_try(tick());
            auto remaining = input_.len() - position;
            auto end = position + (remaining < batch ? remaining : batch);
            for (; position < end; ++position) {
                const auto &point = input_[position];
                bool hit = class_atom_matches(atom, point.value.to_primitive(), node.match_flags) !=
                           inverted;
                if (!repeat && hit)
                    return Ok(Some(Match{Span{point.begin, point.end}, {}}));
                if (!hit && (repeat || sticky))
                    return Ok(None<Match>());
            }
        }
        if (repeat)
            return Ok(Some(Match{Span{usize(), length_}, {}}));
        return Ok(None<Match>());
    }
    auto last_possible_start(usize start) const -> Option<usize> {
        const auto &required = program_.minimum_literal_counts();
        if (required.is_empty())
            return Some(input_.len());
        auto remaining = required.clone();
        for (auto position = input_.len(); position != usize();) {
            const auto &character = input_[--position];
            if (character.begin < start)
                break;
            if (auto count = remaining.get_mut(character.value); count.is_some()) {
                if (--**count != usize())
                    continue;
            } else
                continue;
            (void)remaining.remove(character.value);
            if (remaining.is_empty())
                return Some(position);
        }
        return None();
    }

  public:
    Matcher(const Program &program, const JsString &input, rstd::uint64_t limit, usize max_states)
        : program_(program), input_(decode_code_points(input, program.flags())),
          length_(input.length()), limit_(limit), max_states_(max_states) {}
    auto search(usize start) -> Result<Option<Match>, MatchError> {
        if (start > length_)
            return Ok(None<Match>());
        if (program_.flags().unicode_mode()) {
            for (const auto &unit : input_)
                if (unit.begin < start && start < unit.end) {
                    start = unit.begin;
                    break;
                }
        }
        bool sticky = program_.flags().contains('y');
        const auto &root = program_.node(program_.root());
        if (auto atom = single_atom(root))
            return scan_class(root, *atom, start, nullptr);
        if (auto repeat = full_class_repeat(root)) {
            const auto &body = program_.node(repeat->left);
            if (auto atom = single_atom(body))
                return scan_class(body, *atom, start, repeat);
        }
        auto last = sticky ? Some(input_.len()) : last_possible_start(start);
        if (last.is_none())
            return Ok(None<Match>());
        for (usize position{}; position <= *last; ++position) {
            if (offset(position) < start)
                continue;
            if (sticky && offset(position) != start)
                return Ok(None<Match>());
            auto result = rstd_try(attempt(position));
            if (result.is_some())
                return Ok(rstd::move(result));
        }
        return Ok(None<Match>());
    }
};
} // namespace vecjs::regexp

export namespace vecjs::regexp {
auto search(const Program &program, const JsString &input, usize start = usize(),
            rstd::uint64_t max_steps = 100000, usize max_states = usize(4096))
    -> Result<Option<Match>, MatchError> {
    return Matcher(program, input, max_steps, max_states).search(start);
}
} // namespace vecjs::regexp
