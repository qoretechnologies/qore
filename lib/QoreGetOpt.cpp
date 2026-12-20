/*
    QoreGetOpt.cpp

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
#include "qore/intern/QoreGetOpt.h"
#include "qore/intern/QoreHashNodeIntern.h"
#include "qore/intern/qore_list_private.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

QoreGetOpt::~QoreGetOpt() {
   getopt_node_list_t::iterator i;
   while ((i = node_list.begin()) != node_list.end()) {
      QoreGetOptNode* n = *i;
      node_list.erase(i);
      delete n;
   }
   long_map.clear();
   short_map.clear();
}

QoreGetOptNode* QoreGetOpt::find(const char* opt) const {
   getopt_long_map_t::const_iterator i = long_map.find(opt);
   if (i != long_map.end())
      return i->second;

   return 0;
}

QoreGetOptNode* QoreGetOpt::find(char opt) const {
   getopt_short_map_t::const_iterator i = short_map.find(opt);
   if (i != short_map.end())
      return i->second;
   return 0;
}

int QoreGetOpt::add(const char* name, char short_opt, const char* long_opt, qore_type_t argtype, int option,
        const char* description) {
   // check input for validity
   if (!name || !name[0])
      return QGO_ERR_NO_NAME;
   if (!short_opt && (!long_opt || !long_opt[0]))
      return QGO_ERR_NO_OPTION;

   //printf("QoreGetOpt::add(name: '%s', short: %03d ('%c'), long: '%s', argtype: %d, opt: %d)\n", name, short_opt, short_opt ? short_opt : '-', long_opt ? long_opt : "n/a", argtype, option);
   // look for duplicate entries
   if (short_opt && find(short_opt))
      return QGO_ERR_DUP_SHORT_OPT;
   if (long_opt && find(long_opt))
      return QGO_ERR_DUP_LONG_OPT;

   QoreGetOptNode* n = new QoreGetOptNode(name, short_opt, long_opt, argtype, option, description);
   if (short_opt)
      short_map[short_opt] = n;
   if (long_opt)
      long_map[n->long_opt.c_str()] = n;
   node_list.push_back(n);

   return 0;
}

static void addError(QoreHashNode* h, QoreStringNode* err) {
    //printd(5, "addError() adding: %s\n", err->getBuffer())
    hash_assignment_priv ha(*h, "_ERRORS_");
    QoreListNode* l = (*ha).get<QoreListNode>();
    if (!l) {
        l = new QoreListNode(autoTypeInfo);
        ha.assign(l, 0);
    }

    l->push(err, nullptr);
}

// private, static method
DateTimeNode* QoreGetOpt::parseDate(const char* val) {
   return new DateTimeNode(val);
}

void QoreGetOpt::doOption(class QoreGetOptNode* n, class QoreHashNode* h, const char* val) {
    hash_assignment_priv ha(*h, n->name);

    // get a value ready
    if (n->argtype == -1) {
        if (!(*ha).isNothing())
            return;
        ha.assign(true, 0);
        return;
    }

    // handle option values
    if (!val) {
        if (n->option & QGO_OPT_ADDITIVE) {
            if (n->argtype == NT_INT) {
                if ((*ha).isNothing()) {
                    ha.assign(1, 0);
                }
                else {
                    ha.assign((*ha).getAsBigInt() + 1, nullptr);
                }
            }
            else {
                if ((*ha).isNothing()) {
                    ha.assign(0.0, 0);
                }
                else {
                    ha.assign((*ha).getAsFloat() + 1, nullptr);
                }
            }
        }
        else if ((*ha).isNothing()) {
            ha.assign(true, nullptr);
        }
        return;
    }

    QoreValue v{};
    if (n->argtype == NT_STRING)
        v = new QoreStringNode(val);
    else if (n->argtype == NT_INT)
        v = strtoll(val, 0, 10);
    else if (n->argtype == NT_FLOAT)
        v = QoreValue(q_strtod(val));
    else if (n->argtype == NT_DATE)
        v = parseDate(val);
    else if (n->argtype == NT_BOOLEAN)
        v = (bool)strtol(val, 0, 10);
    else // default string
        v = new QoreStringNode(val);

    if (!(n->option & QGO_OPT_LIST_OR_ADD)) {
        ha.assign(v, nullptr);
        return;
    }

    if (n->option & QGO_OPT_LIST) {
        QoreListNode* l = (*ha).get<QoreListNode>();
        if (!l) {
            l = new QoreListNode(autoTypeInfo);
            ha.assign(l, nullptr);
        }
        //else printf("cv->getType()=%s\n", cv->getTypeName());
        l->push(v, nullptr);
        return;
    }

    // additive
    if (!(*ha).isNothing()) {
        if (n->argtype == NT_INT) {
            ha.om->val.set(ha.om->val.getAsBigInt() + v.getAsBigInt());
        }
        else { // float
            ha.om->val.set(ha.om->val.getAsFloat() + v.getAsFloat());
        }
        v.discard(nullptr);
        return;
    }

    ha.assign(v, nullptr);
}

bool QoreGetOpt::getNextArgument(QoreListNode* l, QoreHashNode* h, unsigned& i, const char* lopt, char sopt,
        std::string& arg) {
    if (i < (l->size() - 1)) {
        i++;
        QoreValue v = l->retrieveEntry(i);
        if (v.getType() == NT_STRING) {
            QoreStringValueHelper str(v);
            arg = str->c_str();
            return true;
        }
    }
    QoreStringNode* err = new QoreStringNode;
    if (lopt) {
        err->sprintf("long option '--%s' requires an argument", lopt);
    }
    else {
        err->sprintf("short option '-%c' requires an argument", sopt);
    }
    addError(h, err);
    return false;
}

void QoreGetOpt::processLongArg(const char* arg, QoreListNode* l, class QoreHashNode* h, unsigned &i, bool modify) {
    const char* opt;
    char* val;

    // get a copy of the argument
    QoreString vstr(arg);
    arg = vstr.getBuffer();

    // see if there is an assignment character
    char* tok = (char* )strchr(arg, '=');
    if (tok) {
        (*tok) = '\0';
        opt = arg;
        val = tok + 1;
    }
    else {
        opt = arg;
        val = 0;
    }
    // find option
    QoreGetOptNode* w = find(opt);
    if (!w) {
        QoreStringNode* err = new QoreStringNodeMaker("unknown long option '--%s'", opt);

        addError(h, err);
        return;
    }
    bool do_modify = false;
    std::string next_arg;
    // if we need a value and there isn't one, then try to get the next argument in the list
    if (w->argtype && !val && (w->option & QGO_OPT_MANDATORY)) {
        if (!getNextArgument(l, h, i, opt, '\0', next_arg))
            return;
        val = (char*)next_arg.c_str();
        if (modify)
            do_modify = true;
    }
    doOption(w, h, val);
    if (do_modify) {
        qore_list_private::get(*l)->spliceSingle(--i).discard(nullptr);
    }
}

int QoreGetOpt::processShortArg(const char* arg, QoreListNode* l, class QoreHashNode* h, unsigned &i, int &j, bool modify) {
    char opt = (arg + j)[0];
    // find option
    QoreGetOptNode* w = find(opt);
    if (!w) {
        QoreStringNode* err = new QoreStringNodeMaker("unknown short option '-%c'", opt);
        addError(h, err);
        return 0;
    }
    bool do_modify = false;
    const char* val = 0;
    std::string next_arg;
    if (w->argtype != -1) {
        if ((j < (signed)(strlen(arg) - 1))
            && ((w->option & QGO_OPT_MANDATORY) || ((arg + j + 1)[0] == '='))) {
            val = arg + j + 1;
            if (*val == '=')
                val++;
            j = 0;
        }
        else if (w->option & QGO_OPT_MANDATORY) {
            if (!getNextArgument(l, h, i, 0, opt, next_arg))
                return 0;
            val = next_arg.c_str();
            if (modify)
                do_modify = true;
        }
    }
    doOption(w, h, val);
    if (do_modify) {
        qore_list_private::get(*l)->spliceSingle(--i).discard(nullptr);
    }
    //printd(5, "processShortArg(%c) val=%p %s returning %d\n", opt, val, val, !j);
    return !j;
}

QoreHashNode* QoreGetOpt::parse(QoreListNode* l, bool modify, ExceptionSink* xsink, bool leading_only) {
    ReferenceHolder<QoreHashNode> h(new QoreHashNode(autoTypeInfo), nullptr);

    for (unsigned i = 0; i < l->size(); ++i) {
        //printf("QoreGetOpt::parse() %d/%d\n", i, l->size());
        QoreValue n = l->retrieveEntry(i);
        if (n.getType() != NT_STRING) {
            if (leading_only) {
                break;
            }
            continue;
        }

        QoreStringValueHelper str(n);
        const char* arg = str->c_str();

        if (leading_only && (arg[0] != '-' || !arg[1])) {
            break;
        }
        if (arg[0] == '-') {
            if (!arg[1])
                continue;
            if (arg[1] == '-') {
                if (!arg[2])
                    break;
                processLongArg(arg + 2, l, *h, i, modify);
                if (modify) {
                    //printd(5, "parse() opt=%s size=%d\n", arg, l->size());
                    qore_list_private::get(*l)->spliceSingle(i--).discard(xsink);
                    //printd(5, "parse() popped entry, size=%d\n", l->size());
                }
                continue;
            }
            int len = strlen(arg);
            for (int j = 1; j < len; j++)
                if (processShortArg(arg, l, *h, i, j, modify))
                    break;
            if (modify) {
                qore_list_private::get(*l)->spliceSingle(i--).discard(xsink);
            }
        }
    }
    //printd(5, "QoreGetOpt::parse() returning h=%p (size %d)\n", h, h->size());
    return h.release();
}

// returns the name of the value of an option of the given type in a usage text (qore#1664)
static const char* getopt_usage_value_name(qore_type_t t) {
    switch (t) {
        case NT_STRING: return "STRING";
        case NT_INT: return "INT";
        case NT_FLOAT: return "FLOAT";
        case NT_BOOLEAN: return "BOOL";
        case NT_DATE: return "DATE";
        case NT_HASH: return "HASH";
    }
    return "VALUE";
}

// returns the number of characters of a UTF-8 string (its columns in a usage text)
static size_t getopt_usage_columns(const std::string& str) {
    size_t n = 0;
    for (unsigned char c : str) {
        // continuation bytes are not counted
        if ((c & 0xc0) != 0x80) {
            ++n;
        }
    }
    return n;
}

std::string QoreGetOpt::getUsage(int width) const {
    assert(width >= QGO_USAGE_MIN_WIDTH);
    // the option column of each option: "  -v, --verbose", "  --url=STRING", "  -o[=INT]..."
    std::vector<std::string> opts;
    opts.reserve(node_list.size());
    size_t opt_width = 0;
    for (getopt_node_list_t::const_iterator i = node_list.begin(), e = node_list.end(); i != e; ++i) {
        const QoreGetOptNode* n = *i;
        std::string opt = "  ";
        if (n->short_opt) {
            opt += '-';
            opt += n->short_opt;
        }
        if (!n->long_opt.empty()) {
            if (n->short_opt) {
                opt += ", ";
            }
            opt += "--";
            opt += n->long_opt;
        }
        if (n->argtype != -1) {
            const char* vn = getopt_usage_value_name(n->argtype);
            // a value of a long option is given after "=", of a short option after the option or as the next
            // argument
            const char* sep = n->long_opt.empty() ? " " : "=";
            if (n->option & QGO_OPT_MANDATORY) {
                opt += sep;
                opt += vn;
            } else {
                opt += '[';
                if (!n->long_opt.empty()) {
                    opt += '=';
                }
                opt += vn;
                opt += ']';
            }
        }
        // an option that can be given more than once
        if (n->option & (QGO_OPT_LIST | QGO_OPT_ADDITIVE)) {
            opt += "...";
        }
        size_t w = getopt_usage_columns(opt);
        if (w > opt_width) {
            opt_width = w;
        }
        opts.push_back(std::move(opt));
    }

    // the descriptions start two columns after the longest option, at most at two fifths of the width; an option
    // that is longer than that has its description on the next line
    size_t desc_col = opt_width + 2;
    size_t max_col = static_cast<size_t>(width) * 2 / 5;
    if (desc_col > max_col) {
        desc_col = max_col;
    }
    size_t avail = static_cast<size_t>(width) - desc_col;

    std::string rv;
    size_t idx = 0;
    for (getopt_node_list_t::const_iterator i = node_list.begin(), e = node_list.end(); i != e; ++i, ++idx) {
        const QoreGetOptNode* n = *i;
        const std::string& opt = opts[idx];
        rv += opt;
        if (n->description.empty()) {
            rv += '\n';
            continue;
        }
        size_t col = getopt_usage_columns(opt);
        if (col + 2 > desc_col) {
            rv += '\n';
            col = 0;
        }
        // the description's words, wrapped at the width; a newline in the description starts a new line, and a word
        // that is longer than the room for the description is not broken
        bool line_start = true;
        size_t line_cols = 0;
        const std::string& d = n->description;
        size_t p = 0;
        while (p < d.size()) {
            if (d[p] == '\n') {
                rv += '\n';
                col = 0;
                line_start = true;
                line_cols = 0;
                ++p;
                continue;
            }
            if (d[p] == ' ' || d[p] == '\t' || d[p] == '\r') {
                ++p;
                continue;
            }
            size_t end = p;
            while (end < d.size() && d[end] != ' ' && d[end] != '\t' && d[end] != '\r' && d[end] != '\n') {
                ++end;
            }
            std::string word = d.substr(p, end - p);
            size_t wcols = getopt_usage_columns(word);
            if (!line_start && line_cols + 1 + wcols > avail) {
                rv += '\n';
                col = 0;
                line_start = true;
                line_cols = 0;
            }
            if (line_start) {
                rv.append(desc_col - col, ' ');
                col = desc_col;
            } else {
                rv += ' ';
                ++line_cols;
            }
            rv += word;
            line_cols += wcols;
            line_start = false;
            p = end;
        }
        rv += '\n';
    }
    return rv;
}
