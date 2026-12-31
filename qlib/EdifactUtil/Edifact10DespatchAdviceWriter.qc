# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Edifact10DespatchAdviceWriter.qc GS1 EANCOM 2002 S3 D.01B DESADV writer and DataProvider actions

/*  Edifact10DespatchAdviceWriter.qc Copyright 2026 Qore Technologies, s.r.o.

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
    #! Business writer for GS1 EANCOM 2002 S3 (D.01B, DESADV:D:01B:UN:EAN007) despatch advices
    /** Validates and stages all shipments in memory before writing to any sink, enforcing acyclic
        packaging hierarchies, SSCC-18 format, character repertoire, GS1 element lengths, and
        max_output_bytes on both sinks so an invalid record or limit breach writes zero bytes.
    */
    public class EdifactDespatchAdviceWriter {
        public {
            #! Pinned GS1 EANCOM 2002 S3 DESADV UNH association assigned code (GS1 s3/desadv.pdf p. 97)
            const DesadvAssociationCode = "EAN007";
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
            *bool opt_test_indicator;
            string default_party_id_qualifier = "9";
            hash<string, string> party_qualifiers;
            hash<string, string> item_id_qualifiers;
            *hash<auto> locked_env;
            binary header_bytes = binary();
            list<binary> staged_msgs = ();
            int staged_body_bytes = 0;
            hash<string, bool> used_refs;
        }

        #! Creates an EdifactDespatchAdviceWriter with optional envelope, delimiter, partner profile, and limit options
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
                sender_qualifier = EdifactWriterSupport::checkQualifier(string(opts.sender_qualifier), syntax_id,
                    "option sender_qualifier");
            }
            if (exists opts.recipient_id && opts.recipient_id.val()) {
                recipient_id = EdifactWriterSupport::checkElement(string(opts.recipient_id), 35, syntax_id,
                    "option recipient_id");
            }
            if (exists opts.recipient_qualifier && opts.recipient_qualifier.val()) {
                recipient_qualifier = EdifactWriterSupport::checkQualifier(string(opts.recipient_qualifier),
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
                opt_test_indicator = parse_boolean(opts.test_indicator);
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

        #! Validates, renders, and incrementally stages a single EdiDespatchAdvice enforcing max_output_bytes
        addDespatchAdvice(hash<EdiDespatchAdvice> adv) {
            if (staged_msgs.size() >= limits.max_messages) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("interchange exceeds max_messages limit (%d)",
                    limits.max_messages);
            }
            int msg_idx = staged_msgs.size() + 1;
            list<hash<EdiPackage>> ordered_pkgs = validateDespatchAdvice(adv, msg_idx);

            hash<auto> env = EdifactWriterSupport::resolveAndCheckEnvelope(locked_env, adv.interchange,
                adv.supplier.id, adv.buyer.id, sender_id, sender_qualifier, recipient_id, recipient_qualifier,
                control_reference, prepared_at, opt_test_indicator, syntax_id, msg_idx);
            binary hdr = exists locked_env ? header_bytes
                : EdifactWriterSupport::renderHeaderBytes(env, syntax_id, delim, write_una, line_break);

            string mref = (adv.interchange && adv.interchange.message_reference.val())
                ? adv.interchange.message_reference : string(msg_idx);
            EdifactWriterSupport::checkElement(mref, 14, syntax_id,
                sprintf("message %d, field interchange.message_reference", msg_idx));
            if (used_refs{mref}) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("message %d, field interchange.message_reference: "
                    "duplicate message reference within interchange", msg_idx);
            }

            binary unz = EdifactWriterSupport::renderTrailerBytes(msg_idx, env.control_reference, syntax_id, delim,
                line_break);
            int remaining = limits.max_output_bytes - hdr.size() - staged_body_bytes - unz.size();
            if (remaining <= 0) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("output exceeds max_output_bytes limit (%d bytes)",
                    limits.max_output_bytes);
            }
            binary msg_wire = renderMessageBytes(adv, ordered_pkgs, mref, msg_idx, remaining);

            if (!exists locked_env) {
                locked_env = env;
                header_bytes = hdr;
            }
            used_refs{mref} = True;
            push staged_msgs, msg_wire;
            staged_body_bytes += msg_wire.size();
        }

        #! Returns the number of staged despatch advices
        int getCount() {
            return staged_msgs.size();
        }

        #! Returns the total staged wire bytes (header + message bodies)
        int getStagedBytes() {
            return header_bytes.size() + staged_body_bytes;
        }

        #! Returns the assembled wire bytes for all staged despatch advices
        binary renderBinary() {
            if (staged_msgs.empty()) {
                return binary();
            }
            binary unz = EdifactWriterSupport::renderTrailerBytes(staged_msgs.size(), locked_env.control_reference,
                syntax_id, delim, line_break);
            binary out = header_bytes;
            foreach binary m in (staged_msgs) {
                out += m;
            }
            out += unz;
            if (out.size() > limits.max_output_bytes) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("output exceeds max_output_bytes limit (%d bytes)",
                    limits.max_output_bytes);
            }
            return out;
        }

        #! Validates an 18-digit GS1 SSCC-18 including its Modulo-10 check digit
        private static validateSscc18(string sscc, string ctx) {
            if (sscc !~ /^[0-9]{18}$/) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s: SSCC-18 must be exactly 18 digits", ctx);
            }
            EdifactWriterSupport::checkGs1Mod10(sscc, "GS1 SSCC-18", ctx);
        }

        #! Validates a single EdiDespatchAdvice and returns topologically ordered packages via O(V) iterative DFS
        private list<hash<EdiPackage>> validateDespatchAdvice(hash<EdiDespatchAdvice> adv, int msg_idx) {
            string pfx = sprintf("message %d", msg_idx);
            if (adv.interchange && adv.interchange.standard.val()
                    && adv.interchange.standard != Eancom2002S3D01BProfile) {
                throw "EDIFACT-PROFILE-ERROR", sprintf("%s, field interchange.standard: unsupported profile; "
                    "only %s is supported", pfx, Eancom2002S3D01BProfile);
            }
            if (!adv.shipment_number.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field shipment_number: required", pfx);
            }
            EdifactWriterSupport::checkElement(adv.shipment_number, 35, syntax_id, pfx + ", field shipment_number");
            if (exists adv.order_number && adv.order_number.val()) {
                EdifactWriterSupport::checkElement(adv.order_number, 35, syntax_id, pfx + ", field order_number");
            }
            if (!adv.buyer.id.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field buyer.id: required", pfx);
            }
            if (!adv.supplier.id.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field supplier.id: required", pfx);
            }
            if (!adv.ship_to.id.val()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field ship_to.id: required", pfx);
            }
            if (exists adv.carrier && adv.carrier.val()) {
                EdifactWriterSupport::checkElement(adv.carrier, 35, syntax_id, pfx + ", field carrier");
            }
            if (exists adv.tracking_number && adv.tracking_number.val()) {
                EdifactWriterSupport::checkElement(adv.tracking_number, 35, syntax_id, pfx + ", field tracking_number");
            }

            # Single O(V) iterative pass: validate packages, check parent refs & cycles, and order topologically
            list<hash<EdiPackage>> ordered_pkgs = ();
            hash<string, hash<EdiPackage>> by_id;
            if (adv.packages && !adv.packages.empty()) {
                if (adv.packages.size() > limits.max_lines_per_message) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("%s: package count exceeds max_lines_per_message limit (%d)",
                        pfx, limits.max_lines_per_message);
                }
                list<string> pkg_ids = ();
                for (int i = 0; i < adv.packages.size(); ++i) {
                    hash<EdiPackage> pkg = adv.packages[i];
                    string pkctx = sprintf("%s, package %d", pfx, i + 1);
                    if (!pkg.package_id.val()) {
                        throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field package_id: required", pkctx);
                    }
                    EdifactWriterSupport::checkElement(pkg.package_id, 35, syntax_id, pkctx + ", field package_id");
                    if (by_id.hasKey(pkg.package_id)) {
                        throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field package_id: duplicate package_id", pkctx);
                    }
                    if (exists pkg.sscc && pkg.sscc.val()) {
                        validateSscc18(pkg.sscc, pkctx + ", field sscc");
                    }
                    if (exists pkg.package_type && pkg.package_type.val()) {
                        EdifactWriterSupport::checkElement(pkg.package_type, 17, syntax_id,
                            pkctx + ", field package_type");
                    }
                    if (exists pkg.gross_weight && pkg.gross_weight < 0n) {
                        throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field gross_weight: must be non-negative",
                            pkctx);
                    }
                    if (exists pkg.weight_unit && pkg.weight_unit.val()) {
                        if (!exists pkg.gross_weight) {
                            throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field weight_unit: requires gross_weight",
                                pkctx);
                        }
                        EdifactWriterSupport::resolveWireUnit(pkg.weight_unit, NOTHING, syntax_id,
                            pkctx + ", field weight_unit");
                    }
                    by_id{pkg.package_id} = pkg;
                    push pkg_ids, pkg.package_id;
                }
                list<string> roots = ();
                hash<string, list<string>> children;
                foreach string pid in (pkg_ids) {
                    *string par = by_id{pid}.parent_package_id;
                    if (exists par && par.val()) {
                        if (!by_id.hasKey(par)) {
                            throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field parent_package_id: references unknown "
                                "package", pfx);
                        }
                        if (!children.hasKey(par)) {
                            children{par} = ();
                        }
                        push children{par}, pid;
                    } else {
                        push roots, pid;
                    }
                }
                list<string> stack = ();
                for (int i = roots.size() - 1; i >= 0; --i) {
                    push stack, roots[i];
                }
                while (!stack.empty()) {
                    string cur = pop stack;
                    push ordered_pkgs, by_id{cur};
                    if (children.hasKey(cur)) {
                        list<string> kids = children{cur};
                        for (int i = kids.size() - 1; i >= 0; --i) {
                            push stack, kids[i];
                        }
                    }
                }
                if (ordered_pkgs.size() != adv.packages.size()) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field parent_package_id: package hierarchy "
                        "contains a cycle", pfx);
                }
            }

            if (!adv.lines || adv.lines.empty()) {
                throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field lines: at least one line is required", pfx);
            }
            if (adv.lines.size() > limits.max_lines_per_message) {
                throw "EDIFACT-LIMIT-ERROR", sprintf("%s exceeds max_lines_per_message limit (%d)",
                    pfx, limits.max_lines_per_message);
            }

            bool has_header_order = exists adv.order_number && adv.order_number.val();
            hash<string, bool> seen_lines;
            for (int i = 0; i < adv.lines.size(); ++i) {
                hash<EdiDespatchLine> line = adv.lines[i];
                string lctx = sprintf("%s, line %d", pfx, i + 1);
                if (!line.line_number.val()) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field line_number: required", lctx);
                }
                EdifactWriterSupport::checkElement(line.line_number, 6, syntax_id, lctx + ", field line_number");
                if (seen_lines{line.line_number}) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field line_number: duplicate line number", lctx);
                }
                seen_lines{line.line_number} = True;
                if (line.quantity_despatched <= 0n) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field quantity_despatched: must be positive", lctx);
                }
                if (exists line.package_id && line.package_id.val() && !by_id.hasKey(line.package_id)) {
                    throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field package_id: references unknown package", lctx);
                }
                if (exists line.gtin && line.gtin.val()) {
                    EdifactWriterSupport::checkGtin(line.gtin, item_id_qualifiers.gtin, syntax_id,
                        lctx + ", field gtin");
                }
                if (exists line.supplier_sku && line.supplier_sku.val()) {
                    EdifactWriterSupport::checkElement(line.supplier_sku, 35, syntax_id, lctx + ", field supplier_sku");
                }
                if (exists line.buyer_sku && line.buyer_sku.val()) {
                    EdifactWriterSupport::checkElement(line.buyer_sku, 35, syntax_id, lctx + ", field buyer_sku");
                }
                if (exists line.order_number && line.order_number.val()) {
                    EdifactWriterSupport::checkElement(line.order_number, 35, syntax_id, lctx + ", field order_number");
                }
                if (exists line.order_line_number && line.order_line_number.val()) {
                    EdifactWriterSupport::checkElement(line.order_line_number, 6, syntax_id,
                        lctx + ", field order_line_number");
                    if (!(exists line.order_number && line.order_number.val()) && !has_header_order) {
                        throw "EDIFACT-VALIDATION-ERROR", sprintf("%s, field order_line_number: requires line or "
                            "header order_number", lctx);
                    }
                }
                if (exists line.batch_number && line.batch_number.val()) {
                    EdifactWriterSupport::checkElement(line.batch_number, 35, syntax_id, lctx + ", field batch_number");
                }
                EdifactWriterSupport::resolveWireUnit(line.unit_of_measure, line.raw_unit_of_measure, syntax_id,
                    lctx + ", field unit_of_measure");
            }
            return ordered_pkgs;
        }

        #! Renders one validated DESADV message (UNH..UNT) to wire bytes while enforcing remaining byte budget
        private binary renderMessageBytes(hash<EdiDespatchAdvice> adv, list<hash<EdiPackage>> ordered_pkgs,
                string mref, int msg_idx, int max_bytes) {
            binary buf = binary();
            int seg_count = 0;
            string dec = delim.decimal_notation;
            string pfx = sprintf("message %d", msg_idx);

            code emit = sub (string seg) {
                binary b = EdifactWriterSupport::encodeInterchange(seg, syntax_id);
                if (buf.size() + b.size() > max_bytes) {
                    throw "EDIFACT-LIMIT-ERROR", sprintf("output exceeds max_output_bytes limit (%d bytes)",
                        limits.max_output_bytes);
                }
                buf += b;
                ++seg_count;
            };

            # UNH (always pinned to DESADV:D:01B:UN:EAN007)
            emit(EdifactWriterSupport::formatSegment("UNH",
                (mref, ("DESADV", "D", "01B", "UN", DesadvAssociationCode)), delim, line_break));

            # BGM+351+<shipment_number>+9
            emit(EdifactWriterSupport::formatSegment("BGM", ("351", adv.shipment_number, "9"), delim, line_break));

            # DTM+137 (document date), DTM+11 (despatch date), optional DTM+17 (estimated delivery)
            string ddate = adv.despatch_date.format("YYYYMMDD");
            emit(EdifactWriterSupport::formatSegment("DTM", (("137", ddate, "102"),), delim, line_break));
            emit(EdifactWriterSupport::formatSegment("DTM", (("11", ddate, "102"),), delim, line_break));
            if (exists adv.estimated_delivery_date) {
                emit(EdifactWriterSupport::formatSegment("DTM",
                    (("17", adv.estimated_delivery_date.format("YYYYMMDD"), "102"),), delim, line_break));
            }

            # SG1 RFF+ON / RFF+CN
            if (exists adv.order_number && adv.order_number.val()) {
                emit(EdifactWriterSupport::formatSegment("RFF", (("ON", adv.order_number),), delim, line_break));
            }
            if (exists adv.tracking_number && adv.tracking_number.val()) {
                emit(EdifactWriterSupport::formatSegment("RFF", (("CN", adv.tracking_number),), delim, line_break));
            }

            # SG2 NAD parties (BY, SU, DP)
            emit(EdifactWriterSupport::formatNadSegment(party_qualifiers.buyer, adv.buyer,
                default_party_id_qualifier, syntax_id, delim, line_break, pfx + ", field buyer"));
            emit(EdifactWriterSupport::formatNadSegment(party_qualifiers.supplier, adv.supplier,
                default_party_id_qualifier, syntax_id, delim, line_break, pfx + ", field supplier"));
            emit(EdifactWriterSupport::formatNadSegment(party_qualifiers.ship_to, adv.ship_to,
                default_party_id_qualifier, syntax_id, delim, line_break, pfx + ", field ship_to"));

            # SG6 TDT (optional carrier)
            if (exists adv.carrier && adv.carrier.val()) {
                emit(EdifactWriterSupport::formatSegment("TDT", ("20", "", "", "", ("", "", "", adv.carrier)),
                    delim, line_break));
            }

            # Group lines by package_id (or unpackaged)
            hash<string, list<hash<EdiDespatchLine>>> lines_by_pkg;
            list<hash<EdiDespatchLine>> unpackaged = ();
            foreach hash<EdiDespatchLine> line in (adv.lines) {
                if (exists line.package_id && line.package_id.val()) {
                    if (!lines_by_pkg.hasKey(line.package_id)) {
                        lines_by_pkg{line.package_id} = ();
                    }
                    push lines_by_pkg{line.package_id}, line;
                } else {
                    push unpackaged, line;
                }
            }

            int next_cps = 1;
            *string hdr_order = (exists adv.order_number && adv.order_number.val()) ? adv.order_number : NOTHING;
            if (!ordered_pkgs.empty()) {
                hash<string, int> cps_num;
                foreach hash<EdiPackage> pkg in (ordered_pkgs) {
                    int hnum = next_cps++;
                    cps_num{pkg.package_id} = hnum;
                    list<auto!> cps_elems = (string(hnum),);
                    if (exists pkg.parent_package_id && pkg.parent_package_id.val()) {
                        push cps_elems, string(cps_num{pkg.parent_package_id});
                    }
                    emit(EdifactWriterSupport::formatSegment("CPS", cps_elems, delim, line_break));

                    # PAC
                    list<auto!> pac_elems = ("1", "");
                    if (exists pkg.package_type && pkg.package_type.val()) {
                        push pac_elems, pkg.package_type;
                    }
                    emit(EdifactWriterSupport::formatSegment("PAC", pac_elems, delim, line_break));

                    # MEA (gross_weight)
                    if (exists pkg.gross_weight) {
                        string wunit = EdifactWriterSupport::resolveWireUnit(
                            pkg.weight_unit ?? EdiUnitOfMeasure::Kilogram, NOTHING, syntax_id,
                            pfx + ", field weight_unit");
                        emit(EdifactWriterSupport::formatSegment("MEA",
                            ("PD", "AAE", (wunit, EdifactWriterSupport::formatDecimal(pkg.gross_weight, dec, 18,
                                pfx + ", field gross_weight"))), delim, line_break));
                    }

                    # PCI+33E + GIN+BJ+<sscc>
                    if (exists pkg.sscc && pkg.sscc.val()) {
                        emit(EdifactWriterSupport::formatSegment("PCI", ("33E",), delim, line_break));
                        emit(EdifactWriterSupport::formatSegment("GIN", ("BJ", pkg.sscc), delim, line_break));
                    }

                    if (lines_by_pkg.hasKey(pkg.package_id)) {
                        foreach hash<EdiDespatchLine> line in (lines_by_pkg{pkg.package_id}) {
                            emitDespatchLine(emit, line, hdr_order, dec, pfx);
                        }
                    }
                }
            }

            if (unpackaged.size() > 0) {
                int hnum = next_cps++;
                emit(EdifactWriterSupport::formatSegment("CPS", (string(hnum),), delim, line_break));
                foreach hash<EdiDespatchLine> line in (unpackaged) {
                    emitDespatchLine(emit, line, hdr_order, dec, pfx);
                }
            }

            # CNT+2:<lines> + UNT+<count>+<mref>
            emit(EdifactWriterSupport::formatSegment("CNT", (("2", string(adv.lines.size())),), delim, line_break));
            emit(EdifactWriterSupport::formatSegment("UNT", (string(seg_count + 1), mref), delim, line_break));
            return buf;
        }

        private emitDespatchLine(code emit, hash<EdiDespatchLine> line, *string hdr_order, string dec, string pfx) {
            string wire_unit = EdifactWriterSupport::resolveWireUnit(line.unit_of_measure, line.raw_unit_of_measure,
                syntax_id, pfx + ", field unit_of_measure");
            list<auto!> lin_elems = (line.line_number, "");
            if (exists line.gtin && line.gtin.val()) {
                push lin_elems, (line.gtin, item_id_qualifiers.gtin);
            }
            emit(EdifactWriterSupport::formatSegment("LIN", lin_elems, delim, line_break));

            list<auto!> pia_comps = ();
            if (exists line.supplier_sku && line.supplier_sku.val()) {
                push pia_comps, (line.supplier_sku, item_id_qualifiers.supplier_sku);
            }
            if (exists line.buyer_sku && line.buyer_sku.val()) {
                push pia_comps, (line.buyer_sku, item_id_qualifiers.buyer_sku);
            }
            if (pia_comps.size() > 0) {
                emit(EdifactWriterSupport::formatSegment("PIA", ("1",) + pia_comps, delim, line_break));
            }

            # QTY+12 (despatched quantity)
            emit(EdifactWriterSupport::formatSegment("QTY",
                (("12", EdifactWriterSupport::formatDecimal(line.quantity_despatched, dec, 15,
                    pfx + ", field quantity_despatched"), wire_unit),), delim, line_break));

            # Line-level RFF+ON:<order_number>[:<order_line_number>] (falls back to header order_number when line
            # order_line_number is set without line order_number)
            *string eff_order = (exists line.order_number && line.order_number.val()) ? line.order_number : NOTHING;
            bool has_line_ord = exists line.order_line_number && line.order_line_number.val();
            if (!exists eff_order && has_line_ord) {
                eff_order = hdr_order;
            }
            if (exists eff_order) {
                list<string> c506 = ("ON", eff_order);
                if (has_line_ord) {
                    push c506, line.order_line_number;
                }
                emit(EdifactWriterSupport::formatSegment("RFF", (c506,), delim, line_break));
            }

            # Optional batch_number / expiry_date (PCI+17 + DTM+36 + GIN+BX)
            if ((exists line.batch_number && line.batch_number.val()) || exists line.expiry_date) {
                emit(EdifactWriterSupport::formatSegment("PCI", ("17",), delim, line_break));
                if (exists line.expiry_date) {
                    emit(EdifactWriterSupport::formatSegment("DTM",
                        (("36", line.expiry_date.format("YYYYMMDD"), "102"),), delim, line_break));
                }
                if (exists line.batch_number && line.batch_number.val()) {
                    emit(EdifactWriterSupport::formatSegment("GIN", ("BX", line.batch_number), delim, line_break));
                }
            }
        }
    }

    #! DataProvider for writing GS1 EANCOM 2002 S3 (D.01B, EAN007) DESADV despatch advices
    public class EdifactDespatchAdviceWriteDataProvider inherits DataProvider::AbstractDataProvider {
        public {
            #! Constructor options
            const ConstructorOptions = {
                "path": <DataProviderOptionInfo>{
                    "display_name": "File location",
                    "short_desc": "Destination location for the generated EDIFACT DESADV file",
                    "type": AbstractDataProviderType::get(StringType, NOTHING, {
                        DTT_FromLocation: True,
                    }),
                    "desc": "Absolute or relative path or FileLocationHandler URI where the generated EDIFACT "
                        "DESADV interchange will be written in `finishCreate()`. Omit for in-memory generation",
                },
                "stream": <DataProviderOptionInfo>{
                    "display_name": "Output stream",
                    "short_desc": "Output stream for the generated EDIFACT DESADV bytes",
                    "type": AbstractDataProviderTypeMap."any",
                    "desc": "An `OutputStream` object that receives the staged EDIFACT DESADV bytes when "
                        "`finishCreate()` succeeds",
                },
                "syntax_identifier": EdifactOrderResponseWriteDataProvider::ConstructorOptions.syntax_identifier,
                "write_una": EdifactOrderResponseWriteDataProvider::ConstructorOptions.write_una,
                "line_break": EdifactOrderResponseWriteDataProvider::ConstructorOptions.line_break,
                "sender_id": EdifactOrderResponseWriteDataProvider::ConstructorOptions.sender_id,
                "sender_qualifier": EdifactOrderResponseWriteDataProvider::ConstructorOptions.sender_qualifier,
                "recipient_id": EdifactOrderResponseWriteDataProvider::ConstructorOptions.recipient_id,
                "recipient_qualifier": EdifactOrderResponseWriteDataProvider::ConstructorOptions.recipient_qualifier,
                "control_reference": EdifactOrderResponseWriteDataProvider::ConstructorOptions.control_reference,
                "test_indicator": EdifactOrderResponseWriteDataProvider::ConstructorOptions.test_indicator,
                "partner_profile": EdifactOrderResponseWriteDataProvider::ConstructorOptions.partner_profile,
                "limits": EdifactOrderResponseWriteDataProvider::ConstructorOptions.limits,
            };

            #! Provider info
            const ProviderInfo = <DataProviderInfo>{
                "name": "edifactdesadvwrite",
                "desc": "EDIFACT EANCOM 2002 S3 (D.01B, EAN007) DESADV despatch advice write data provider",
                "type": "EdifactDespatchAdviceWriteDataProvider",
                "supports_create": True,
                "has_record": True,
                "constructor_options": ConstructorOptions,
            };
        }

        private {
            *string target_path;
            *Qore::OutputStream target_stream;
            *UrlParseMode creator_url_mode;
            EdifactDespatchAdviceWriter writer;
        }

        private:internal {
            transient *object kept;
        }

        constructor(string path, *hash<auto> opts) {
            target_path = path;
            creator_url_mode = get_url_parse_mode();
            writer = new EdifactDespatchAdviceWriter(opts);
        }

        constructor(*hash<auto> opts) {
            if (exists opts.path && opts.path.val()) {
                target_path = string(opts.path);
                creator_url_mode = get_url_parse_mode();
            } else if (exists opts.stream) {
                target_stream = opts.stream;
            }
            writer = new EdifactDespatchAdviceWriter(opts);
        }

        string getName() {
            return "edifactdesadvwrite";
        }

        hash<DataProviderInfo> getStaticInfoImpl() {
            return ProviderInfo;
        }

        *hash<string, DataProvider::AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
            return EdiDespatchAdviceRecordType.getFields();
        }

        #! Validates and stages one EdiDespatchAdvice record in memory, charging KeptData incrementally
        private *hash<auto> createRecordImpl(hash<auto> rec, *hash<auto> create_options) {
            int before_bytes = writer.getStagedBytes();
            hash<EdiDespatchAdvice> typed = cast<hash<EdiDespatchAdvice>>(rec);
            writer.addDespatchAdvice(typed);
            int delta = writer.getStagedBytes() - before_bytes;
            if (keep_limited && delta > 0) {
                if (!kept) {
                    kept = countKeptData("edifact-desadv-write");
                }
                kept.add(delta);
            }
            return rec;
        }

        private *hash<GeneratedDataInfo> finishCreateImpl() {
            int count = writer.getCount();
            binary wire = writer.renderBinary();
            if (keep_limited && wire.size() > writer.getStagedBytes()) {
                if (!kept) {
                    kept = countKeptData("edifact-desadv-write");
                }
                kept.add(wire.size() - writer.getStagedBytes());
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
                check_creator_file_access("the path of an EDIFACT DESADV write provider");
                return new FileOutputStream(path);
            });
        }
    }

    #! Factory for EdifactDespatchAdviceWriteDataProvider
    public class EdifactDespatchAdviceWriteDataProviderFactory inherits DataProvider::AbstractDataProviderFactory {
        public {
            const FactoryInfo = <DataProviderFactoryInfo>{
                "name": "edifactdesadvwrite",
                "desc": "EDIFACT EANCOM 2002 S3 (D.01B, EAN007) DESADV write data provider factory",
                "children_can_support_records": True,
            };
        }

        string getName() {
            return "edifactdesadvwrite";
        }

        hash<DataProviderFactoryInfo> getInfoImpl() {
            return FactoryInfo;
        }

        hash<DataProviderInfo> getProviderInfoImpl() {
            return EdifactDespatchAdviceWriteDataProvider::ProviderInfo;
        }

        Class getClassImpl() {
            return Class::forName("EdifactUtil::EdifactDespatchAdviceWriteDataProvider");
        }
    }
}
