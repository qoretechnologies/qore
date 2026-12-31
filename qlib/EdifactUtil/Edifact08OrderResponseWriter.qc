# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Edifact08OrderResponseWriter.qc GS1 EANCOM 2002 S3 D.01B ORDRSP writer and DataProvider actions

/*  Edifact08OrderResponseWriter.qc Copyright 2026 Qore Technologies, s.r.o.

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
    #! Shared validation, encoding, escaping, and GS1 length enforcement helpers for ready EDI writers
    public class EdifactWriterSupport {
        public {
            #! Normalized unit of measure -> wire UN/ECE Rec 20 code
            const UnitToWireMap = {
                EdiUnitOfMeasure::Piece: "PCE",
                EdiUnitOfMeasure::Case: "CS",
                EdiUnitOfMeasure::Box: "BX",
                EdiUnitOfMeasure::Pallet: "PF",
                EdiUnitOfMeasure::Kilogram: "KGM",
                EdiUnitOfMeasure::Gram: "GRM",
                EdiUnitOfMeasure::Litre: "LTR",
                EdiUnitOfMeasure::Metre: "MTR",
            };

            #! Normalized price basis -> wire PRI qualifier
            const PriceBasisToWireMap = {
                EdiPriceBasis::Net: "AAA",
                EdiPriceBasis::Gross: "AAB",
            };
        }

        #! Resolves and validates EdifactWriteLimits against non-raisable hard caps
        static hash<EdifactWriteLimits> resolveWriteLimits(*hash<auto> raw) {
            hash<EdifactWriteLimits> res();
            if (!raw) {
                return res;
            }
            res.max_output_bytes = checkWriteLimit("max_output_bytes", raw.max_output_bytes,
                DefaultMaxOutputBytes, HardMaxOutputBytes);
            res.max_messages = checkWriteLimit("max_messages", raw.max_messages,
                DefaultMaxMessages, HardMaxMessages);
            res.max_lines_per_message = checkWriteLimit("max_lines_per_message", raw.max_lines_per_message,
                DefaultMaxLinesPerMessage, HardMaxLinesPerMessage);
            return res;
        }

        private static int checkWriteLimit(string name, auto val, int def_val, int hard_cap) {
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

        #! Validates a text element against syntax character repertoire and GS1 max character length
        /** Never truncates and never replaces unrepresentable characters with '?'.
            Error messages name only position, field, and limit (never raw element values).
        */
        static string checkElement(string val, int max_len, string syntax_id, string ctx) {
            if (val.length() > max_len) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s: exceeds GS1 maximum length of %d characters",
                    ctx, max_len);
            }
            checkSyntaxChars(val, syntax_id, ctx);
            return val;
        }

        #! Validates that every character in val is representable in the target syntax (UNOA, UNOB, or UNOC)
        static checkSyntaxChars(string val, string syntax_id, string ctx) {
            binary utf8 = binary(convert_encoding(val, "UTF-8"));
            int n = utf8.size();
            int char_pos = 0;
            if (syntax_id == "UNOA" || syntax_id == "UNOB") {
                for (int i = 0; i < n; ++i) {
                    ++char_pos;
                    int b = utf8[i];
                    if (b < 0x20 || b >= 0x7F) {
                        throw "EDIFACT-VALIDATION-ERROR", sprintf("%s: character at position %d is not representable "
                            "in %s", ctx, char_pos, syntax_id);
                    }
                    if (syntax_id == "UNOA" && b >= 0x61 && b <= 0x7A) {
                        throw "EDIFACT-VALIDATION-ERROR", sprintf("%s: lowercase character at position %d is not "
                            "allowed in UNOA", ctx, char_pos);
                    }
                }
                return;
            }
            # UNOC: ISO-8859-1 printable range (ASCII 0x20..0x7E and U+00A0..U+00FF)
            for (int i = 0; i < n; ++i) {
                ++char_pos;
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
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s: character at position %d is not representable in "
                    "ISO-8859-1 (UNOC)", ctx, char_pos);
            }
        }

        #! Splits a free-text note into up to 5 components of 70 chars each (max 350 chars; refuses if longer)
        static list<string> splitFreeText(string text, string syntax_id, string ctx) {
            checkElement(text, 350, syntax_id, ctx);
            list<string> parts = ();
            int len = text.length();
            int pos = 0;
            while (pos < len) {
                int take = min(70, len - pos);
                push parts, text.substr(pos, take);
                pos += take;
            }
            return parts;
        }

        #! Formats a non-negative number using the active decimal separator without trailing unnecessary zeros
        static string formatDecimal(number val, string decimal_char) {
            string s = val.toString();
            # Strip trailing zeros after decimal point if present (e.g. "12.50" -> "12.5", "10.0" -> "10")
            if (s.find(".") >= 0) {
                s =~ s/0+$//;
                s =~ s/\.$//;
            }
            if (decimal_char != ".") {
                s = replace(s, ".", decimal_char);
            }
            return s;
        }

        #! Escapes EDIFACT delimiter characters using the active release character
        static string escapeComponent(string val, hash<EdifactDelimiterInfo> delim) {
            string res = "";
            string c = delim.component_separator;
            string e = delim.element_separator;
            string r = delim.release_character;
            string t = delim.segment_terminator;
            for (int i = 0; i < val.length(); ++i) {
                string ch = val[i];
                if (ch == c || ch == e || ch == r || ch == t) {
                    res += r;
                }
                res += ch;
            }
            return res;
        }

        #! Formats a single EDIFACT segment from tag and element list (each element is a string or list<string>)
        static string formatSegment(string tag, list<auto> elems, hash<EdifactDelimiterInfo> delim,
                bool line_break = False) {
            string out = tag;
            # Trim trailing completely empty elements for compact wire output
            int last = elems.size() - 1;
            while (last >= 0) {
                auto el = elems[last];
                if (el.typeCode() == NT_LIST) {
                    bool any_val = False;
                    foreach auto comp in (el) {
                        if (exists comp && string(comp).val()) {
                            any_val = True;
                            break;
                        }
                    }
                    if (any_val) {
                        break;
                    }
                } else if (exists el && string(el).val()) {
                    break;
                }
                --last;
            }
            for (int i = 0; i <= last; ++i) {
                out += delim.element_separator;
                auto el = elems[i];
                if (el.typeCode() == NT_LIST) {
                    int clast = el.size() - 1;
                    while (clast >= 0 && (!exists el[clast] || !string(el[clast]).val())) {
                        --clast;
                    }
                    list<string> parts = ();
                    for (int j = 0; j <= clast; ++j) {
                        string cv = exists el[j] ? string(el[j]) : "";
                        push parts, escapeComponent(cv, delim);
                    }
                    out += parts.join(delim.component_separator);
                } else if (exists el) {
                    out += escapeComponent(string(el), delim);
                }
            }
            out += delim.segment_terminator;
            if (line_break) {
                out += "\n";
            }
            return out;
        }

        #! Formats a NAD segment for an EdiParty with strict GS1 length and syntax checks
        static string formatNadSegment(string role_qual, hash<EdiParty> party, *string default_id_qual,
                string syntax_id, hash<EdifactDelimiterInfo> delim, bool line_break, string ctx) {
            if (!party.id.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s.id: missing party identifier", ctx);
            }
            string pid = checkElement(party.id, 35, syntax_id, ctx + ".id");
            *string pqual = party.id_qualifier.val() ? party.id_qualifier : default_id_qual;
            if (exists pqual) {
                checkElement(pqual, 3, syntax_id, ctx + ".id_qualifier");
            }
            list<string> c082 = exists pqual ? (pid, "", pqual) : (pid,);
            list<string> name_parts = ();
            if (exists party.name && party.name.val()) {
                checkElement(party.name, 175, syntax_id, ctx + ".name");
                int pos = 0;
                while (pos < party.name.length()) {
                    int take = min(35, party.name.length() - pos);
                    push name_parts, party.name.substr(pos, take);
                    pos += take;
                }
            }
            list<string> street_parts = ();
            if (exists party.street && party.street.val()) {
                checkElement(party.street, 140, syntax_id, ctx + ".street");
                int pos = 0;
                while (pos < party.street.length()) {
                    int take = min(35, party.street.length() - pos);
                    push street_parts, party.street.substr(pos, take);
                    pos += take;
                }
            }
            string city = exists party.city && party.city.val()
                ? checkElement(party.city, 35, syntax_id, ctx + ".city") : "";
            string postal = exists party.postal_code && party.postal_code.val()
                ? checkElement(party.postal_code, 17, syntax_id, ctx + ".postal_code") : "";
            string country = exists party.country_code && party.country_code.val()
                ? checkElement(party.country_code, 3, syntax_id, ctx + ".country_code") : "";
            return formatSegment("NAD", (role_qual, c082, "", name_parts, street_parts, city, "", postal, country),
                delim, line_break);
        }

        #! Resolves a wire unit code from raw_unit_of_measure or normalized unit_of_measure
        static string resolveWireUnit(*string unit_of_measure, *string raw_unit, string syntax_id, string ctx) {
            if (exists raw_unit && raw_unit.val()) {
                return checkElement(raw_unit, 3, syntax_id, ctx);
            }
            string norm = (exists unit_of_measure && unit_of_measure.val())
                ? unit_of_measure : EdiUnitOfMeasure::Piece;
            *string wire = UnitToWireMap{norm};
            if (!exists wire) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s: unit_of_measure 'other' requires raw_unit_of_measure",
                    ctx);
            }
            return wire;
        }

        #! Encodes a rendered UTF-8 EDIFACT interchange string to wire bytes in the syntax character set
        static binary encodeInterchange(string text, string syntax_id) {
            string enc = syntax_id == "UNOC" ? "ISO-8859-1" : "ASCII";
            return binary(convert_encoding(text, enc));
        }
    }

    #! Business writer for GS1 EANCOM 2002 S3 (D.01B, ORDRSP:D:01B:UN:EAN009) order responses
    /** Validates and stages all responses in memory before writing to any sink, so an invalid final
        record or an output-size limit breach writes zero bytes.
    */
    public class EdifactOrderResponseWriter {
        public {
            #! Pinned GS1 EANCOM 2002 S3 ORDRSP UNH association assigned code (never inherited from ORDERS)
            const OrdrspAssociationCode = "EAN009";

            #! Header response_status -> BGM DE 1225
            const HeaderStatusToWire = {
                EdiOrderResponseStatus::Accepted: "29",
                EdiOrderResponseStatus::AcceptedWithChanges: "4",
                EdiOrderResponseStatus::Rejected: "27",
            };

            #! Line line_status -> LIN DE 1229
            const LineStatusToWire = {
                EdiOrderResponseLineStatus::Accepted: "5",
                EdiOrderResponseLineStatus::Changed: "3",
                EdiOrderResponseLineStatus::Rejected: "7",
            };
        }

        private {
            hash<EdifactWriteLimits> limits;
            hash<EdifactDelimiterInfo> delim;
            string syntax_id = "UNOC";
            bool write_una = True;
            bool line_break = False;
            *string sender_id;
            *string sender_qualifier;
            *string recipient_id;
            *string recipient_qualifier;
            *string control_reference;
            *date prepared_at;
            bool test_indicator = False;
            string default_party_id_qualifier = "9";
            hash<string, string> party_qualifiers;
            hash<string, string> item_id_qualifiers;
            list<hash<EdiOrderResponse>> staged = ();
        }

        #! Creates an EdifactOrderResponseWriter with optional envelope, delimiter, partner profile, and limit options
        constructor(*hash<auto> opts) {
            limits = EdifactWriterSupport::resolveWriteLimits(opts.limits);
            if (exists opts.delimiters) {
                delim = cast<hash<EdifactDelimiterInfo>>(opts.delimiters);
                EdifactEnvelopeValidator::validateDelimiterInfo(delim);
            } else {
                delim = <EdifactDelimiterInfo>{};
            }
            if (exists opts.syntax_identifier && opts.syntax_identifier.val()) {
                string sid = string(opts.syntax_identifier);
                if (!EdifactEnvelopeValidator::SupportedSyntaxIdentifiers{sid}) {
                    throw "EDIFACT-PROFILE-ERROR", "unsupported syntax_identifier; profile eancom-2002-s3-d01b "
                        "supports UNOA, UNOB, and UNOC only";
                }
                syntax_id = sid;
            }
            if (exists opts.write_una) {
                write_una = parse_boolean(opts.write_una);
            }
            if (exists opts.line_break) {
                line_break = parse_boolean(opts.line_break);
            }
            if (exists opts.sender_id && opts.sender_id.val()) {
                sender_id = EdifactWriterSupport::checkElement(string(opts.sender_id), 35, syntax_id,
                    "option sender_id");
            }
            if (exists opts.sender_qualifier && opts.sender_qualifier.val()) {
                sender_qualifier = EdifactWriterSupport::checkElement(string(opts.sender_qualifier), 4, syntax_id,
                    "option sender_qualifier");
            }
            if (exists opts.recipient_id && opts.recipient_id.val()) {
                recipient_id = EdifactWriterSupport::checkElement(string(opts.recipient_id), 35, syntax_id,
                    "option recipient_id");
            }
            if (exists opts.recipient_qualifier && opts.recipient_qualifier.val()) {
                recipient_qualifier = EdifactWriterSupport::checkElement(string(opts.recipient_qualifier), 4,
                    syntax_id, "option recipient_qualifier");
            }
            if (exists opts.control_reference && opts.control_reference.val()) {
                control_reference = EdifactWriterSupport::checkElement(string(opts.control_reference), 14, syntax_id,
                    "option control_reference");
            }
            if (exists opts.prepared_at) {
                prepared_at = date(opts.prepared_at);
            }
            if (exists opts.test_indicator) {
                test_indicator = parse_boolean(opts.test_indicator);
            }
            party_qualifiers = EdifactOrdersReader::DefaultPartyQualifiers;
            item_id_qualifiers = EdifactOrdersReader::DefaultItemIdQualifiers;
            if (exists opts.partner_profile) {
                hash<EdiPartnerProfile> prof = cast<hash<EdiPartnerProfile>>(opts.partner_profile);
                if (prof.party_qualifiers) {
                    foreach hash<auto> i in (prof.party_qualifiers.pairIterator()) {
                        if (!party_qualifiers.hasKey(i.key) || i.value !~ /^[A-Za-z0-9]{1,3}$/) {
                            throw "EDIFACT-VALIDATION-ERROR", "partner_profile.party_qualifiers: invalid qualifier";
                        }
                    }
                    party_qualifiers += prof.party_qualifiers;
                }
                if (exists prof.party_id_qualifier && prof.party_id_qualifier.val()) {
                    if (prof.party_id_qualifier !~ /^[A-Za-z0-9]{1,3}$/) {
                        throw "EDIFACT-VALIDATION-ERROR", "partner_profile.party_id_qualifier: invalid qualifier";
                    }
                    default_party_id_qualifier = prof.party_id_qualifier;
                }
                if (prof.item_id_qualifiers) {
                    foreach hash<auto> i in (prof.item_id_qualifiers.pairIterator()) {
                        if (!item_id_qualifiers.hasKey(i.key) || i.value !~ /^[A-Za-z0-9]{1,3}$/) {
                            throw "EDIFACT-VALIDATION-ERROR", "partner_profile.item_id_qualifiers: invalid qualifier";
                        }
                    }
                    item_id_qualifiers += prof.item_id_qualifiers;
                }
            }
        }

        #! Validates and stages a single EdiOrderResponse in memory
        addResponse(hash<EdiOrderResponse> resp) {
            if (staged.size() >= limits.max_messages) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("interchange exceeds max_messages limit (%d)",
                    limits.max_messages);
            }
            validateResponse(resp, staged.size() + 1);
            push staged, resp;
        }

        #! Returns the number of staged responses
        int getCount() {
            return staged.size();
        }

        #! Renders all staged responses into wire bytes, enforcing max_output_bytes before returning
        binary renderBinary() {
            if (staged.empty()) {
                return binary();
            }
            hash<EdiOrderResponse> first = staged[0];
            *hash<EdiInterchangeMeta> ic = first.interchange;
            string s_id = sender_id ?? (ic && ic.sender_id.val() ? ic.sender_id : first.supplier.id);
            *string s_qual = sender_qualifier ?? (ic ? ic.sender_qualifier : NOTHING);
            string r_id = recipient_id ?? (ic && ic.recipient_id.val() ? ic.recipient_id : first.buyer.id);
            *string r_qual = recipient_qualifier ?? (ic ? ic.recipient_qualifier : NOTHING);
            string c_ref = control_reference ?? (ic && ic.control_reference.val() ? ic.control_reference : "1");
            date prep = prepared_at ?? (ic && exists ic.prepared_at ? ic.prepared_at : now_utc());
            bool is_test = test_indicator || (ic ? ic.test_indicator : False);

            EdifactWriterSupport::checkElement(s_id, 35, syntax_id, "interchange.sender_id");
            EdifactWriterSupport::checkElement(r_id, 35, syntax_id, "interchange.recipient_id");
            EdifactWriterSupport::checkElement(c_ref, 14, syntax_id, "interchange.control_reference");

            string out = "";
            if (write_una) {
                out += sprintf("UNA%s%s%s%s %s", delim.component_separator, delim.element_separator,
                    delim.decimal_notation, delim.release_character, delim.segment_terminator);
                if (line_break) {
                    out += "\n";
                }
            }

            # UNB
            list<auto!> unb_elems = (
                (syntax_id, "3"),
                exists s_qual ? (s_id, s_qual) : (s_id,),
                exists r_qual ? (r_id, r_qual) : (r_id,),
                (prep.format("YYMMDD"), prep.format("HHmm")),
                c_ref,
            );
            if (is_test) {
                unb_elems += ("", "", "", "", "", "1");
            }
            out += EdifactWriterSupport::formatSegment("UNB", unb_elems, delim, line_break);

            # Messages (UNH..UNT)
            hash<string, bool> used_refs;
            for (int idx = 0; idx < staged.size(); ++idx) {
                hash<EdiOrderResponse> resp = staged[idx];
                string mref = (resp.interchange && resp.interchange.message_reference.val())
                    ? resp.interchange.message_reference : string(idx + 1);
                EdifactWriterSupport::checkElement(mref, 14, syntax_id,
                    sprintf("message %d, field interchange.message_reference", idx + 1));
                if (used_refs{mref}) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("message %d, field interchange.message_reference: "
                        "duplicate message reference within interchange", idx + 1);
                }
                used_refs{mref} = True;
                out += renderMessage(resp, mref, idx + 1);
                if (out.size() > limits.max_output_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("output exceeds max_output_bytes limit (%d bytes)",
                        limits.max_output_bytes);
                }
            }

            # UNZ
            out += EdifactWriterSupport::formatSegment("UNZ", (string(staged.size()), c_ref), delim, line_break);

            binary wire = EdifactWriterSupport::encodeInterchange(out, syntax_id);
            if (wire.size() > limits.max_output_bytes) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("output exceeds max_output_bytes limit (%d bytes)",
                    limits.max_output_bytes);
            }
            return wire;
        }

        #! Validates a single EdiOrderResponse before staging
        private validateResponse(hash<EdiOrderResponse> resp, int msg_idx) {
            string pfx = sprintf("message %d", msg_idx);
            if (resp.interchange && resp.interchange.standard.val()
                    && resp.interchange.standard != Eancom2002S3D01BProfile) {
                throw "EDIFACT-PROFILE-ERROR", sprintf("%s, field interchange.standard: unsupported profile; "
                    "only %s is supported", pfx, Eancom2002S3D01BProfile);
            }
            if (!resp.response_number.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field response_number: required", pfx);
            }
            EdifactWriterSupport::checkElement(resp.response_number, 35, syntax_id, pfx + ", field response_number");
            if (!resp.order_number.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field order_number: required", pfx);
            }
            EdifactWriterSupport::checkElement(resp.order_number, 35, syntax_id, pfx + ", field order_number");
            if (!HeaderStatusToWire{resp.response_status}) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field response_status: must be 'accepted', "
                    "'accepted_with_changes', or 'rejected'", pfx);
            }
            if (exists resp.currency && resp.currency.val()) {
                EdifactWriterSupport::checkElement(resp.currency, 3, syntax_id, pfx + ", field currency");
            }
            if (!resp.buyer.id.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field buyer.id: required", pfx);
            }
            if (!resp.supplier.id.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field supplier.id: required", pfx);
            }
            if (!resp.lines || resp.lines.empty()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field lines: at least one line is required", pfx);
            }
            if (resp.lines.size() > limits.max_lines_per_message) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("%s exceeds max_lines_per_message limit (%d)",
                    pfx, limits.max_lines_per_message);
            }
            if (resp.notes) {
                for (int i = 0; i < resp.notes.size(); ++i) {
                    EdifactWriterSupport::splitFreeText(resp.notes[i], syntax_id,
                        sprintf("%s, field notes[%d]", pfx, i));
                }
            }

            hash<string, bool> seen_lines;
            bool any_changed = False;
            bool any_rejected = False;
            bool any_accepted = False;
            for (int i = 0; i < resp.lines.size(); ++i) {
                hash<EdiOrderResponseLine> line = resp.lines[i];
                string lctx = sprintf("%s, line %d", pfx, i + 1);
                if (!line.line_number.val()) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field line_number: required", lctx);
                }
                EdifactWriterSupport::checkElement(line.line_number, 6, syntax_id, lctx + ", field line_number");
                if (seen_lines{line.line_number}) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field line_number: duplicate line number", lctx);
                }
                seen_lines{line.line_number} = True;
                if (!LineStatusToWire{line.line_status}) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field line_status: must be 'accepted', 'changed', "
                        "or 'rejected'", lctx);
                }
                if (line.quantity_confirmed < 0n) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field quantity_confirmed: must be non-negative",
                        lctx);
                }
                if (line.line_status == EdiOrderResponseLineStatus::Rejected && line.quantity_confirmed > 0n) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field quantity_confirmed: rejected line cannot "
                        "have positive quantity_confirmed", lctx);
                }
                if (exists line.quantity_ordered && line.quantity_ordered < 0n) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field quantity_ordered: must be non-negative", lctx);
                }
                if (exists line.quantity_backordered && line.quantity_backordered < 0n) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field quantity_backordered: must be non-negative",
                        lctx);
                }
                if (exists line.unit_price && line.unit_price < 0n) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field unit_price: must be non-negative", lctx);
                }
                if (exists line.price_basis && line.price_basis.val()
                        && !EdifactWriterSupport::PriceBasisToWireMap{line.price_basis}) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field price_basis: must be 'net' or 'gross'", lctx);
                }
                if (exists line.line_amount && line.line_amount < 0n) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field line_amount: must be non-negative", lctx);
                }
                if (exists line.gtin && line.gtin.val()) {
                    EdifactWriterSupport::checkElement(line.gtin, 35, syntax_id, lctx + ", field gtin");
                }
                if (exists line.supplier_sku && line.supplier_sku.val()) {
                    EdifactWriterSupport::checkElement(line.supplier_sku, 35, syntax_id, lctx + ", field supplier_sku");
                }
                if (exists line.buyer_sku && line.buyer_sku.val()) {
                    EdifactWriterSupport::checkElement(line.buyer_sku, 35, syntax_id, lctx + ", field buyer_sku");
                }
                EdifactWriterSupport::resolveWireUnit(line.unit_of_measure, line.raw_unit_of_measure, syntax_id,
                    lctx + ", field unit_of_measure");
                if (exists line.price_unit && line.price_unit.val()) {
                    EdifactWriterSupport::resolveWireUnit(line.price_unit, NOTHING, syntax_id,
                        lctx + ", field price_unit");
                }
                if (exists line.reason && line.reason.val()) {
                    EdifactWriterSupport::splitFreeText(line.reason, syntax_id, lctx + ", field reason");
                }

                if (line.line_status == EdiOrderResponseLineStatus::Accepted) {
                    any_accepted = True;
                } else if (line.line_status == EdiOrderResponseLineStatus::Changed) {
                    any_changed = True;
                } else {
                    any_rejected = True;
                }
            }

            # Header vs line status coherence
            if (resp.response_status == EdiOrderResponseStatus::Accepted && (any_changed || any_rejected)) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field response_status: 'accepted' is inconsistent "
                    "with changed or rejected lines", pfx);
            }
            if (resp.response_status == EdiOrderResponseStatus::Rejected && (any_accepted || any_changed)) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field response_status: 'rejected' is inconsistent "
                    "with accepted or changed lines", pfx);
            }
        }

        #! Renders one validated ORDRSP message (UNH..UNT) with pinned EAN009
        private string renderMessage(hash<EdiOrderResponse> resp, string mref, int msg_idx) {
            list<string> segs = ();
            string dec = delim.decimal_notation;
            string pfx = sprintf("message %d", msg_idx);

            # UNH (always pinned to ORDRSP:D:01B:UN:EAN009)
            push segs, EdifactWriterSupport::formatSegment("UNH",
                (mref, ("ORDRSP", "D", "01B", "UN", OrdrspAssociationCode)), delim, line_break);

            # BGM+231+<response_number>+<29|4|27>
            push segs, EdifactWriterSupport::formatSegment("BGM",
                ("231", resp.response_number, HeaderStatusToWire{resp.response_status}), delim, line_break);

            # DTM+137 (response_date) and DTM+69 (confirmed_delivery_date)
            if (exists resp.response_date) {
                push segs, EdifactWriterSupport::formatSegment("DTM",
                    (("137", resp.response_date.format("YYYYMMDD"), "102"),), delim, line_break);
            }
            if (exists resp.confirmed_delivery_date) {
                push segs, EdifactWriterSupport::formatSegment("DTM",
                    (("69", resp.confirmed_delivery_date.format("YYYYMMDD"), "102"),), delim, line_break);
            }

            # Header FTX notes
            if (resp.notes) {
                for (int i = 0; i < resp.notes.size(); ++i) {
                    list<string> parts = EdifactWriterSupport::splitFreeText(resp.notes[i], syntax_id,
                        sprintf("%s, field notes[%d]", pfx, i));
                    push segs, EdifactWriterSupport::formatSegment("FTX", ("ZZZ", "", "", parts), delim, line_break);
                }
            }

            # SG1 RFF+ON:<order_number>
            push segs, EdifactWriterSupport::formatSegment("RFF", (("ON", resp.order_number),), delim, line_break);

            # SG3 NAD parties (BY, SU, optional DP)
            push segs, EdifactWriterSupport::formatNadSegment(party_qualifiers.buyer, resp.buyer,
                default_party_id_qualifier, syntax_id, delim, line_break, pfx + ", field buyer");
            push segs, EdifactWriterSupport::formatNadSegment(party_qualifiers.supplier, resp.supplier,
                default_party_id_qualifier, syntax_id, delim, line_break, pfx + ", field supplier");
            if (resp.ship_to) {
                push segs, EdifactWriterSupport::formatNadSegment(party_qualifiers.ship_to, resp.ship_to,
                    default_party_id_qualifier, syntax_id, delim, line_break, pfx + ", field ship_to");
            }

            # SG8 CUX+2:<currency>:9
            if (exists resp.currency && resp.currency.val()) {
                push segs, EdifactWriterSupport::formatSegment("CUX", (("2", resp.currency, "9"),), delim, line_break);
            }

            # SG26 LIN lines
            number qty_sum = 0n;
            for (int i = 0; i < resp.lines.size(); ++i) {
                hash<EdiOrderResponseLine> line = resp.lines[i];
                string lctx = sprintf("%s, line %d", pfx, i + 1);
                string wire_unit = EdifactWriterSupport::resolveWireUnit(line.unit_of_measure,
                    line.raw_unit_of_measure, syntax_id, lctx + ", field unit_of_measure");
                list<auto!> lin_elems = (line.line_number, LineStatusToWire{line.line_status});
                if (exists line.gtin && line.gtin.val()) {
                    push lin_elems, (line.gtin, item_id_qualifiers.gtin);
                }
                push segs, EdifactWriterSupport::formatSegment("LIN", lin_elems, delim, line_break);

                # PIA (supplier_sku / buyer_sku)
                list<auto!> pia_comps = ();
                if (exists line.supplier_sku && line.supplier_sku.val()) {
                    push pia_comps, (line.supplier_sku, item_id_qualifiers.supplier_sku);
                }
                if (exists line.buyer_sku && line.buyer_sku.val()) {
                    push pia_comps, (line.buyer_sku, item_id_qualifiers.buyer_sku);
                }
                if (pia_comps.size() > 0) {
                    push segs, EdifactWriterSupport::formatSegment("PIA", ("1",) + pia_comps, delim, line_break);
                }

                # QTY+21 (ordered), QTY+113 (confirmed), QTY+83 (backordered)
                if (exists line.quantity_ordered) {
                    push segs, EdifactWriterSupport::formatSegment("QTY",
                        (("21", EdifactWriterSupport::formatDecimal(line.quantity_ordered, dec), wire_unit),),
                        delim, line_break);
                }
                push segs, EdifactWriterSupport::formatSegment("QTY",
                    (("113", EdifactWriterSupport::formatDecimal(line.quantity_confirmed, dec), wire_unit),),
                    delim, line_break);
                qty_sum += line.quantity_confirmed;
                if (exists line.quantity_backordered) {
                    push segs, EdifactWriterSupport::formatSegment("QTY",
                        (("83", EdifactWriterSupport::formatDecimal(line.quantity_backordered, dec), wire_unit),),
                        delim, line_break);
                }

                # DTM+69 (line confirmed_delivery_date)
                if (exists line.confirmed_delivery_date) {
                    push segs, EdifactWriterSupport::formatSegment("DTM",
                        (("69", line.confirmed_delivery_date.format("YYYYMMDD"), "102"),), delim, line_break);
                }

                # MOA+203 (line_amount)
                if (exists line.line_amount) {
                    push segs, EdifactWriterSupport::formatSegment("MOA",
                        (("203", EdifactWriterSupport::formatDecimal(line.line_amount, dec)),), delim, line_break);
                }

                # FTX+AAI (reason)
                if (exists line.reason && line.reason.val()) {
                    list<string> rparts = EdifactWriterSupport::splitFreeText(line.reason, syntax_id,
                        lctx + ", field reason");
                    push segs, EdifactWriterSupport::formatSegment("FTX", ("AAI", "", "", rparts), delim, line_break);
                }

                # SG30 PRI
                if (exists line.unit_price) {
                    string pqual = (exists line.price_basis && line.price_basis.val())
                        ? EdifactWriterSupport::PriceBasisToWireMap{line.price_basis} : "AAA";
                    list<string> c509 = (pqual, EdifactWriterSupport::formatDecimal(line.unit_price, dec));
                    if (exists line.price_unit && line.price_unit.val()) {
                        string pu = EdifactWriterSupport::resolveWireUnit(line.price_unit, NOTHING, syntax_id,
                            lctx + ", field price_unit");
                        c509 += ("", "", "", pu);
                    }
                    push segs, EdifactWriterSupport::formatSegment("PRI", (c509,), delim, line_break);
                }
            }

            # UNS+S + CNT+2:<lines> + UNT+<count>+<mref>
            push segs, EdifactWriterSupport::formatSegment("UNS", ("S",), delim, line_break);
            push segs, EdifactWriterSupport::formatSegment("CNT", (("2", string(resp.lines.size())),), delim,
                line_break);
            int seg_count = segs.size() + 1;
            push segs, EdifactWriterSupport::formatSegment("UNT", (string(seg_count), mref), delim, line_break);
            return segs.join("");
        }
    }

    #! DataProvider for writing GS1 EANCOM 2002 S3 (D.01B, EAN009) ORDRSP order responses
    /** Stages and validates all records in memory; writes to the destination (or returns GeneratedDataInfo)
        only in finishCreate(), so an invalid final record or size-limit breach writes zero bytes.
    */
    public class EdifactOrderResponseWriteDataProvider inherits DataProvider::AbstractDataProvider {
        public {
            #! Constructor options
            const ConstructorOptions = {
                "path": <DataProviderOptionInfo>{
                    "display_name": "File location",
                    "short_desc": "Destination location for the generated EDIFACT ORDRSP file",
                    "type": AbstractDataProviderType::get(StringType, NOTHING, {
                        DTT_FromLocation: True,
                    }),
                    "desc": "Absolute or relative path or FileLocationHandler URI where the generated EDIFACT "
                        "ORDRSP interchange will be written in `finishCreate()`. Omit for in-memory generation",
                },
                "stream": <DataProviderOptionInfo>{
                    "display_name": "Output stream",
                    "short_desc": "Output stream for the generated EDIFACT ORDRSP bytes",
                    "type": AbstractDataProviderTypeMap."any",
                    "desc": "An `OutputStream` object that receives the staged EDIFACT ORDRSP bytes when "
                        "`finishCreate()` succeeds",
                },
                "syntax_identifier": <DataProviderOptionInfo>{
                    "display_name": "Syntax identifier",
                    "short_desc": "UN/EDIFACT syntax level for output encoding",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "UN/EDIFACT syntax level for `UNB` S001/0001 (`UNOC` ISO-8859-1 default, `UNOB` ASCII, "
                        "or `UNOA` uppercase ASCII); unrepresentable characters are refused",
                    "default_value": "UNOC",
                    "allowed_values": (
                        <AllowedValueInfo>{"value": "UNOC", "desc": "Level C - ISO 8859-1 (Latin-1, default)"},
                        <AllowedValueInfo>{"value": "UNOB", "desc": "Level B - ASCII upper and lowercase"},
                        <AllowedValueInfo>{"value": "UNOA", "desc": "Level A - ASCII uppercase only"},
                    ),
                },
                "write_una": <DataProviderOptionInfo>{
                    "display_name": "Write UNA segment",
                    "short_desc": "Emit UNA service string advice at start of interchange",
                    "type": AbstractDataProviderTypeMap."bool",
                    "desc": "When `True` (default), emit the 9-character `UNA` segment declaring the active delimiters",
                    "default_value": True,
                },
                "line_break": <DataProviderOptionInfo>{
                    "display_name": "Line break after segment",
                    "short_desc": "Append a newline after each segment terminator",
                    "type": AbstractDataProviderTypeMap."bool",
                    "desc": "When `True`, append a Unix newline (`\\n`) after each segment terminator for readability",
                    "default_value": False,
                },
                "sender_id": <DataProviderOptionInfo>{
                    "display_name": "Sender ID",
                    "short_desc": "Interchange sender identifier for UNB",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional `UNB` sender identifier (max 35 chars); falls back to record "
                        "`interchange.sender_id` or `supplier.id`",
                },
                "sender_qualifier": <DataProviderOptionInfo>{
                    "display_name": "Sender qualifier",
                    "short_desc": "Interchange sender qualifier for UNB",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional `UNB` sender qualifier (for example `14` for GS1 GLN)",
                },
                "recipient_id": <DataProviderOptionInfo>{
                    "display_name": "Recipient ID",
                    "short_desc": "Interchange recipient identifier for UNB",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional `UNB` recipient identifier (max 35 chars); falls back to record "
                        "`interchange.recipient_id` or `buyer.id`",
                },
                "recipient_qualifier": <DataProviderOptionInfo>{
                    "display_name": "Recipient qualifier",
                    "short_desc": "Interchange recipient qualifier for UNB",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional `UNB` recipient qualifier (for example `14` for GS1 GLN)",
                },
                "control_reference": <DataProviderOptionInfo>{
                    "display_name": "Control reference",
                    "short_desc": "Interchange control reference for UNB and UNZ",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional `UNB`/`UNZ` control reference (max 14 chars); falls back to record "
                        "`interchange.control_reference` or `1`",
                },
                "test_indicator": <DataProviderOptionInfo>{
                    "display_name": "Test indicator",
                    "short_desc": "Mark generated interchange as a test (UNB DE 0035 = 1)",
                    "type": AbstractDataProviderTypeMap."bool",
                    "desc": "When `True`, emit `UNB` element 11 (DE 0035) = `1` to mark the interchange as a test",
                    "default_value": False,
                },
                "partner_profile": <DataProviderOptionInfo>{
                    "display_name": "Partner profile",
                    "short_desc": "Bounded qualifier overrides for a trading partner",
                    "type": EdiPartnerProfileOptionType,
                    "desc": "Optional bounded qualifier overrides (`party_qualifiers`, `party_id_qualifier`, "
                        "`item_id_qualifiers`)",
                },
                "limits": <DataProviderOptionInfo>{
                    "display_name": "Writer limits",
                    "short_desc": "Resource limits for generated output",
                    "type": EdifactWriteLimitsOptionType,
                    "desc": "Optional writer limits (`max_output_bytes`, `max_messages`, `max_lines_per_message`). "
                        "Hard caps cannot be raised above the module ceilings",
                },
            };

            #! Provider info
            const ProviderInfo = <DataProviderInfo>{
                "name": "edifactordrspwrite",
                "desc": "EDIFACT EANCOM 2002 S3 (D.01B, EAN009) ORDRSP order response write data provider",
                "type": "EdifactOrderResponseWriteDataProvider",
                "supports_create": True,
                "has_record": True,
                "constructor_options": ConstructorOptions,
            };
        }

        private {
            *string target_path;
            *Qore::OutputStream target_stream;
            *UrlParseMode creator_url_mode;
            EdifactOrderResponseWriter writer;
        }

        #! Creates the data provider for a destination path
        constructor(string path, *hash<auto> opts) {
            target_path = path;
            creator_url_mode = get_url_parse_mode();
            writer = new EdifactOrderResponseWriter(opts);
        }

        #! Creates the data provider from an options hash
        constructor(*hash<auto> opts) {
            if (exists opts.path && opts.path.val()) {
                target_path = string(opts.path);
                creator_url_mode = get_url_parse_mode();
            } else if (exists opts.stream) {
                target_stream = opts.stream;
            }
            writer = new EdifactOrderResponseWriter(opts);
        }

        string getName() {
            return "edifactordrspwrite";
        }

        hash<DataProviderInfo> getStaticInfoImpl() {
            return ProviderInfo;
        }

        *hash<string, DataProvider::AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
            return EdiOrderResponseRecordType.getFields();
        }

        #! Validates and stages one EdiOrderResponse record in memory
        private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
            hash<EdiOrderResponse> typed = cast<hash<EdiOrderResponse>>(rec);
            writer.addResponse(typed);
            return rec;
        }

        #! Renders the staged interchange and writes it atomically to path/stream or returns GeneratedDataInfo
        private *hash<GeneratedDataInfo> finishCreateImpl() {
            int count = writer.getCount();
            binary wire = writer.renderBinary();
            if (keep_limited && wire.size() > 0) {
                object kept = countKeptData("edifact-ordrsp-write");
                kept.add(wire.size());
            }
            if (exists target_path) {
                if (wire.size() > 0) {
                    Qore::OutputStream os = openOutput(target_path);
                    on_exit os.close();
                    os.write(wire);
                }
                return NOTHING;
            }
            if (exists target_stream) {
                if (wire.size() > 0) {
                    target_stream.write(wire);
                }
                return NOTHING;
            }
            return <GeneratedDataInfo>{
                "data": wire,
                "record_count": count,
            };
        }

        private Qore::OutputStream openOutput(string path) {
            return call_with_url_parse_mode_floor(creator_url_mode, Qore::OutputStream sub () {
                if (path =~ /^[a-z]+:\/\//) {
                    return FileLocationHandler::getOutputStreamForLocation(path);
                }
                check_creator_file_access("the path of an EDIFACT ORDRSP write provider");
                return new FileOutputStream(path);
            });
        }
    }

    #! Factory for EdifactOrderResponseWriteDataProvider
    public class EdifactOrderResponseWriteDataProviderFactory inherits DataProvider::AbstractDataProviderFactory {
        public {
            const FactoryInfo = <DataProviderFactoryInfo>{
                "name": "edifactordrspwrite",
                "desc": "EDIFACT EANCOM 2002 S3 (D.01B, EAN009) ORDRSP write data provider factory",
                "children_can_support_records": True,
            };
        }

        string getName() {
            return "edifactordrspwrite";
        }

        hash<DataProviderFactoryInfo> getInfoImpl() {
            return FactoryInfo;
        }

        hash<DataProviderInfo> getProviderInfoImpl() {
            return EdifactOrderResponseWriteDataProvider::ProviderInfo;
        }

        Class getClassImpl() {
            return Class::forName("EdifactUtil::EdifactOrderResponseWriteDataProvider");
        }
    }
}
