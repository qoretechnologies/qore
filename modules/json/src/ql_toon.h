/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ql_toon.h

    Qore TOON (Token-Oriented Object Notation) support functions

    Qore Programming Language

    Copyright 2003 - 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#ifndef _QORE_QL_TOON_H

#define _QORE_QL_TOON_H

DLLLOCAL void init_toon_functions(QoreNamespace& ns);
#ifdef DEBUG
DLLLOCAL int64 qore_toon_dbg_last_peek_steps();
// the limit that a document of this size gets for the max_table_bytes option (-1: without the option)
DLLLOCAL int64 qore_toon_dbg_table_limit(int64 max_table_bytes, int64 text_size, bool sandboxed);
#endif

#endif // _QORE_QL_TOON_H
