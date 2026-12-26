# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file CborConnectCodec.qc CBOR codec for the Connect protocol

/*  CborConnectCodec.qc Copyright 2026 Qore Technologies, s.r.o.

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
*/

#! @see CborConnectCodec
public namespace Connect;

public namespace Connect {

#! CBOR codec implementation for the Connect protocol
/** Serializes and deserializes messages using CBOR (RFC 8949).

    Content-Types:
    - Unary: \c application/cbor
    - Streaming: \c application/connect+cbor

    CBOR is a compact binary serialization format that preserves most Qore types
    including integers, floats, strings, binary data, booleans, dates (as RFC 3339
    tagged values), and arbitrary-precision numbers (as CBOR bigdec tag 4).

    @note Relative dates (durations) are serialized as ISO 8601 duration strings.
    NaN and Inf number values are serialized as null.

    The codec uses the \c make_cbor() and \c parse_cbor() functions of the \c json module (version 3.0.0 or later),
    which the Connect module requires.
*/
public class CborConnectCodec inherits AbstractConnectCodec {
    private:internal {
        #! Mutex protecting per-thread active stream budget stacks
        Mutex m_budget_lock();

        #! Per-thread active stream budget stacks (keyed by string(gettid()))
        hash<string, list<hash<auto>>> m_active_budgets();
    }

    #! Returns the codec name
    /** @return \c "cbor"
    */
    string name() {
        return "cbor";
    }

    #! Serializes a value to CBOR binary
    /** @param value the value to serialize
        @return the CBOR-encoded binary data
    */
    binary serialize(auto value) {
        return make_cbor(value);
    }

    #! Deserializes CBOR binary data to a Qore value
    /** When called within @ref deserializeStreamFrame(), applies and decrements the active
        thread-scoped cumulative stream budget using parser-reported @ref CborParseStats.

        @param data the CBOR-encoded binary data
        @return the deserialized value

        @throw CBOR-LIMIT-ERROR if the frame or cumulative stream reference budget is exceeded
    */
    auto deserialize(binary data) {
        *hash<auto> ctx = takeActiveBudget();
        if (!exists ctx) {
            return parse_cbor(data);
        }
        int nodes_left = ctx.nodes_left;
        int bytes_left = ctx.bytes_left;
        hash<CborParseStats> stats;
        hash<CborParseOptions> cbor_opts = <CborParseOptions>{
            "max_reference_nodes": nodes_left > 0 ? nodes_left : 1,
            "max_reference_bytes": bytes_left > 0 ? bytes_left : 1,
        };
        auto msg = deserializeWithLimits(data, cbor_opts, \stats);
        int frame_sz = data.size();
        int excess_nodes = stats.total_nodes > frame_sz ? stats.total_nodes - frame_sz : 0;
        int excess_bytes = stats.total_bytes > frame_sz ? stats.total_bytes - frame_sz : 0;
        int charged_nodes = stats.ref_nodes > excess_nodes ? stats.ref_nodes : excess_nodes;
        int charged_bytes = stats.ref_bytes > excess_bytes ? stats.ref_bytes : excess_bytes;
        nodes_left -= charged_nodes;
        bytes_left -= charged_bytes;
        updateActiveBudget(nodes_left, bytes_left, True);
        if (nodes_left < 0) {
            throw "CBOR-LIMIT-ERROR",
                "CBOR stream cumulative reference node count exceeds limit of 500000";
        }
        if (bytes_left < 0) {
            throw "CBOR-LIMIT-ERROR",
                "CBOR stream cumulative reference byte size exceeds limit of 67108864";
        }
        return msg;
    }

    #! Deserializes CBOR binary data with explicit parse limits and optional parser statistics
    /** @param data the CBOR-encoded binary data
        @param options optional @ref CborParseOptions
        @param stats optional output reference receiving @ref CborParseStats from the parser
        @return the deserialized value

        @since Connect 1.12
    */
    auto deserializeWithLimits(binary data, *hash<CborParseOptions> options,
            *reference<hash<CborParseStats>> stats) {
        return parse_cbor(data, options, \stats);
    }

    #! Deserializes a CBOR frame within a multi-message stream using the shared cumulative budget
    /** Sets the remaining cumulative budget for the current thread and invokes @ref deserialize(),
        which applies and decrements \c cbor_nodes_left and \c cbor_bytes_left using
        parser-reported @ref CborParseStats.  Per-frame decoded node/byte counts exceeding the
        frame size (including arbitrary-precision numbers counted in decimal digits) also count
        against the cumulative budget.

        Because dispatch goes through @ref deserialize(), subclasses that override
        \c deserialize(binary) automatically run their override, while subclasses that only
        override other methods (such as @ref name() or an overloaded \c deserialize() signature)
        continue to enforce the cumulative budget without requiring reflection.  If a subclass
        overrides \c deserialize(binary) without calling @ref CborConnectCodec::deserialize(),
        each frame's byte size is deducted from \c cbor_bytes_left after the call and raises
        \c CBOR-LIMIT-ERROR if the remaining budget falls below 0, capping cumulative frame
        bytes at 64 MiB per stream body; Connect cannot limit what a custom parser allocates
        internally for a frame.  A subclass that needs its own stream-budget policy can override
        @ref deserializeStreamFrame() directly.

        @param data the CBOR-encoded binary frame payload
        @param budget mutable shared budget hash containing \c cbor_nodes_left and \c cbor_bytes_left
        @return the deserialized value

        @throw CBOR-LIMIT-ERROR if the frame or cumulative stream reference budget is exceeded

        @since Connect 1.12
    */
    auto deserializeStreamFrame(binary data, reference<hash<auto>> budget) {
        string tid = string(gettid());
        hash<auto> ctx = {
            "nodes_left": budget.cbor_nodes_left ?? 500000,
            "bytes_left": budget.cbor_bytes_left ?? (64 * 1024 * 1024),
            "used": False,
        };
        {
            AutoLock al(m_budget_lock);
            if (!exists m_active_budgets{tid}) {
                m_active_budgets{tid} = (ctx,);
            } else {
                push m_active_budgets{tid}, ctx;
            }
        }
        bool custom_over = False;
        auto rv;
        {
            on_exit {
                hash<auto> done;
                {
                    AutoLock al(m_budget_lock);
                    done = pop m_active_budgets{tid};
                    if (!m_active_budgets{tid}) {
                        remove m_active_budgets{tid};
                    }
                }
                if (!done.used) {
                    done.bytes_left -= data.size();
                    if (done.bytes_left < 0) {
                        custom_over = True;
                    }
                }
                budget.cbor_nodes_left = done.nodes_left;
                budget.cbor_bytes_left = done.bytes_left;
            }
            rv = deserialize(data);
        }
        if (custom_over) {
            throw "CBOR-LIMIT-ERROR",
                "CBOR stream cumulative frame byte size exceeds limit of 67108864";
        }
        return rv;
    }

    private:internal *hash<auto> takeActiveBudget() {
        string tid = string(gettid());
        AutoLock al(m_budget_lock);
        if (!exists m_active_budgets{tid} || !m_active_budgets{tid}.size()) {
            return NOTHING;
        }
        return m_active_budgets{tid}[m_active_budgets{tid}.size() - 1];
    }

    private:internal updateActiveBudget(int nodes_left, int bytes_left, bool used) {
        string tid = string(gettid());
        AutoLock al(m_budget_lock);
        if (exists m_active_budgets{tid} && m_active_budgets{tid}.size()) {
            int idx = m_active_budgets{tid}.size() - 1;
            m_active_budgets{tid}[idx].nodes_left = nodes_left;
            m_active_budgets{tid}[idx].bytes_left = bytes_left;
            m_active_budgets{tid}[idx].used = used;
        }
    }
}

} # namespace Connect
