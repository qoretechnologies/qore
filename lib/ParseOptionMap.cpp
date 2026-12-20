/*
    ParseOptionMap.cpp

    Qore Programming language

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
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include <qore/Qore.h>
#include "qore/intern/QoreNeverDestroyed.h"
#include "qore/intern/QoreMiscMembersOps.h"
#include <qore/ParseOptionMap.h>
#include <qore/Restrictions.h>
#include <type_traits>

// never destroyed: code run at exit can use them (qore#8518)
static QoreNeverDestroyed<opt_map_t> ParseOptionMap_map_storage;
opt_map_t& ParseOptionMap::map = ParseOptionMap_map_storage.value;
static QoreNeverDestroyed<rev_opt_map_t> ParseOptionMap_rmap_storage;
rev_opt_map_t& ParseOptionMap::rmap = ParseOptionMap_rmap_storage.value;

// never destroyed: code run at exit can use it (qore#8458)
static QoreNeverDestroyed<ParseOptionMap> parse_option_map_storage;
static ParseOptionMap& parse_option_map = parse_option_map_storage.value;

#define DO_MAP(a, b) ParseOptionMap::map[(a)] = (b); ParseOptionMap::rmap[(b)] = (a);

ParseOptionMap::ParseOptionMap() {
    qore_parse_option_map_ops(this).static_init();
}

void qore_parse_option_map_ops::static_init() {
    DO_MAP("no-global-vars",           PO_NO_GLOBAL_VARS);
    DO_MAP("no-subroutine-defs",       PO_NO_SUBROUTINE_DEFS);
    DO_MAP("no-thread-control",        PO_NO_THREAD_CONTROL);
    DO_MAP("no-thread-classes",        PO_NO_THREAD_CLASSES);
    DO_MAP("no-top-level",             PO_NO_TOP_LEVEL_STATEMENTS);
    DO_MAP("allow-reparse",            PO_ALLOW_REPARSE);
    DO_MAP("no-system-classes",        PO_NO_INHERIT_SYSTEM_CLASSES);
    DO_MAP("no-user-classes",          PO_NO_INHERIT_USER_CLASSES);
    DO_MAP("no-child-restrictions",    PO_NO_CHILD_PO_RESTRICTIONS);
    DO_MAP("no-external-access",       PO_NO_EXTERNAL_ACCESS);
    DO_MAP("no-external-info",         PO_NO_EXTERNAL_INFO);
    DO_MAP("no-external-process",      PO_NO_EXTERNAL_PROCESS);
    DO_MAP("require-our",              PO_REQUIRE_OUR);
    DO_MAP("no-process-control",       PO_NO_PROCESS_CONTROL);
    DO_MAP("no-network",               PO_NO_NETWORK);
    DO_MAP("no-filesystem",            PO_NO_FILESYSTEM);
    DO_MAP("no-database",              PO_NO_DATABASE);
    DO_MAP("no-gui",                   PO_NO_GUI);
    DO_MAP("no-terminal-io",           PO_NO_TERMINAL_IO);
    DO_MAP("require-types",            PO_REQUIRE_TYPES);
    DO_MAP("no-thread-info",           PO_NO_THREAD_INFO);
    DO_MAP("no-locale-control",        PO_NO_LOCALE_CONTROL);
    DO_MAP("no-io",                    PO_NO_IO);
    DO_MAP("strict-args",              PO_STRICT_ARGS);
    DO_MAP("no-modules",               PO_NO_MODULES);
    DO_MAP("lockdown",                 PO_LOCKDOWN);
    DO_MAP("no-embedded-logic",        PO_NO_EMBEDDED_LOGIC);
    DO_MAP("strict-bool-eval",         PO_STRICT_BOOLEAN_EVAL);
    DO_MAP("allow-injection",          PO_ALLOW_INJECTION);
    DO_MAP("no-user-api",              PO_NO_USER_API);
    DO_MAP("no-system-api",            PO_NO_SYSTEM_API);
    DO_MAP("no-api",                   PO_NO_API);
    DO_MAP("no-system-constants",      PO_NO_INHERIT_SYSTEM_CONSTANTS);
    DO_MAP("broken-list-parsing",      PO_BROKEN_LIST_PARSING);
    DO_MAP("broken-logic-precedence",  PO_BROKEN_LOGIC_PRECEDENCE);
    DO_MAP("broken-int-assignments",   PO_BROKEN_INT_ASSIGNMENTS);
    DO_MAP("broken-operators",         PO_BROKEN_OPERATORS);
    DO_MAP("broken-loop-statement",    PO_BROKEN_LOOP_STATEMENT);
    DO_MAP("broken-narrowed-types",    PO_BROKEN_NARROWED_TYPES);
    DO_MAP("strong-encapsulation",     PO_STRONG_ENCAPSULATION);
    DO_MAP("no-uncontrolled-apis",     PO_NO_UNCONTROLLED_APIS);
    DO_MAP("no-debugging",             PO_NO_DEBUGGING);
    DO_MAP("broken-references",        PO_BROKEN_REFERENCES);
    DO_MAP("no-system-classes",        PO_NO_INHERIT_SYSTEM_CLASSES);
    DO_MAP("no-system-functions",      PO_NO_INHERIT_SYSTEM_FUNC_VARIANTS);
    DO_MAP("no-system-hashdecls",      PO_NO_INHERIT_SYSTEM_HASHDECLS);
    DO_MAP("allow-weak-references",    PO_ALLOW_WEAK_REFERENCES);
    DO_MAP("allow-debugger",           PO_ALLOW_DEBUGGER);
    DO_MAP("allow-statement-no-effect",PO_ALLOW_STATEMENT_NO_EFFECT);
    DO_MAP("no-reflection",            PO_NO_REFLECTION);
    DO_MAP("no-transient",             PO_NO_TRANSIENT);
    DO_MAP("no-typedef",               PO_NO_TYPEDEF);
    DO_MAP("no-enum",                  PO_NO_ENUM);
    DO_MAP("broken-sprintf",           PO_BROKEN_SPRINTF);
    DO_MAP("broken-cast",              PO_BROKEN_CAST);
    DO_MAP("allow-returns",            PO_ALLOW_RETURNS);
    DO_MAP("broken-namespace-resolution", PO_BROKEN_NAMESPACE_RESOLUTION);
    DO_MAP("broken-range",             PO_BROKEN_RANGE);
    DO_MAP("broken-varargs",           PO_BROKEN_VARARGS);
    DO_MAP("broken-list-range",        PO_BROKEN_LIST_RANGE);
    DO_MAP("enable-debug",             PO_ENABLE_DEBUG);
    DO_MAP("new-style",                PO_NEW_STYLE);
    DO_MAP("modern",                   PO_MODERN);

    // extended parse options (bits 64+)
    DO_MAP("no-class-defs",            QoreParseOptions::NO_CLASS_DEFS);
    DO_MAP("no-constant-defs",         QoreParseOptions::NO_CONSTANT_DEFS);
    DO_MAP("no-namespace-defs",        QoreParseOptions::NO_NAMESPACE_DEFS);
    DO_MAP("no-new",                   QoreParseOptions::NO_NEW);
    DO_MAP("broken-soft-types",        QoreParseOptions::BROKEN_SOFT_TYPES);
    DO_MAP("no-summarize",             QoreParseOptions::NO_SUMMARIZE);
    DO_MAP("strict-parse-errors",      QoreParseOptions::STRICT_PARSE_ERRORS);
    DO_MAP("no-strict-parse-errors",   QoreParseOptions::NO_STRICT_PARSE_ERRORS);
    DO_MAP("no-module-path-directives", QoreParseOptions::NO_MODULE_PATH_DIRECTIVES);
    DO_MAP("fp-fast-math",             QoreParseOptions::FP_FAST_MATH);
    DO_MAP("no-iterate",               QoreParseOptions::NO_ITERATE);
    DO_MAP("no-first",                 QoreParseOptions::NO_FIRST);
    DO_MAP("no-any-operator",          QoreParseOptions::NO_ANY_OPERATOR);
    DO_MAP("no-all-operator",          QoreParseOptions::NO_ALL_OPERATOR);
    DO_MAP("no-count",                 QoreParseOptions::NO_COUNT);
    DO_MAP("no-take",                  QoreParseOptions::NO_TAKE);
    DO_MAP("no-drop",                  QoreParseOptions::NO_DROP);
    DO_MAP("no-takewhile",             QoreParseOptions::NO_TAKEWHILE);
    DO_MAP("no-takeuntil",             QoreParseOptions::NO_TAKEUNTIL);
    DO_MAP("no-find-modifiers",        QoreParseOptions::NO_FIND_MODIFIERS);
    DO_MAP("no-stream-fusion",         QoreParseOptions::NO_STREAM_FUSION);
    DO_MAP("streaming-any",            QoreParseOptions::STREAMING_ANY);
    DO_MAP("no-char-type",             QoreParseOptions::NO_CHAR_TYPE);
    DO_MAP("no-string-index-char",     QoreParseOptions::NO_STRING_INDEX_CHAR);
    DO_MAP("negative-offsets",         PO_NEGATIVE_OFFSETS);
    DO_MAP("no-streaming-operators",   QoreParseOptions::NO_STREAMING_OPERATORS);
    DO_MAP("broken-auto-cast",         QoreParseOptions::BROKEN_AUTO_CAST);
    DO_MAP("broken-gate-inheritance",  QoreParseOptions::BROKEN_GATE_INHERITANCE);
    DO_MAP("allow-opaque-references",  QoreParseOptions::ALLOW_OPAQUE_REFERENCES);

    // the following are not useful from the command-line
    //DO_MAP("no-user-constants",        PO_NO_INHERIT_USER_CONSTANTS);
    //DO_MAP("no-user-classes",          PO_NO_INHERIT_USER_CLASSES);
    //DO_MAP("no-user-functions",        PO_NO_INHERIT_USER_FUNC_VARIANTS);
    //DO_MAP("no-user-hashdecls",        PO_NO_INHERIT_USER_HASHDECLS);
}

QoreParseOptions ParseOptionMap::find_code(const char* name) {
    opt_map_t::iterator i = map.find(name);
    return (i == map.end() ? QoreParseOptions(-1) : i->second);
}

const char* ParseOptionMap::find_name(const QoreParseOptions& code) {
    rev_opt_map_t::iterator i = rmap.find(code);
    return (i == rmap.end() ? nullptr : i->second);
}

void ParseOptionMap::list_options() {
    for (auto& i : ParseOptionMap::map) {
        printf("%s\n", i.first);
    }
}

QoreHashNode* qore_parse_option_map_ops::getCodeToStringMap() {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    QoreString key;
    for (auto& i : ParseOptionMap::rmap) {
        key.clear();
        // format as "lo:hi" for extended options, just "lo" for legacy
        if (i.first.getHi()) {
            key.sprintf(QLLD ":" QLLD, i.first.getLo(), i.first.getHi());
        } else {
            key.sprintf(QLLD, i.first.getLo());
        }
        h->setKeyValue(key.c_str(), new QoreStringNode(i.second), nullptr);
    }
    return h.release();
}

QoreHashNode* qore_parse_option_map_ops::getStringToCodeMap() {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);
    for (auto& i : ParseOptionMap::map) {
        // for backward compatibility, return int for legacy options (hi == 0)
        if (i.second.getHi()) {
            // for extended options, return as a string "lo:hi"
            QoreStringNode* val = new QoreStringNode;
            val->sprintf(QLLD ":" QLLD, i.second.getLo(), i.second.getHi());
            h->setKeyValue(i.first, val, nullptr);
        } else {
            h->setKeyValue(i.first, i.second.getLo(), nullptr);
        }
    }
    return h.release();
}

#undef DO_MAP
