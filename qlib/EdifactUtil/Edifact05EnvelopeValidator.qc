# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Edifact05EnvelopeValidator.qc Streaming EDIFACT scanner, limit enforcer, and envelope validator

/*  Edifact05EnvelopeValidator.qc Copyright 2026 Qore Technologies, s.r.o.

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

#! The EdifactUtil namespace contains all the definitions in the EdifactUtil module
public namespace EdifactUtil {
    #! Compact parsed segment without raw string duplication to bound memory expansion
    public hashdecl EdifactValidatedSegment {
        #! 3-letter uppercase segment tag
        string tag;
        #! Parsed data elements (each element is a list of component strings)
        list<list<string>> data_elements;
        #! 1-based segment index within its message (or interchange for service segments)
        int segment_number;
    }

    #! Validated message container produced by EdifactEnvelopeValidator
    public hashdecl EdifactValidatedMessage {
        #! 1-based message index within the interchange
        int message_index;
        #! Message reference from UNH DE 0062
        string message_reference;
        #! Message type (UNH S009/0065)
        string message_type;
        #! Message version (UNH S009/0052)
        string message_version;
        #! Message release (UNH S009/0054)
        string message_release;
        #! Controlling agency (UNH S009/0051)
        string controlling_agency;
        #! Association assigned code (UNH S009/0057)
        *string association_code;
        #! Business segments between UNH and UNT
        list<hash<EdifactValidatedSegment>> segments;
    }

    #! Validated interchange container produced by EdifactEnvelopeValidator
    public hashdecl EdifactValidatedInterchange {
        #! Active delimiters (from UNA, explicit option, or UN/EDIFACT defaults)
        hash<EdifactDelimiterInfo> delimiters;
        #! Syntax identifier from UNB S001/0001 (UNOA, UNOB, or UNOC)
        string syntax_identifier;
        #! Syntax version from UNB S001/0002 (must be "3")
        string syntax_version;
        #! Interchange sender identifier (UNB S002/0004)
        string sender_id;
        #! Interchange sender qualifier (UNB S002/0007)
        *string sender_qualifier;
        #! Interchange recipient identifier (UNB S003/0010)
        string recipient_id;
        #! Interchange recipient qualifier (UNB S003/0007)
        *string recipient_qualifier;
        #! Interchange control reference (UNB 0020)
        string control_reference;
        #! Preparation timestamp (UNB S004)
        *date prepared_at;
        #! Test indicator flag (True when UNB 0035 == "1")
        bool test_indicator = False;
        #! Validated messages in wire order
        list<hash<EdifactValidatedMessage>> messages;
        #! Total encoded input bytes scanned
        int input_bytes = 0;
        #! Total segments scanned
        int total_segments = 0;
        #! Total decoded elements and components (including empty repeats)
        int decoded_elements = 0;
    }

    #! Streaming EDIFACT scanner, limit enforcer, and envelope validator for profile eancom-2002-s3-d01b
    /** Validates the complete interchange envelope (optional UNA, UNB..UNH..UNT..UNZ, EOF) while
        enforcing streaming byte limits, segment/message/element limits, character set rules,
        cancellation checks, and error privacy (position and field only, never raw element values).
    */
    public class EdifactEnvelopeValidator {
        public {
            #! Default streaming read chunk size in bytes
            const DefaultChunkSize = 16384;

            #! Maximum streaming read chunk size in bytes (64 KiB)
            const MaxChunkSize = 65536;

            #! Check thread cancellation every N segments
            const CancelCheckInterval = 1000;

            #! Allowed syntax identifiers in profile eancom-2002-s3-d01b
            const SupportedSyntaxIdentifiers = {
                "UNOA": "ASCII",
                "UNOB": "ASCII",
                "UNOC": "ISO-8859-1",
            };
        }

        private {
            hash<EdifactReadLimits> limits;
            *hash<EdifactDelimiterInfo> explicit_delimiters;
            *string explicit_encoding;
            *string encoding_errors;
            bool accept_test = False;
            TimeZone tz;
            int chunk_size = DefaultChunkSize;
            *EdifactSchema schema;
        }

        #! Creates a new envelope validator with the given options
        /** @param opts optional hash supporting:
            - \c limits: @ref EdifactReadLimits overrides (never above hard caps)
            - \c delimiters: @ref EdifactDelimiterInfo defaults when UNA is absent
            - \c encoding: optional explicit character encoding override
            - \c encoding_errors: optional encoding error policy (\c "raise", \c "latin1", \c "keep")
            - \c accept_test: if @ref True, allow interchanges with UNB DE 0035 = "1" (default @ref False)
            - \c timezone: IANA timezone name for dates without a timezone (default \c "UTC")
            - \c schema_release: optional EDIFACT directory release to validate strictly via EdifactSchemaRegistry
            - \c schema_dir: optional EDIFACT directory flat-file path used with \c schema_release
            - \c chunk_size: optional positive chunk size for streaming reads (default 16384)
        */
        constructor(*hash<auto> opts) {
            limits = resolveLimits(opts.limits);
            if (exists opts.delimiters) {
                hash<EdifactDelimiterInfo> d = cast<hash<EdifactDelimiterInfo>>(opts.delimiters);
                validateDelimiterInfo(d);
                explicit_delimiters = d;
            }
            if (exists opts.encoding && opts.encoding.val()) {
                explicit_encoding = string(opts.encoding);
            }
            if (exists opts.encoding_errors && opts.encoding_errors.val()) {
                encoding_errors = string(opts.encoding_errors);
            }
            if (exists opts.accept_test) {
                accept_test = parse_boolean(opts.accept_test);
            }
            string tz_name = (exists opts.timezone && opts.timezone.val()) ? string(opts.timezone) : "UTC";
            try {
                tz = new TimeZone(tz_name);
            } catch (hash<ExceptionInfo> ex) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("invalid timezone option: %s", ex.desc);
            }
            if (exists opts.chunk_size) {
                int cs = int(opts.chunk_size);
                if (cs <= 0) {
                    throw "EDIFACT-LIMIT-ERROR", "chunk_size must be positive";
                }
                chunk_size = min(cs, MaxChunkSize);
            }
            if (exists opts.schema_release && opts.schema_release.val()) {
                hash<auto!> reg_opts = {
                    "loader_opts": {"strict": True},
                };
                if (exists opts.schema_dir && opts.schema_dir.val()) {
                    reg_opts.dir = string(opts.schema_dir);
                    reg_opts.skip_cache_read = True;
                    reg_opts.reload = True;
                }
                schema = EdifactSchemaRegistry::loadRelease(string(opts.schema_release), reg_opts);
            } else if (exists opts.schema_dir && opts.schema_dir.val()) {
                throw "EDIFACT-DIR-ERROR", "schema_release must be specified when schema_dir is provided";
            }
        }

        #! Returns the resolved limits
        hash<EdifactReadLimits> getLimits() {
            return limits;
        }

        #! Returns the configured TimeZone
        TimeZone getTimeZone() {
            return tz;
        }

        #! Returns the optional loaded EdifactSchema if schema_release was configured
        *EdifactSchema getSchema() {
            return schema;
        }

        #! Resolves and validates limits, enforcing non-raisable hard caps
        static hash<EdifactReadLimits> resolveLimits(*hash<auto> raw) {
            hash<EdifactReadLimits> res();
            if (!raw) {
                return res;
            }
            res.max_input_bytes = checkLimit("max_input_bytes", raw.max_input_bytes,
                DefaultMaxInputBytes, HardMaxInputBytes);
            res.max_segment_bytes = checkLimit("max_segment_bytes", raw.max_segment_bytes,
                DefaultMaxSegmentBytes, HardMaxSegmentBytes);
            res.max_segments = checkLimit("max_segments", raw.max_segments,
                DefaultMaxSegments, HardMaxSegments);
            res.max_messages = checkLimit("max_messages", raw.max_messages,
                DefaultMaxMessages, HardMaxMessages);
            res.max_lines_per_message = checkLimit("max_lines_per_message", raw.max_lines_per_message,
                DefaultMaxLinesPerMessage, HardMaxLinesPerMessage);
            res.max_decoded_elements = checkLimit("max_decoded_elements", raw.max_decoded_elements,
                DefaultMaxDecodedElements, HardMaxDecodedElements);
            return res;
        }

        #! Validates a single limit against its hard cap (cannot be raised by any caller, including sandboxed code)
        private static int checkLimit(string name, auto val, int def_val, int hard_cap) {
            if (!exists val) {
                return def_val;
            }
            int v = int(val);
            if (v <= 0) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("limit %s must be positive", name);
            }
            if (v > hard_cap) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("limit %s exceeds hard cap of %d", name, hard_cap);
            }
            return v;
        }

        #! Validates an EdifactDelimiterInfo hash
        static validateDelimiterInfo(hash<EdifactDelimiterInfo> info) {
            list<string> chars = (
                info.component_separator,
                info.element_separator,
                info.decimal_notation,
                info.release_character,
                info.segment_terminator,
            );
            list<string> names = (
                "component_separator",
                "element_separator",
                "decimal_notation",
                "release_character",
                "segment_terminator",
            );
            hash<string, bool> seen;
            for (int i = 0; i < chars.size(); ++i) {
                string c = chars[i];
                if (c.size() != 1) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("delimiter %s must be a single ASCII character",
                        names[i]);
                }
                int code = ord(c);
                if (code < 0x21 || code >= 0x7F) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("delimiter %s must be a printable ASCII character",
                        names[i]);
                }
                if (seen{c}) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("delimiter %s conflicts with another delimiter",
                        names[i]);
                }
                seen{c} = True;
            }
            if (info.decimal_notation != "." && info.decimal_notation != ",") {
                throw "EDIFACT-ENVELOPE-ERROR", "delimiter decimal_notation must be '.' or ','";
            }
        }

        #! Validates an EDIFACT interchange from a string without copying into a full binary buffer
        hash<EdifactValidatedInterchange> validateString(string data, *object kept) {
            # Enforce max_input_bytes on encoded byte length before scanning
            if (data.size() > limits.max_input_bytes) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("input exceeds max_input_bytes limit (%d bytes) at byte %d",
                    limits.max_input_bytes, data.size());
            }
            bool input_is_utf8_string = !exists explicit_encoding && data.encoding() == "UTF-8";
            StringInputStream sis(data);
            return validateStream(sis, input_is_utf8_string, kept);
        }

        #! Validates an EDIFACT interchange from binary data
        hash<EdifactValidatedInterchange> validateBinary(binary data, *object kept) {
            if (data.size() > limits.max_input_bytes) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("input exceeds max_input_bytes limit (%d bytes) at byte %d",
                    limits.max_input_bytes, data.size());
            }
            BinaryInputStream bis(data);
            return validateStream(bis, False, kept);
        }

        #! Validates an EDIFACT interchange from a streaming InputStream
        hash<EdifactValidatedInterchange> validateStream(Qore::InputStream is, bool input_is_utf8_string = False,
                *object kept) {
            hash<EdifactDelimiterInfo> delim = explicit_delimiters ?? <EdifactDelimiterInfo>{};
            int comp_b = ord(delim.component_separator);
            int elem_b = ord(delim.element_separator);
            int rel_b = ord(delim.release_character);
            int term_b = ord(delim.segment_terminator);

            # Streaming state
            int total_bytes = 0;
            int total_decoded_bytes = 0;
            bool header_resolved = False;
            binary prefix_buf = binary();

            # Segment scanner state (persisted across chunk boundaries)
            binary seg_buf = binary();
            bool escaped = False;
            int total_segments = 0;
            int decoded_elements = 0;

            # Envelope state machine: 0=BeforeUnb, 1=InInterchange, 2=InMessage, 3=AfterUnz
            int state = 0;
            *string syntax_id;
            *string syntax_ver;
            *string active_encoding;
            string sender_id = "";
            *string sender_qual;
            string recipient_id = "";
            *string recipient_qual;
            string control_ref = "";
            *date prepared_at;
            bool test_ind = False;

            list<hash<EdifactValidatedMessage>> messages = ();
            hash<string, bool> seen_msg_refs;
            *hash<EdifactValidatedMessage> cur_msg;
            int cur_msg_seg_count = 0;
            int cur_msg_lines = 0;

            code processSegmentBytes = sub (binary raw_seg) {
                ++total_segments;
                if (total_segments > limits.max_segments) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("segment %d (at byte %d): interchange exceeds max_segments "
                        "limit (%d)", total_segments, total_bytes, limits.max_segments);
                }
                if ((total_segments % CancelCheckInterval) == 0 && thread_cancelled()) {
                    throw "THREAD-CANCELLED", "EDIFACT interchange parsing cancelled";
                }

                # Determine decoding encoding: UNB is always ASCII-compatible
                string seg_text;
                if (state == 0) {
                    # First segment must be UNB (ASCII service segment)
                    seg_text = decodeSegmentBytes(raw_seg, "ASCII", input_is_utf8_string, total_segments,
                        total_bytes, \total_decoded_bytes);
                    validateSyntaxRepertoire(seg_text, "UNOB", sprintf("segment %d", total_segments));
                } else {
                    seg_text = decodeSegmentBytes(raw_seg, active_encoding, input_is_utf8_string, total_segments,
                        total_bytes, \total_decoded_bytes);
                    # Enforce syntax repertoire strictly unless caller provided an explicit encoding override
                    if (!exists explicit_encoding) {
                        validateSyntaxRepertoire(seg_text, syntax_id, sprintf("segment %d", total_segments));
                    }
                }
                if (kept) {
                    kept.add(seg_text.size());
                }

                # Do NOT trim seg_text before resolving release characters (escaped trailing spaces like "hi? '" are valid)
                if (seg_text.empty()) {
                    return;
                }

                if (state == 3) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (at byte %d): unexpected data after UNZ "
                        "interchange trailer", total_segments, total_bytes);
                }

                hash<EdifactValidatedSegment> seg = decodeSegment(seg_text, delim, total_segments,
                    \decoded_elements);

                if (state == 0) {
                    if (seg.tag != UnbSegmentTag) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d: expected UNB interchange header",
                            total_segments);
                    }
                    # Parse and validate UNB
                    if (seg.data_elements.size() < 5) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNB): missing mandatory UNB elements",
                            total_segments);
                    }
                    # S001: syntax identifier and version
                    syntax_id = seg.data_elements[0].size() > 0 ? seg.data_elements[0][0] : "";
                    syntax_ver = seg.data_elements[0].size() > 1 ? seg.data_elements[0][1] : "";
                    if (!SupportedSyntaxIdentifiers{syntax_id}) {
                        throw "EDIFACT-PROFILE-ERROR", sprintf("segment %d (UNB): unsupported syntax identifier; "
                            "profile eancom-2002-s3-d01b supports UNOA, UNOB, and UNOC only", total_segments);
                    }
                    if (syntax_ver != "3") {
                        throw "EDIFACT-PROFILE-ERROR", sprintf("segment %d (UNB): unsupported syntax version; "
                            "profile eancom-2002-s3-d01b requires syntax version 3", total_segments);
                    }
                    active_encoding = explicit_encoding ?? SupportedSyntaxIdentifiers{syntax_id};
                    if (!exists explicit_encoding) {
                        validateSyntaxRepertoire(seg_text, syntax_id, sprintf("segment %d (UNB)", total_segments));
                    }

                    # S002: sender
                    sender_id = seg.data_elements[1].size() > 0 ? seg.data_elements[1][0] : "";
                    sender_qual = (seg.data_elements[1].size() > 1 && seg.data_elements[1][1].val())
                        ? seg.data_elements[1][1] : NOTHING;
                    if (!sender_id.val()) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNB): missing interchange sender ID",
                            total_segments);
                    }

                    # S003: recipient
                    recipient_id = seg.data_elements[2].size() > 0 ? seg.data_elements[2][0] : "";
                    recipient_qual = (seg.data_elements[2].size() > 1 && seg.data_elements[2][1].val())
                        ? seg.data_elements[2][1] : NOTHING;
                    if (!recipient_id.val()) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNB): missing interchange recipient ID",
                            total_segments);
                    }

                    # S004: date/time of preparation
                    if (seg.data_elements[3].size() >= 2 && seg.data_elements[3][0].val()
                        && seg.data_elements[3][1].val()) {
                        prepared_at = parseUnbDateTime(seg.data_elements[3][0], seg.data_elements[3][1], tz,
                            sprintf("segment %d (UNB), field prepared_at", total_segments));
                    }

                    # DE 0020: interchange control reference
                    control_ref = seg.data_elements[4].size() > 0 ? seg.data_elements[4][0] : "";
                    if (!control_ref.val()) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNB): missing interchange control "
                            "reference", total_segments);
                    }

                    # DE 0035: test indicator (element index 10)
                    if (seg.data_elements.size() > 10 && seg.data_elements[10].size() > 0
                        && seg.data_elements[10][0].val()) {
                        string ti = seg.data_elements[10][0];
                        if (ti == "1") {
                            if (!accept_test) {
                                throw "EDIFACT-ENVELOPE-ERROR", "this is a test interchange (UNB DE 0035 = 1); "
                                    "set option accept_test to True to read it";
                            }
                            test_ind = True;
                        } else {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNB), field test_indicator: "
                                "invalid test indicator", total_segments);
                        }
                    }

                    state = 1;
                    return;
                }

                if (state == 1) {
                    if (seg.tag == EdifactServiceSegment::UNG || seg.tag == EdifactServiceSegment::UNE) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (%s): functional groups (UNG/UNE) are "
                            "not supported in profile eancom-2002-s3-d01b", total_segments, seg.tag);
                    }
                    if (seg.tag == UnbSegmentTag) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNB): duplicate UNB interchange header",
                            total_segments);
                    }
                    if (seg.tag == UnhSegmentTag) {
                        if (messages.size() >= limits.max_messages) {
                            throw "EDIFACT-LIMIT-ERROR", sprintf("segment %d (UNH): interchange exceeds max_messages "
                                "limit (%d)", total_segments, limits.max_messages);
                        }
                        if (seg.data_elements.size() < 2) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNH): missing mandatory UNH elements",
                                total_segments);
                        }
                        string mref = seg.data_elements[0].size() > 0 ? seg.data_elements[0][0] : "";
                        if (!mref.val()) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNH): missing message reference",
                                total_segments);
                        }
                        if (seen_msg_refs{mref}) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("message %d, segment %d (UNH): duplicate message "
                                "reference within interchange", messages.size() + 1, total_segments);
                        }
                        seen_msg_refs{mref} = True;
                        list<string> s009 = seg.data_elements[1];
                        cur_msg = <EdifactValidatedMessage>{
                            "message_index": messages.size() + 1,
                            "message_reference": mref,
                            "message_type": s009.size() > 0 ? s009[0] : "",
                            "message_version": s009.size() > 1 ? s009[1] : "",
                            "message_release": s009.size() > 2 ? s009[2] : "",
                            "controlling_agency": s009.size() > 3 ? s009[3] : "",
                            "association_code": (s009.size() > 4 && s009[4].val()) ? s009[4] : NOTHING,
                            "segments": (),
                        };
                        cur_msg_seg_count = 1;
                        cur_msg_lines = 0;
                        state = 2;
                        return;
                    }
                    if (seg.tag == UnzSegmentTag) {
                        if (seg.data_elements.size() < 2) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNZ): missing mandatory UNZ elements",
                                total_segments);
                        }
                        string cnt_str = seg.data_elements[0].size() > 0 ? seg.data_elements[0][0] : "";
                        string zref = seg.data_elements[1].size() > 0 ? seg.data_elements[1][0] : "";
                        if (cnt_str !~ /^[0-9]+$/) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNZ), field message_count: "
                                "invalid integer count", total_segments);
                        }
                        int zcnt = cnt_str.toInt();
                        if (zcnt <= 0) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNZ), field message_count: "
                                "interchange must contain at least one message", total_segments);
                        }
                        if (zcnt != messages.size()) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNZ), field message_count: "
                                "UNZ count (%d) does not match actual message count (%d)", total_segments, zcnt,
                                messages.size());
                        }
                        if (zref != control_ref) {
                            throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (UNZ), field control_reference: "
                                "UNZ control reference does not match UNB control reference", total_segments);
                        }
                        state = 3;
                        return;
                    }
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (%s): unexpected segment outside UNH..UNT "
                        "message envelope", total_segments, seg.tag);
                }

                # state == 2 (InMessage)
                ++cur_msg_seg_count;
                if (seg.tag == UntSegmentTag) {
                    if (seg.data_elements.size() < 2) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("message %d, segment %d (UNT): missing mandatory "
                            "UNT elements", cur_msg.message_index, cur_msg_seg_count);
                    }
                    string cnt_str = seg.data_elements[0].size() > 0 ? seg.data_elements[0][0] : "";
                    string tref = seg.data_elements[1].size() > 0 ? seg.data_elements[1][0] : "";
                    if (cnt_str !~ /^[0-9]+$/) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("message %d, segment %d (UNT), field segment_count: "
                            "invalid integer count", cur_msg.message_index, cur_msg_seg_count);
                    }
                    int tcnt = cnt_str.toInt();
                    if (tcnt != cur_msg_seg_count) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("message %d, segment %d (UNT), field segment_count: "
                            "UNT count (%d) does not match actual segment count (%d)", cur_msg.message_index,
                            cur_msg_seg_count, tcnt, cur_msg_seg_count);
                    }
                    if (tref != cur_msg.message_reference) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("message %d, segment %d (UNT), field "
                            "message_reference: UNT message reference does not match UNH", cur_msg.message_index,
                            cur_msg_seg_count);
                    }
                    push messages, cur_msg;
                    cur_msg = NOTHING;
                    state = 1;
                    return;
                }
                if (seg.tag == UnhSegmentTag || seg.tag == UnbSegmentTag || seg.tag == UnzSegmentTag
                    || seg.tag == EdifactServiceSegment::UNG || seg.tag == EdifactServiceSegment::UNE) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("message %d, segment %d (%s): unexpected service segment "
                        "inside message", cur_msg.message_index, cur_msg_seg_count, seg.tag);
                }
                if (seg.tag == "LIN") {
                    ++cur_msg_lines;
                    if (cur_msg_lines > limits.max_lines_per_message) {
                        throw "EDIFACT-LIMIT-ERROR", sprintf("message %d, segment %d (LIN): exceeds "
                            "max_lines_per_message limit (%d)", cur_msg.message_index, cur_msg_seg_count,
                            limits.max_lines_per_message);
                    }
                }
                seg.segment_number = cur_msg_seg_count;
                push cur_msg.segments, seg;
            };

            code scanChunk = sub (binary chunk) {
                int len = chunk.size();
                int run_start = -1;

                code flushRun = sub (int end_idx) {
                    if (run_start < 0 || end_idx <= run_start) {
                        run_start = -1;
                        return;
                    }
                    int add_len = end_idx - run_start;
                    if (seg_buf.size() + add_len > limits.max_segment_bytes) {
                        throw "EDIFACT-LIMIT-ERROR", sprintf("segment %d (at byte %d) exceeds max_segment_bytes limit "
                            "(%d bytes)", total_segments + 1, total_bytes, limits.max_segment_bytes);
                    }
                    seg_buf += chunk.substr(run_start, add_len);
                    run_start = -1;
                };

                for (int i = 0; i < len; ++i) {
                    int b = chunk[i];
                    if (escaped) {
                        if (run_start < 0) {
                            run_start = i;
                        }
                        escaped = False;
                        continue;
                    }
                    if (b == rel_b) {
                        if (run_start < 0) {
                            run_start = i;
                        }
                        escaped = True;
                        continue;
                    }
                    if (b == term_b) {
                        flushRun(i);
                        if (seg_buf.size() > 0) {
                            processSegmentBytes(seg_buf);
                            seg_buf = binary();
                        }
                        continue;
                    }
                    # Skip CR/LF between or inside segments (standard EDIFACT formatting)
                    if (b == 0x0A || b == 0x0D) {
                        flushRun(i);
                        continue;
                    }
                    # Skip leading whitespace before segment start
                    if (seg_buf.size() == 0 && run_start < 0 && (b == 0x20 || b == 0x09)) {
                        continue;
                    }
                    if (run_start < 0) {
                        run_start = i;
                    }
                    if (seg_buf.size() + (i - run_start + 1) > limits.max_segment_bytes) {
                        throw "EDIFACT-LIMIT-ERROR", sprintf("segment %d (at byte %d) exceeds max_segment_bytes limit "
                            "(%d bytes)", total_segments + 1, total_bytes, limits.max_segment_bytes);
                    }
                }
                flushRun(len);
            };

            # Read stream in bounded chunks (never requesting more than min(chunk_size, remaining + 1))
            while (True) {
                int remaining = limits.max_input_bytes - total_bytes;
                int to_read = min(chunk_size, remaining + 1);
                *binary chunk = is.read(to_read);
                if (!exists chunk || chunk.size() == 0) {
                    break;
                }
                total_bytes += chunk.size();
                if (total_bytes > limits.max_input_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("input exceeds max_input_bytes limit (%d bytes) at byte %d",
                        limits.max_input_bytes, total_bytes);
                }

                if (!header_resolved) {
                    # Append to prefix buffer while stripping leading ASCII whitespace before UNA/UNB
                    int start = 0;
                    if (prefix_buf.size() == 0) {
                        while (start < chunk.size() && (chunk[start] == 0x20 || chunk[start] == 0x09
                            || chunk[start] == 0x0A || chunk[start] == 0x0D)) {
                            ++start;
                        }
                    }
                    if (start < chunk.size()) {
                        prefix_buf += start > 0 ? chunk.substr(start) : chunk;
                    }
                    if (prefix_buf.size() < 9) {
                        continue;
                    }
                    header_resolved = True;
                    binary rest = resolveHeaderPrefix(prefix_buf, \delim);
                    comp_b = ord(delim.component_separator);
                    elem_b = ord(delim.element_separator);
                    rel_b = ord(delim.release_character);
                    term_b = ord(delim.segment_terminator);
                    prefix_buf = binary();
                    if (rest.size() > 0) {
                        scanChunk(rest);
                    }
                } else {
                    scanChunk(chunk);
                }
            }

            if (!header_resolved) {
                if (prefix_buf.size() == 0) {
                    throw "EDIFACT-ENVELOPE-ERROR", "empty EDIFACT input at byte 0";
                }
                binary rest = resolveHeaderPrefix(prefix_buf, \delim);
                comp_b = ord(delim.component_separator);
                elem_b = ord(delim.element_separator);
                rel_b = ord(delim.release_character);
                term_b = ord(delim.segment_terminator);
                prefix_buf = binary();
                if (rest.size() > 0) {
                    scanChunk(rest);
                }
            }

            if (escaped) {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("trailing unescaped release character at end of input "
                    "(segment %d, byte %d)", total_segments + 1, total_bytes);
            }
            if (seg_buf.size() > 0) {
                if (state == 3) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("unexpected trailing data after UNZ interchange trailer "
                        "at byte %d", total_bytes);
                }
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("unterminated segment at end of input (segment %d, byte %d)",
                    total_segments + 1, total_bytes);
            }
            if (state == 0) {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("missing UNB interchange header at byte %d", total_bytes);
            }
            if (state == 2) {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("message %d: missing UNT message trailer at end of input "
                    "(segment %d, byte %d)", cur_msg.message_index, total_segments, total_bytes);
            }
            if (state != 3) {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("missing UNZ interchange trailer at end of input (segment %d, "
                    "byte %d)", total_segments, total_bytes);
            }

            return <EdifactValidatedInterchange>{
                "delimiters": delim,
                "syntax_identifier": syntax_id,
                "syntax_version": syntax_ver,
                "sender_id": sender_id,
                "sender_qualifier": sender_qual,
                "recipient_id": recipient_id,
                "recipient_qualifier": recipient_qual,
                "control_reference": control_ref,
                "prepared_at": prepared_at,
                "test_indicator": test_ind,
                "messages": messages,
                "input_bytes": total_bytes,
                "total_segments": total_segments,
                "decoded_elements": decoded_elements,
            };
        }

        #! Inspects opening bytes for non-EDIFACT profiles (X12/TRADACOMS) and optional UNA segment
        private binary resolveHeaderPrefix(binary prefix, reference<hash<EdifactDelimiterInfo>> delim) {
            if (prefix.size() >= 3) {
                string tag3 = binary_to_string(prefix.substr(0, 3), "ISO-8859-1");
                if (tag3 == "ISA") {
                    throw "EDIFACT-PROFILE-ERROR", "X12 interchanges are not supported; only profile "
                        "eancom-2002-s3-d01b (UN/EDIFACT D.01B S3) is supported";
                }
                if (tag3 == "STX") {
                    throw "EDIFACT-PROFILE-ERROR", "TRADACOMS interchanges are not supported; only profile "
                        "eancom-2002-s3-d01b (UN/EDIFACT D.01B S3) is supported";
                }
                if (tag3 == UnaSegmentTag) {
                    if (prefix.size() < 9) {
                        throw "EDIFACT-ENVELOPE-ERROR", "UNA segment is truncated (expected 9 characters)";
                    }
                    # Validate reserved position (byte 7) is printable ASCII (typically space 0x20)
                    int res_b = prefix[7];
                    if (res_b < 0x20 || res_b >= 0x7F) {
                        throw "EDIFACT-ENVELOPE-ERROR", "UNA segment contains control character in reserved position";
                    }
                    hash<EdifactDelimiterInfo> una_delim = <EdifactDelimiterInfo>{
                        "component_separator": chr(prefix[3]),
                        "element_separator": chr(prefix[4]),
                        "decimal_notation": chr(prefix[5]),
                        "release_character": chr(prefix[6]),
                        "segment_terminator": chr(prefix[8]),
                    };
                    validateDelimiterInfo(una_delim);
                    delim = una_delim;
                    return prefix.size() > 9 ? prefix.substr(9) : binary();
                }
            }
            return prefix;
        }

        #! Decodes raw segment bytes to UTF-8 string while enforcing per-segment and interchange decoded-text byte limits
        private string decodeSegmentBytes(binary raw_seg, string target_encoding, bool input_is_utf8_string,
                int seg_num, int byte_pos, reference<int> total_decoded_bytes) {
            string ctx = sprintf("segment %d (at byte %d)", seg_num, byte_pos);
            if (input_is_utf8_string) {
                int dec_len = raw_seg.size();
                if (dec_len > limits.max_segment_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_segment_bytes limit (%d bytes)",
                        ctx, limits.max_segment_bytes);
                }
                if (total_decoded_bytes + dec_len > limits.max_input_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_input_bytes limit (%d bytes)",
                        ctx, limits.max_input_bytes);
                }
                total_decoded_bytes += dec_len;
                return binary_to_string(raw_seg, "UTF-8");
            }
            if (target_encoding == "ASCII") {
                int dec_len = raw_seg.size();
                for (int i = 0; i < dec_len; ++i) {
                    int b = raw_seg[i];
                    if (b < 0x20 || b >= 0x7F) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("%s: byte outside ASCII syntax level", ctx);
                    }
                }
                if (dec_len > limits.max_segment_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_segment_bytes limit (%d bytes)",
                        ctx, limits.max_segment_bytes);
                }
                if (total_decoded_bytes + dec_len > limits.max_input_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_input_bytes limit (%d bytes)",
                        ctx, limits.max_input_bytes);
                }
                total_decoded_bytes += dec_len;
                return binary_to_string(raw_seg, "UTF-8");
            }
            if (target_encoding == "ISO-8859-1") {
                # Count exact UTF-8 decoded byte length BEFORE allocating the decoded string
                int dec_len = 0;
                for (int i = 0; i < raw_seg.size(); ++i) {
                    int b = raw_seg[i];
                    if (b < 0x20 || (b >= 0x7F && b <= 0x9F)) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("%s: control byte not allowed in ISO-8859-1 (UNOC)",
                            ctx);
                    }
                    dec_len += (b >= 0x80) ? 2 : 1;
                    if (dec_len > limits.max_segment_bytes) {
                        throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_segment_bytes limit "
                            "(%d bytes)", ctx, limits.max_segment_bytes);
                    }
                    if (total_decoded_bytes + dec_len > limits.max_input_bytes) {
                        throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_input_bytes limit "
                            "(%d bytes)", ctx, limits.max_input_bytes);
                    }
                }
                total_decoded_bytes += dec_len;
                return convert_encoding(binary_to_string(raw_seg, "ISO-8859-1"), "UTF-8");
            }
            # Explicit non-default encoding: read in bounded chunks and check decoded UTF-8 byte count before keeping
            StreamReader sr(new BinaryInputStream(raw_seg), target_encoding, encoding_errors);
            list<string> chunks = ();
            int seg_dec_bytes = 0;
            while (True) {
                int rem_seg = limits.max_segment_bytes - seg_dec_bytes;
                int rem_tot = limits.max_input_bytes - total_decoded_bytes - seg_dec_bytes;
                int rem = min(rem_seg, rem_tot);
                int to_read = min(4096, max(1, rem + 1));
                *string piece = sr.readString(to_read);
                if (!exists piece || piece.empty()) {
                    break;
                }
                string utf8_piece = piece.encoding() == "UTF-8" ? piece : convert_encoding(piece, "UTF-8");
                seg_dec_bytes += utf8_piece.size();
                if (seg_dec_bytes > limits.max_segment_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_segment_bytes limit (%d bytes)",
                        ctx, limits.max_segment_bytes);
                }
                if (total_decoded_bytes + seg_dec_bytes > limits.max_input_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("%s: decoded text exceeds max_input_bytes limit (%d bytes)",
                        ctx, limits.max_input_bytes);
                }
                push chunks, utf8_piece;
            }
            total_decoded_bytes += seg_dec_bytes;
            return chunks.size() == 1 ? chunks[0] : chunks.join("");
        }

        #! Enforces UNOA/UNOB/UNOC character repertoire independently after decoding
        private static validateSyntaxRepertoire(string seg_text, string syntax_id, string ctx) {
            # seg_text is already UTF-8 when produced by decodeSegmentBytes(); avoid redundant re-encoding
            binary utf8 = seg_text.encoding() == "UTF-8"
                ? binary(seg_text) : binary(convert_encoding(seg_text, "UTF-8"));
            int n = utf8.size();
            if (syntax_id == "UNOA" || syntax_id == "UNOB") {
                for (int i = 0; i < n; ++i) {
                    int b = utf8[i];
                    if (b < 0x20 || b >= 0x7F) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("%s: character outside ASCII syntax level", ctx);
                    }
                    if (syntax_id == "UNOA" && b >= 0x61 && b <= 0x7A) {
                        throw "EDIFACT-ENVELOPE-ERROR", sprintf("%s: lowercase character not allowed in UNOA syntax",
                            ctx);
                    }
                }
                return;
            }
            # UNOC: ISO-8859-1 printable range (ASCII 0x20..0x7E and U+00A0..U+00FF)
            for (int i = 0; i < n; ++i) {
                int b = utf8[i];
                if (b >= 0x20 && b <= 0x7E) {
                    continue;
                }
                if ((b == 0xC2 || b == 0xC3) && i + 1 < n) {
                    int b2 = utf8[i + 1];
                    if ((b == 0xC2 && b2 >= 0xA0 && b2 <= 0xBF)
                            || (b == 0xC3 && b2 >= 0x80 && b2 <= 0xBF)) {
                        ++i;
                        continue;
                    }
                }
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("%s: character outside ISO-8859-1 (UNOC) character set", ctx);
            }
        }

        #! Parses a decoded UTF-8 segment into tag and elements in O(N) byte time while enforcing max_decoded_elements
        private hash<EdifactValidatedSegment> decodeSegment(string seg_text, hash<EdifactDelimiterInfo> delim,
                int seg_num, reference<int> decoded_elements) {
            binary utf8 = seg_text.encoding() == "UTF-8"
                ? binary(seg_text) : binary(convert_encoding(seg_text, "UTF-8"));
            int n = utf8.size();
            if (n < 3) {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d: segment tag too short", seg_num);
            }
            string tag = binary_to_string(utf8.substr(0, 3), "UTF-8");
            if (tag !~ /^[A-Z]{3}$/) {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d: invalid segment tag", seg_num);
            }

            list<list<string>> data_elems = ();
            if (n > 3) {
                int elem_b = ord(delim.element_separator);
                int comp_b = ord(delim.component_separator);
                int rel_b = ord(delim.release_character);
                if (utf8[3] != elem_b) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (%s): expected element separator after tag",
                        seg_num, tag);
                }
                # Linear-time byte scan slicing literal runs between ASCII delimiters (safe in UTF-8 because all
                # delimiters are < 0x80 and never appear inside multi-byte UTF-8 sequences)
                list<string> cur_comps = ();
                list<string> parts = ();
                int run_start = 4;
                bool esc = False;

                code finishComponent = string sub (int end_idx) {
                    if (parts.empty()) {
                        return end_idx > run_start
                            ? binary_to_string(utf8.substr(run_start, end_idx - run_start), "UTF-8") : "";
                    }
                    if (end_idx > run_start) {
                        push parts, binary_to_string(utf8.substr(run_start, end_idx - run_start), "UTF-8");
                    }
                    string val = parts.join("");
                    parts = ();
                    return val;
                };

                for (int i = 4; i < n; ++i) {
                    int b = utf8[i];
                    if (esc) {
                        esc = False;
                        continue;
                    }
                    if (b == rel_b) {
                        if (i > run_start) {
                            push parts, binary_to_string(utf8.substr(run_start, i - run_start), "UTF-8");
                        }
                        run_start = i + 1;
                        esc = True;
                        continue;
                    }
                    if (b == comp_b) {
                        ++decoded_elements;
                        if (decoded_elements > limits.max_decoded_elements) {
                            throw "EDIFACT-LIMIT-ERROR", sprintf("segment %d (%s): interchange exceeds "
                                "max_decoded_elements limit (%d)", seg_num, tag, limits.max_decoded_elements);
                        }
                        push cur_comps, finishComponent(i);
                        run_start = i + 1;
                        continue;
                    }
                    if (b == elem_b) {
                        ++decoded_elements;
                        if (decoded_elements > limits.max_decoded_elements) {
                            throw "EDIFACT-LIMIT-ERROR", sprintf("segment %d (%s): interchange exceeds "
                                "max_decoded_elements limit (%d)", seg_num, tag, limits.max_decoded_elements);
                        }
                        push cur_comps, finishComponent(i);
                        push data_elems, cur_comps;
                        cur_comps = ();
                        run_start = i + 1;
                        continue;
                    }
                }
                if (esc) {
                    throw "EDIFACT-ENVELOPE-ERROR", sprintf("segment %d (%s): trailing unescaped release character",
                        seg_num, tag);
                }
                ++decoded_elements;
                if (decoded_elements > limits.max_decoded_elements) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("segment %d (%s): interchange exceeds max_decoded_elements "
                        "limit (%d)", seg_num, tag, limits.max_decoded_elements);
                }
                push cur_comps, finishComponent(n);
                push data_elems, cur_comps;
            }

            return <EdifactValidatedSegment>{
                "tag": tag,
                "data_elements": data_elems,
                "segment_number": seg_num,
            };
        }

        #! Parses a decimal number in O(N) byte time using ONLY the active decimal separator (refuses wrong separator even alone)
        static number parseDecimal(string raw, string decimal_char, string ctx, bool allow_negative = False) {
            if (!raw.val()) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("%s: missing decimal value", ctx);
            }
            binary bytes = binary(raw);
            int n = bytes.size();
            int dec_b = ord(decimal_char);
            int wrong_b = decimal_char == "." ? ord(",") : ord(".");
            int start = 0;
            if (bytes[0] == 0x2D) { # '-'
                if (!allow_negative) {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s: negative value is not allowed", ctx);
                }
                start = 1;
            }
            if (start >= n) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("%s: invalid decimal value", ctx);
            }
            bool saw_dec = False;
            bool saw_digit = False;
            for (int i = start; i < n; ++i) {
                int b = bytes[i];
                if (b >= 0x30 && b <= 0x39) {
                    saw_digit = True;
                } else if (b == dec_b) {
                    if (saw_dec) {
                        throw "EDIFACT-ORDERS-ERROR", sprintf("%s: invalid decimal value", ctx);
                    }
                    saw_dec = True;
                } else if (b == wrong_b) {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s: wrong decimal separator (expected '%s')",
                        ctx, decimal_char);
                } else {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s: invalid decimal value", ctx);
                }
            }
            if (!saw_digit) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("%s: invalid decimal value", ctx);
            }
            string norm = (decimal_char == "." || !saw_dec) ? raw : replace(raw, decimal_char, ".");
            return number(norm);
        }

        #! Parses UNB S004 preparation date and time (YYMMDD:HHMM or CCYYMMDD:HHMM)
        static date parseUnbDateTime(string dstr, string tstr, TimeZone tz, string ctx) {
            int y;
            int m;
            int d;
            if (dstr =~ /^[0-9]{6}$/) {
                int yy = dstr.substr(0, 2).toInt();
                y = yy < 70 ? 2000 + yy : 1900 + yy;
                m = dstr.substr(2, 2).toInt();
                d = dstr.substr(4, 2).toInt();
            } else if (dstr =~ /^[0-9]{8}$/) {
                y = dstr.substr(0, 4).toInt();
                m = dstr.substr(4, 2).toInt();
                d = dstr.substr(6, 2).toInt();
            } else {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("%s: invalid preparation date", ctx);
            }
            if (tstr !~ /^[0-9]{4}$/) {
                throw "EDIFACT-ENVELOPE-ERROR", sprintf("%s: invalid preparation time", ctx);
            }
            int hh = tstr.substr(0, 2).toInt();
            int mm = tstr.substr(2, 2).toInt();
            return buildValidatedDate(y, m, d, hh, mm, 0, tz, ctx, "EDIFACT-ENVELOPE-ERROR");
        }

        #! Parses a DTM date/time value according to its format code (102, 203, 204)
        /** Format 102 (CCYYMMDD) constructs midnight in the configured TimeZone so the calendar
            date does not shift across timezones.
            @throw EDIFACT-ORDERS-ERROR the date or time does not match the specified EDIFACT format
        */
        static date parseDtmDate(string raw, *string fmt_code, TimeZone tz, string ctx) {
            string fmt = fmt_code.val() ? fmt_code : "102";
            if (fmt == "102") {
                if (raw !~ /^[0-9]{8}$/) {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s: invalid date value for format 102", ctx);
                }
                return buildValidatedDate(raw.substr(0, 4).toInt(), raw.substr(4, 2).toInt(),
                    raw.substr(6, 2).toInt(), 0, 0, 0, tz, ctx, "EDIFACT-ORDERS-ERROR");
            }
            if (fmt == "203") {
                if (raw !~ /^[0-9]{12}$/) {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s: invalid datetime value for format 203", ctx);
                }
                return buildValidatedDate(raw.substr(0, 4).toInt(), raw.substr(4, 2).toInt(),
                    raw.substr(6, 2).toInt(), raw.substr(8, 2).toInt(), raw.substr(10, 2).toInt(), 0,
                    tz, ctx, "EDIFACT-ORDERS-ERROR");
            }
            if (fmt == "204") {
                if (raw !~ /^[0-9]{14}$/) {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s: invalid datetime value for format 204", ctx);
                }
                return buildValidatedDate(raw.substr(0, 4).toInt(), raw.substr(4, 2).toInt(),
                    raw.substr(6, 2).toInt(), raw.substr(8, 2).toInt(), raw.substr(10, 2).toInt(),
                    raw.substr(12, 2).toInt(), tz, ctx, "EDIFACT-ORDERS-ERROR");
            }
            throw "EDIFACT-ORDERS-ERROR", sprintf("%s: unsupported DTM date format code", ctx);
        }

        #! Validates calendar date/time components and constructs a date in the given TimeZone
        private static date buildValidatedDate(int y, int m, int d, int hh, int mm, int ss, TimeZone tz,
                string ctx, string err_code) {
            if (m < 1 || m > 12 || d < 1 || d > daysInMonth(y, m) || hh < 0 || hh > 23 || mm < 0 || mm > 59
                || ss < 0 || ss > 59) {
                throw err_code, sprintf("%s: invalid calendar date or time", ctx);
            }
            return tz.date(sprintf("%04d-%02d-%02dT%02d:%02d:%02d", y, m, d, hh, mm, ss));
        }

        #! Returns the number of days in the given year and month
        private static int daysInMonth(int y, int m) {
            switch (m) {
                case 2:
                    return ((y % 4 == 0 && y % 100 != 0) || (y % 400 == 0)) ? 29 : 28;
                case 4:
                case 6:
                case 9:
                case 11:
                    return 30;
                default:
                    return 31;
            }
        }
    }
}
