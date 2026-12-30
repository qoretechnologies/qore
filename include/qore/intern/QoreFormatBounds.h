/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QoreFormatBounds.h

    Qore Programming Language

    Copyright (C) 2003 - 2026 Qore Technologies, s.r.o.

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
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
    THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note: the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#ifndef _QORE_QOREFORMATBOUNDS_H
#define _QORE_QOREFORMATBOUNDS_H

#include <map>
#include <memory>
#include <unordered_map>

//! bounds the value formatting done by the standard node getAsString() methods
/** the bounds are applied while the output is generated, so that the time and the memory used to format a value
    are bounded no matter how large the value is; a context is active for the current thread while a value is
    formatted with one of the bounded formatting functions

    containers are expanded at most once; the second and any further reference to a container is rendered as a
    YAML alias to the anchor rendered with the first, which is what makes the cost of formatting a value linear
    in the size of the value and not in the number of paths through it

    @see
    - q_format_bounded()
    - q_vsprintf_bounded()
    - QoreFormatBoundsHelper
*/
class QoreFormatBoundsContext {
public:
    DLLLOCAL QoreFormatBoundsContext(const QoreFormatBounds& bounds) : bounds(bounds) {
    }

    //! counts the references to each container in the value; must be called before the value is formatted
    DLLLOCAL void scan(const QoreValue val);

    //! returns true if containers are expanded in each place where they are used, without anchors and aliases
    DLLLOCAL bool expandsShared() const {
        return bounds.expand_shared;
    }

    //! called before a container is expanded
    /** renders an anchor for a container referenced more than once, an alias for a container already rendered,
        and the elision string given if the container cannot be expanded due to the bounds

        @return 0 if the container must be expanded, 1 if it was rendered here
    */
    DLLLOCAL int enterContainer(QoreString& str, const AbstractQoreNode* node, const char* elision);

    //! called when a container expanded after enterContainer() returned 0 has been rendered
    DLLLOCAL void exitContainer() {
        assert(depth);
        --depth;
    }

    //! called before each element of a container is rendered
    /** @param str the output string
        @param count the number of elements of the container already rendered
        @param total the number of elements in the container

        @return True if no more elements may be rendered; the elision marker is rendered in this case
    */
    DLLLOCAL bool elideElements(QoreString& str, size_t count, size_t total);

    //! called before a hash key is rendered
    /** @param str the output
        @param key the key
        @param yaml true for the YAML formats, which quote and escape a key

        @return True if the key is longer than the output left: its beginning and the marker are rendered in this case,
        and no more elements may be rendered
    */
    DLLLOCAL bool elideKey(QoreString& str, const char* key, bool yaml);

    //! called before a number is rendered
    /** A number of a few bytes can have a text of any size, which has no part that says anything without the rest

        @param str the output
        @param size the most bytes that the text can have

        @return true if the text can be longer than the output left: a note is rendered in its place
    */
    DLLLOCAL bool elideNumber(QoreString& str, size_t size);

    //! renders a string subject to the byte limit
    /** @param str the output string
        @param val the string to render
        @param foff the format offset; control characters are also escaped in the YAML formats (qore#301)
        @param xsink Qore-language exceptions are raised here

        @return 0 if the string must be rendered by the caller, 1 if it was rendered here, -1 if a Qore-language
        exception was raised
    */
    DLLLOCAL int renderString(QoreString& str, const QoreStringNode* val, int foff, ExceptionSink* xsink);

private:
    typedef std::map<const AbstractQoreNode*, unsigned> nmap_t;

    //! the maximum number of containers visited in the scan pass
    /** the byte limit bounds the cost of formatting the value in any case; exceeding this limit only means that
        containers not visited are rendered with an anchor even if they are referenced only once
    */
    static constexpr unsigned max_scan_nodes = 100000;

    const QoreFormatBounds& bounds;

    //! how many times each container is referenced in the value (scan pass)
    nmap_t counts;

    //! the anchor ID rendered for each container already expanded
    nmap_t anchors;

    //! the output string being generated and its size when formatting started
    const QoreString* out = nullptr;
    size_t start = 0;

    //! the current container nesting depth
    unsigned depth = 0;

    //! the last anchor ID rendered
    unsigned last_anchor = 0;

    //! set when any output has been elided
    bool truncated = false;

    //! set when the marker for the end of the output at the byte limit is there: a number or a container that was left
    //! out before has a note of its own and does not end the output
    bool ended = false;

    DLLLOCAL void scanIntern(const QoreValue val, unsigned depth, unsigned& nodes);

    //! counts the value; returns true if the values in it are to be scanned
    DLLLOCAL bool scanEnter(const QoreValue val, unsigned depth, unsigned& nodes);

    //! scans the values in a deeply nested container with a work stack instead of recursion (qore#6117)
    DLLLOCAL void scanWithoutRecursion(const QoreValue val, unsigned depth, unsigned& nodes);

    //! returns the number of bytes of output left in the budget; SIZE_MAX if the budget is unlimited
    DLLLOCAL size_t remaining(const QoreString& str) {
        if (!bounds.max_bytes) {
            return SIZE_MAX;
        }
        if (!out) {
            // the budget applies to the output generated for the value being formatted
            out = &str;
            start = str.size();
        }
        assert(out == &str);
        size_t used = str.size() - start;
        return used >= bounds.max_bytes ? 0 : bounds.max_bytes - used;
    }

    //! returns True if the byte limit has been reached; renders the truncation marker in this case
    DLLLOCAL bool overBudget(QoreString& str) {
        if (remaining(str)) {
            return false;
        }
        if (!ended) {
            truncated = ended = true;
            str.concat("...<truncated>");
        }
        return true;
    }
};

//! sets the format bounds context for the current thread while formatting a value
class QoreFormatBoundsContextHelper {
public:
    DLLLOCAL QoreFormatBoundsContextHelper(QoreFormatBoundsContext* ctx) : old_ctx(thread_get_format_bounds()) {
        thread_set_format_bounds(ctx);
    }

    DLLLOCAL ~QoreFormatBoundsContextHelper() {
        thread_set_format_bounds(old_ctx);
    }

private:
    QoreFormatBoundsContext* old_ctx;
};

//! applies the format bounds context of the current thread, if any, to a container being formatted
/** used in the getAsString() implementations of the container types; has no effect if no format bounds context
    is active in the current thread
*/
class QoreFormatBoundsHelper {
public:
    //! renders any anchor, alias, or elision marker for the container in the string
    /** @param str the output string
        @param node the container being formatted
        @param elision the string rendered in place of the container if it cannot be expanded
    */
    DLLLOCAL QoreFormatBoundsHelper(QoreString& str, const AbstractQoreNode* node, const char* elision)
            : ctx(thread_get_format_bounds()) {
        if (ctx) {
            if (ctx->enterContainer(str, node, elision)) {
                done = true;
                ctx = nullptr;
                return;
            }
            entered = true;
            if (!ctx->expandsShared()) {
                return;
            }
            // containers are expanded in each place, and objects referenced as in the standard formats
        }
        if (!graph || graph->output != &str) {
            // The outer container owns the visit table, even if the first object is nested in a list or hash.
            previous = graph;
            graph = this;
            output = &str;
        }
    }

    DLLLOCAL ~QoreFormatBoundsHelper();

    //! Emits a back-reference when another path already expanded this object in the same output.
    DLLLOCAL bool renderSharedObject(QoreString& str, const QoreObject& obj, int foff);

    //! returns True if the container was rendered by the helper and must not be expanded by the caller
    DLLLOCAL bool elided() const {
        return done;
    }

    //! returns True if no more elements of the container may be rendered
    DLLLOCAL bool elideElements(QoreString& str, size_t count, size_t total) {
        return ctx ? ctx->elideElements(str, count, total) : false;
    }

    //! returns True if a hash key is longer than the output left, so that no more elements may be rendered
    DLLLOCAL bool elideKey(QoreString& str, const char* key, bool yaml) {
        return ctx && ctx->elideKey(str, key, yaml);
    }

private:
    DLLLOCAL static thread_local constinit QoreFormatBoundsHelper* graph;
    QoreFormatBoundsHelper* previous = nullptr;
    const QoreString* output = nullptr;
    using ObjectIds = std::unordered_map<const QoreObject*, size_t>;
    std::unique_ptr<ObjectIds> objects;
    QoreFormatBoundsContext* ctx;
    bool entered = false;
    bool done = false;
};

//! returns true if a value has more parts than given; a list or hash counts in each place where it is used
/** the work never exceeds \a parts, except for the copy of a list or hash that a weak reference designates

    @param val the value
    @param parts the number of parts: 1 for each value and key and 1 for each 256 bytes of a string, key or binary data
    @param max_depth containers nested deeper are not entered
    @param xsink the cancellation of the thread and the limits of a sandbox raise an exception here; false is returned
*/
DLLLOCAL bool q_value_exceeds(const QoreValue val, int64 parts, unsigned max_depth, ExceptionSink* xsink);

#endif
