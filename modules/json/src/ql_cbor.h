/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    ql_cbor.h

    Qore CBOR support functions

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

#ifndef _QORE_QL_CBOR_H

#define _QORE_QL_CBOR_H

DLLLOCAL void init_cbor_functions(QoreNamespace& ns);
DLLLOCAL void init_cbor_constants(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_CborParseOptions(QoreNamespace& ns);
DLLLOCAL TypedHashDecl* init_hashdecl_CborParseStats(QoreNamespace& ns);
DLLLOCAL extern const TypedHashDecl* hashdeclCborParseOptions;
DLLLOCAL extern const TypedHashDecl* hashdeclCborParseStats;

#ifdef DEBUG
DLLLOCAL void qore_cbor_dbg_set_skip_precheck(bool skip);
#endif

#endif // _QORE_QL_CBOR_H
