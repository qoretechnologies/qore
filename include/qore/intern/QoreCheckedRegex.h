/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreCheckedRegex.h

    std::regex with cancellation points and stack checks

    Qore Programming Language

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_INTERN_QORECHECKEDREGEX_H

#define _QORE_INTERN_QORECHECKEDREGEX_H

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <iterator>
#include <regex>
#include <stdexcept>
#include <vector>

/** @file
    Searches with std::regex and an iterator that calls a check whenever it is compared or assigned.  The check looks at
    the stack that is left and for a cancellation, which includes the limits of a sandbox.

    The matcher of libstdc++ (bits/regex_executor.tcc) compares or assigns a position in each kind of state before it
    goes on, with three exceptions, for which the pattern is examined when it is compiled:
    - an alternative whose first side is empty, and a lazy repeat: they are counted, and the stack for them is free at
      each check
    - a back reference to a group without a match: a pattern that has a back reference and more than
      QoreCheckedRegex::MaxBlankWithBackref alternatives whose two sides begin without a check is refused, so that the
      next check always comes soon

    This was read in libstdc++ 14 and measured with it: 64 to 128 bytes of the stack for each uncounted branch,
    depending on the optimization.  The case "the stack counted for a search is enough" in
    examples/test/modules/json/JsonSchemaPatternLimits.qtest fails if another version needs more than is counted here.
    The matcher of libc++ (macOS) was not read and is not covered.

    The header uses no internal declarations, so that external modules can use a copy of it.
*/

//! The parts of a pattern that std::regex_search() can go through without a check of QoreCheckedCharIterator
struct QoreRegexBranches {
    //! The most branches that a search can go through one after the other, after the expansion of counted repeats
    size_t unchecked = 0;
    //! The alternatives with two sides that begin without a check
    size_t blank = 0;
    //! The pattern has a back reference
    bool backref = false;
};

//! Counts the branches of a pattern that a search can go through without a check
/** The count is never too low; patterns that are not valid give any result
*/
inline QoreRegexBranches qore_count_regex_branches(const char* p, size_t len) {
    // more states than this are refused when the pattern is compiled
    static constexpr size_t max_count = 100000;
    struct Group {
        size_t count = 0;        // the branches in the group so far
        size_t atom = 0;         // those in the last atom
        size_t blank = 0;        // the alternatives in the group with two sides that begin without a check
        size_t atom_blank = 0;   // those in the last atom
        bool pending = false;    // the side before the last "|" begins without a check
        bool checked = false;    // the current alternative begins with a check
        bool branched = false;   // the group has alternatives
        bool first = true;       // nothing in the current alternative yet
        bool capture = false;    // a capturing group or an assertion, which has a check of its own
        bool before = false;     // "checked" before the last atom
    };
    QoreRegexBranches rv;
    std::vector<Group> groups(1);
    // ends an alternative
    auto end = [](Group& g) {
        if (g.pending && !g.checked) {
            g.blank = std::min(g.blank + 1, max_count);
        }
        g.pending = !g.checked;
    };
    // adds an atom with the given number of branches
    auto add = [](Group& g, size_t count, bool checked, size_t blank = 0) {
        g.atom = count;
        g.atom_blank = blank;
        g.blank = std::min(g.blank + blank, max_count);
        g.count = std::min(g.count + count, max_count);
        g.before = g.checked;
        if (g.first) {
            g.checked = checked;
            g.first = false;
        }
    };
    for (size_t i = 0; i < len; ++i) {
        Group& g = groups.back();
        size_t least = 0, most = 0;
        switch (p[i]) {
            case '\\':
                ++i;
                if (i < len && p[i] >= '1' && p[i] <= '9') {
                    rv.backref = true;
                }
                add(g, 0, true);
                continue;
            case '[':
                // to the first "]": "[]" is the empty class in ECMAScript, and "[^]" the one of all characters
                ++i;
                if (i < len && p[i] == '^') {
                    ++i;
                }
                while (i < len && p[i] != ']') {
                    if (p[i] == '\\') {
                        ++i;
                    } else if (p[i] == '[' && i + 1 < len && (p[i + 1] == ':' || p[i + 1] == '.' || p[i + 1] == '=')) {
                        char end = p[i + 1];
                        i += 2;
                        while (i + 1 < len && !(p[i] == end && p[i + 1] == ']')) {
                            ++i;
                        }
                        ++i;
                    }
                    ++i;
                }
                add(g, 0, true);
                continue;
            case '(': {
                Group n;
                n.capture = !(i + 2 < len && p[i + 1] == '?' && p[i + 2] == ':');
                if (i + 2 < len && p[i + 1] == '?') {
                    i += 2;
                }
                groups.push_back(n);
                continue;
            }
            case ')':
                if (groups.size() > 1) {
                    end(g);
                    Group n = g;
                    groups.pop_back();
                    add(groups.back(), n.count, n.capture || (n.checked && !n.branched), n.blank);
                }
                continue;
            case '|':
                end(g);
                if (!g.checked) {
                    g.count = std::min(g.count + 1, max_count);
                }
                g.atom = 0;
                g.atom_blank = 0;
                g.checked = false;
                g.first = true;
                g.branched = true;
                continue;
            case '?':
                most = 1;
                break;
            case '*':
                break;
            case '+':
                least = 1;
                most = 2;
                break;
            case '{': {
                auto number = [&](size_t& n) {
                    n = 0;
                    while (i + 1 < len && p[i + 1] >= '0' && p[i + 1] <= '9') {
                        ++i;
                        n = std::min(n * 10 + (p[i] - '0'), max_count);
                    }
                };
                number(least);
                most = least;
                if (i + 1 < len && p[i + 1] == ',') {
                    ++i;
                    number(most);
                    if (p[i] == ',') {
                        // no upper bound: one more copy, which is repeated
                        most = least + 1;
                    }
                }
                if (i + 1 < len && p[i + 1] == '}') {
                    ++i;
                }
                break;
            }
            case '^':
            case '$':
                // these can fail without a check
                add(g, 0, false);
                continue;
            default:
                add(g, 0, true);
                continue;
        }
        // a repeat of the last atom
        size_t copies = std::max<size_t>(1, std::max(least, most));
        size_t count = g.atom * copies;
        if (i + 1 < len && p[i + 1] == '?') {
            // the way out is tried first
            ++i;
            count += copies;
            if (!least) {
                g.checked = g.before;
            }
        }
        g.count = std::min(g.count - g.atom + count, max_count);
        g.atom = std::min(count, max_count);
        count = g.atom_blank * copies;
        g.blank = std::min(g.blank - g.atom_blank + count, max_count);
        g.atom_blank = std::min(count, max_count);
    }
    end(groups.front());
    rv.unchecked = groups.front().count;
    rv.blank = groups.front().blank;
    return rv;
}

//! The size of one step of qore_regex_check_stack(): smaller than the reserve of the stack check
constexpr size_t QORE_REGEX_STACK_STEP = 8192;

//! Returns -1 with an exception raised if \a bytes more of the stack cannot be used
/** Uses the stack in steps with a check in each one, so that it never goes over the end
*/
inline __attribute__((noinline)) int qore_regex_check_stack(size_t bytes, ExceptionSink* xsink) {
    char step[QORE_REGEX_STACK_STEP];
    // the compiler must assume that all of it is used: clang keeps only the elements that are used of a local array,
    // also of a volatile one, so that a step would need nearly no stack
    __asm__ volatile("" : : "r"(step) : "memory");
    int rc = q_check_stack(xsink);
    if (!rc && bytes > QORE_REGEX_STACK_STEP) {
        rc = qore_regex_check_stack(bytes - QORE_REGEX_STACK_STEP, xsink);
    }
    // used after the call, so that it is not made a jump, which would use no stack
    __asm__ volatile("" : : "r"(step) : "memory");
    return rc;
}

//! Returns the stack that std::regex can need to compile a pattern, with a reserve
/** The compiler recurses for each part (128 bytes with libstdc++) and for each group (564 bytes) of a pattern
*/
inline size_t qore_regex_compile_stack(const char* pattern, size_t len) {
    return len * 192 + std::count(pattern, pattern + len, '(') * 768;
}

//! The checks of the search in progress on a thread
struct QoreRegexSearchState {
    //! The stack in bytes that the search needs between two checks
    size_t reserve = 0;
    //! The stack is checked for all positions from this address on, with the reserve
    uintptr_t checked = UINTPTR_MAX;
    //! The number of checks before the next one for a cancellation; it is kept from one search to the next
    unsigned left = 1;
};

//! Checks the stack below the current position and for a cancellation; see QoreCheckedRegex for Check
template <typename Check>
__attribute__((noinline)) void qore_regex_check(QoreRegexSearchState& state, uintptr_t pos) {
    // first, as both checks can throw: the counter stays in the thread, so it is set again in either case
    if (!state.left) {
        state.left = 100;
        Check::cancel();
    }
    if (pos < state.checked) {
        // for all positions of the next step too, so that a deep search checks the stack once for each step
        Check::stack(state.reserve + QORE_REGEX_STACK_STEP);
        state.checked = pos - QORE_REGEX_STACK_STEP;
    }
}

//! An iterator over the characters of a text that makes the checks of a search when it is compared or assigned
/** See QoreCheckedRegex for \c Check
*/
template <typename Check>
class QoreCheckedCharIterator {
public:
    using iterator_category = std::random_access_iterator_tag;
    using value_type = char;
    using difference_type = std::ptrdiff_t;
    using pointer = const char*;
    using reference = const char&;

    QoreCheckedCharIterator() = default;
    QoreCheckedCharIterator(const char* p, QoreRegexSearchState* state) : p(p), state(state) {
    }
    QoreCheckedCharIterator(const QoreCheckedCharIterator&) = default;

    QoreCheckedCharIterator& operator=(const QoreCheckedCharIterator& other) {
        p = other.p;
        state = other.state;
        check(state);
        return *this;
    }

    reference operator*() const { return *p; }
    reference operator[](difference_type n) const { return p[n]; }
    QoreCheckedCharIterator& operator++() { ++p; return *this; }
    QoreCheckedCharIterator operator++(int) { QoreCheckedCharIterator rv(*this); ++p; return rv; }
    QoreCheckedCharIterator& operator--() { --p; return *this; }
    QoreCheckedCharIterator operator--(int) { QoreCheckedCharIterator rv(*this); --p; return rv; }
    QoreCheckedCharIterator& operator+=(difference_type n) { p += n; return *this; }
    QoreCheckedCharIterator& operator-=(difference_type n) { p -= n; return *this; }
    friend QoreCheckedCharIterator operator+(QoreCheckedCharIterator i, difference_type n) { return i += n; }
    friend QoreCheckedCharIterator operator+(difference_type n, QoreCheckedCharIterator i) { return i += n; }
    friend QoreCheckedCharIterator operator-(QoreCheckedCharIterator i, difference_type n) { return i -= n; }
    friend difference_type operator-(const QoreCheckedCharIterator& l, const QoreCheckedCharIterator& r) {
        return l.p - r.p;
    }
    friend bool operator==(const QoreCheckedCharIterator& l, const QoreCheckedCharIterator& r) {
        check(l.state ? l.state : r.state);
        return l.p == r.p;
    }
    friend bool operator!=(const QoreCheckedCharIterator& l, const QoreCheckedCharIterator& r) { return !(l == r); }
    friend bool operator<(const QoreCheckedCharIterator& l, const QoreCheckedCharIterator& r) { return l.p < r.p; }
    friend bool operator>(const QoreCheckedCharIterator& l, const QoreCheckedCharIterator& r) { return r < l; }
    friend bool operator<=(const QoreCheckedCharIterator& l, const QoreCheckedCharIterator& r) { return !(r < l); }
    friend bool operator>=(const QoreCheckedCharIterator& l, const QoreCheckedCharIterator& r) { return !(l < r); }

private:
    const char* p = nullptr;
    // kept here, as the lookup of a thread-local variable would cost more than the check
    QoreRegexSearchState* state = nullptr;

    //! Called for each step of a search, so it is only a comparison as long as the search stays in the checked stack
    static void check(QoreRegexSearchState* state) {
        // not set in the iterators of a group or a repeat that the search has not come to
        if (!state) {
            return;
        }
        uintptr_t pos = reinterpret_cast<uintptr_t>(__builtin_frame_address(0));
        if (!--state->left || pos < state->checked) {
            qore_regex_check<Check>(*state, pos);
        }
    }
};

//! A compiled ECMAScript pattern whose searches have cancellation points and stack checks
/** \c Check has these static members; the last three end the call with a C++ exception of their own:
    - <tt>QoreRegexSearchState& state()</tt>: the state of the current thread
    - <tt>void compile(const char* pattern, size_t len)</tt>: checks that the stack has room for the compilation, and
      for a cancellation
    - <tt>void stack(size_t bytes)</tt>: checks that the stack has room for the given number of bytes
    - <tt>void cancel()</tt>: checks for a cancellation

    One object can be used by several threads at the same time.
*/
template <typename Check>
class QoreCheckedRegex {
public:
    //! Compiles the pattern
    /** Throws std::regex_error if the pattern is not valid, and std::invalid_argument if a search for it could not be
        stopped
    */
    QoreCheckedRegex(const char* pattern, size_t len)
            : regex((Check::compile(pattern, len), pattern), len, std::regex::ECMAScript) {
        QoreRegexBranches branches = qore_count_regex_branches(pattern, len);
        if (branches.backref && branches.blank > MaxBlankWithBackref) {
            throw std::invalid_argument("a pattern with a back reference can have no more than 16 alternatives "
                "whose two sides are both empty, after the expansion of its counted repeats");
        }
        reserve = branches.unchecked * BranchStack;
    }

    //! Returns true if the pattern matches a part of the text
    bool search(const char* str, size_t len) const {
        using Iterator = QoreCheckedCharIterator<Check>;
        StateHelper sh(reserve);
        return std::regex_search(Iterator(str, &sh.state), Iterator(str + len, &sh.state), regex);
    }

private:
    //! The stack that a search needs for one branch, with a reserve
    /** Measured with libstdc++: 64 to 128 bytes, depending on how the matcher is optimized
    */
    static constexpr size_t BranchStack = 192;
    //! The most blank alternatives in a pattern with a back reference, so that the next check comes soon
    static constexpr size_t MaxBlankWithBackref = 16;

    //! Sets the state of the current thread for the time of a search
    class StateHelper {
    public:
        explicit StateHelper(size_t reserve) : state(Check::state()), old(state) {
            state.reserve = reserve;
            state.checked = UINTPTR_MAX;
        }
        ~StateHelper() {
            state.reserve = old.reserve;
            state.checked = old.checked;
        }
        StateHelper(const StateHelper&) = delete;
        StateHelper& operator=(const StateHelper&) = delete;

        QoreRegexSearchState& state;

    private:
        QoreRegexSearchState old;
    };

    std::regex regex;
    size_t reserve = 0;
};

#endif
