# -*- mode: qore; indent-tabs-mode: nil -*-
#! @file Edifact06OrdersReader.qc GS1 EANCOM 2002 S3 D.01B ORDERS reader and DataProvider actions

/*  Edifact06OrdersReader.qc Copyright 2026 Qore Technologies, s.r.o.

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
    #! Business reader for GS1 EANCOM 2002 S3 (D.01B, EAN010) ORDERS purchase order interchanges
    /** Validates the entire interchange and every order message before returning any @ref EdiOrder record,
        so a corrupt second message or invalid final trailer yields zero records.
    */
    public class EdifactOrdersReader {
        public {
            #! Pinned GS1 EANCOM 2002 S3 ORDERS UNH association assigned code
            const OrdersAssociationCode = "EAN010";

            #! Default party role qualifiers (NAD)
            const DefaultPartyQualifiers = {
                "buyer": "BY",
                "supplier": "SU",
                "ship_to": "DP",
                "invoice_to": "IV",
            };

            #! Default item ID qualifiers (LIN / PIA)
            const DefaultItemIdQualifiers = {
                "gtin": "SRV",
                "supplier_sku": "SA",
                "buyer_sku": "BP",
            };

            #! Default DTM date qualifiers
            const DefaultDateQualifiers = {
                "order": "137",
                "requested_delivery": "2",
                "earliest_delivery": "64",
                "latest_delivery": "63",
            };

            #! Default QTY quantity qualifiers
            const DefaultQuantityQualifiers = {
                "ordered": "21",
            };

            #! Wire BGM document type code -> normalized EdiOrderDocumentType
            const DocumentTypeMap = {
                "220": EdiOrderDocumentType::Standard,
                "221": EdiOrderDocumentType::Blanket,
                "227": EdiOrderDocumentType::Consignment,
            };

            #! Wire unit of measure code -> normalized EdiUnitOfMeasure
            const UnitOfMeasureMap = {
                "PCE": EdiUnitOfMeasure::Piece,
                "EA": EdiUnitOfMeasure::Piece,
                "CS": EdiUnitOfMeasure::Case,
                "CA": EdiUnitOfMeasure::Case,
                "BX": EdiUnitOfMeasure::Box,
                "PF": EdiUnitOfMeasure::Pallet,
                "PL": EdiUnitOfMeasure::Pallet,
                "KGM": EdiUnitOfMeasure::Kilogram,
                "KG": EdiUnitOfMeasure::Kilogram,
                "GRM": EdiUnitOfMeasure::Gram,
                "GR": EdiUnitOfMeasure::Gram,
                "LTR": EdiUnitOfMeasure::Litre,
                "MTR": EdiUnitOfMeasure::Metre,
            };

            #! Wire PRI qualifier -> normalized EdiPriceBasis
            const PriceBasisMap = {
                "AAA": EdiPriceBasis::Net,
                "AAB": EdiPriceBasis::Gross,
            };
        }

        private {
            EdifactEnvelopeValidator validator;
            hash<string, string> party_qualifiers;
            *string default_party_id_qualifier;
            hash<string, string> item_id_qualifiers;
            hash<string, string> date_qualifiers;
            hash<string, string> quantity_qualifiers;
            *string preferred_price_qualifier;
            bool check_quantity_sum = True;
        }

        #! Creates an EdifactOrdersReader with optional validator and partner profile options
        constructor(*hash<auto> opts) {
            validator = new EdifactEnvelopeValidator(opts);
            party_qualifiers = DefaultPartyQualifiers;
            item_id_qualifiers = DefaultItemIdQualifiers;
            date_qualifiers = DefaultDateQualifiers;
            quantity_qualifiers = DefaultQuantityQualifiers;

            if (exists opts.partner_profile) {
                hash<EdiPartnerProfile> prof = cast<hash<EdiPartnerProfile>>(opts.partner_profile);
                if (prof.party_qualifiers) {
                    validateQualifierMap("party_qualifiers", prof.party_qualifiers, DefaultPartyQualifiers);
                    party_qualifiers += prof.party_qualifiers;
                }
                if (exists prof.party_id_qualifier && prof.party_id_qualifier.val()) {
                    validateQualifierCode("party_id_qualifier", prof.party_id_qualifier);
                    default_party_id_qualifier = prof.party_id_qualifier;
                }
                if (prof.item_id_qualifiers) {
                    validateQualifierMap("item_id_qualifiers", prof.item_id_qualifiers, DefaultItemIdQualifiers);
                    item_id_qualifiers += prof.item_id_qualifiers;
                }
                if (prof.date_qualifiers) {
                    validateQualifierMap("date_qualifiers", prof.date_qualifiers, DefaultDateQualifiers);
                    date_qualifiers += prof.date_qualifiers;
                }
                if (prof.quantity_qualifiers) {
                    validateQualifierMap("quantity_qualifiers", prof.quantity_qualifiers, DefaultQuantityQualifiers);
                    quantity_qualifiers += prof.quantity_qualifiers;
                }
                if (exists prof.price_qualifier && prof.price_qualifier.val()) {
                    if (!PriceBasisMap{prof.price_qualifier}) {
                        throw "EDIFACT-ORDERS-ERROR", "partner_profile.price_qualifier must be 'AAA' or 'AAB'";
                    }
                    preferred_price_qualifier = prof.price_qualifier;
                }
                check_quantity_sum = prof.check_quantity_sum;
            }
        }

        #! Validates a bounded EDIFACT qualifier override code (1-3 ASCII letters or digits)
        private static validateQualifierCode(string field_name, string code) {
            if (code !~ /^[A-Za-z0-9]{1,3}$/) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("partner_profile.%s: invalid qualifier code format", field_name);
            }
        }

        #! Validates a bounded qualifier override map against known keys and code format
        private static validateQualifierMap(string field_name, hash<string, string> overrides,
                hash<string, string> allowed) {
            foreach hash<auto> i in (overrides.pairIterator()) {
                if (!allowed.hasKey(i.key)) {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("partner_profile.%s: unknown override key", field_name);
                }
                validateQualifierCode(sprintf("%s.%s", field_name, i.key), i.value);
            }
        }

        #! Reads and validates all purchase orders from a string
        list<hash<EdiOrder>> readString(string data) {
            hash<EdifactValidatedInterchange> ic = validator.validateString(data);
            return buildOrders(ic);
        }

        #! Reads and validates all purchase orders from binary data
        list<hash<EdiOrder>> readBinary(binary data) {
            hash<EdifactValidatedInterchange> ic = validator.validateBinary(data);
            return buildOrders(ic);
        }

        #! Reads and validates all purchase orders from an InputStream
        list<hash<EdiOrder>> readStream(Qore::InputStream is, *object kept) {
            hash<EdifactValidatedInterchange> ic = validator.validateStream(is, False, kept);
            return buildOrders(ic);
        }

        #! Converts a validated interchange into EdiOrder records (all messages validated before returning)
        private list<hash<EdiOrder>> buildOrders(hash<EdifactValidatedInterchange> ic) {
            list<hash<EdiOrder>> orders = ();
            foreach hash<EdifactValidatedMessage> msg in (ic.messages) {
                push orders, parseOrderMessage(ic, msg);
            }
            return orders;
        }

        #! Parses and validates a single ORDERS message
        private hash<EdiOrder> parseOrderMessage(hash<EdifactValidatedInterchange> ic,
                hash<EdifactValidatedMessage> msg) {
            # Strict profile check: ORDERS:D:01B:UN:EAN010
            if (msg.message_type != "ORDERS") {
                throw "EDIFACT-PROFILE-ERROR", sprintf("message %d (UNH): expected ORDERS message type for "
                    "profile eancom-2002-s3-d01b", msg.message_index);
            }
            if (msg.message_version != "D" || msg.message_release != "01B" || msg.controlling_agency != "UN"
                || msg.association_code != OrdersAssociationCode) {
                throw "EDIFACT-PROFILE-ERROR", sprintf("message %d (UNH): unsupported message release or profile; "
                    "only ORDERS:D:01B:UN:EAN010 (profile eancom-2002-s3-d01b) is supported", msg.message_index);
            }

            string dec = ic.delimiters.decimal_notation;
            TimeZone tz = validator.getTimeZone();
            hash<EdifactReadLimits> lim = validator.getLimits();

            hash<auto> hdr = {
                "order_number": NOTHING,
                "doc_type": EdiOrderDocumentType::Standard,
                "raw_doc_type": NOTHING,
                "order_date": NOTHING,
                "req_del_date": NOTHING,
                "earliest_del_date": NOTHING,
                "latest_del_date": NOTHING,
                "currency": NOTHING,
                "buyer": NOTHING,
                "supplier": NOTHING,
                "ship_to": NOTHING,
                "invoice_to": NOTHING,
                "hdr_refs": (),
                "hdr_notes": (),
            };

            list<hash<EdiOrderLine>> lines = ();
            hash<string, bool> seen_line_numbers;
            bool in_lines = False;
            bool in_summary = False;
            *hash<auto> cur_line;
            bool cur_line_has_qty = False;
            bool cur_line_has_preferred_price = False;
            *number cnt_line_count;
            *number cnt_qty_sum;
            int cnt_line_seg = 0;
            int cnt_qty_seg = 0;

            foreach hash<EdifactValidatedSegment> seg in (msg.segments) {
                string ctx = sprintf("message %d, segment %d (%s)", msg.message_index, seg.segment_number, seg.tag);
                if (seg.tag == "LIN") {
                    if (in_summary) {
                        throw "EDIFACT-ORDERS-ERROR", sprintf("%s: LIN segment not allowed after UNS summary "
                            "section", ctx);
                    }
                    if (exists cur_line) {
                        push lines, finalizeLine(cur_line, cur_line_has_qty, msg.message_index, lines.size() + 1);
                        cur_line = NOTHING;
                        cur_line_has_qty = False;
                        cur_line_has_preferred_price = False;
                    }
                    if (lines.size() >= lim.max_lines_per_message) {
                        throw "EDIFACT-LIMIT-ERROR", sprintf("message %d exceeds max_lines_per_message limit (%d)",
                            msg.message_index, lim.max_lines_per_message);
                    }
                    cur_line = startLine(seg, \seen_line_numbers, ctx);
                    in_lines = True;
                    continue;
                }
                if (seg.tag == "UNS" || seg.tag == "CNT") {
                    if (exists cur_line) {
                        push lines, finalizeLine(cur_line, cur_line_has_qty, msg.message_index, lines.size() + 1);
                        cur_line = NOTHING;
                        cur_line_has_qty = False;
                        cur_line_has_preferred_price = False;
                    }
                    in_lines = False;
                    in_summary = True;
                    if (seg.tag == "CNT") {
                        *string cqual = (seg.data_elements.size() > 0 && seg.data_elements[0].size() > 0)
                            ? seg.data_elements[0][0] : NOTHING;
                        if (cqual == "2") {
                            string cval = seg.data_elements[0].size() > 1 ? seg.data_elements[0][1] : "";
                            number parsed = EdifactEnvelopeValidator::parseDecimal(cval, dec,
                                sprintf("%s, field control_line_count", ctx), False);
                            if (exists cnt_line_count && cnt_line_count != parsed) {
                                throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field control_line_count: conflicting "
                                    "CNT+2 control total", ctx);
                            }
                            cnt_line_count = parsed;
                            cnt_line_seg = seg.segment_number;
                        } else if (cqual == "1" && check_quantity_sum) {
                            string cval = seg.data_elements[0].size() > 1 ? seg.data_elements[0][1] : "";
                            number parsed = EdifactEnvelopeValidator::parseDecimal(cval, dec,
                                sprintf("%s, field control_quantity_sum", ctx), False);
                            if (exists cnt_qty_sum && cnt_qty_sum != parsed) {
                                throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field control_quantity_sum: conflicting "
                                    "CNT+1 control total", ctx);
                            }
                            cnt_qty_sum = parsed;
                            cnt_qty_seg = seg.segment_number;
                        }
                    }
                    continue;
                }
                if (in_lines && exists cur_line) {
                    applyLineSegment(seg, \cur_line, \cur_line_has_qty, \cur_line_has_preferred_price, dec, tz, ctx);
                } else {
                    applyHeaderSegment(seg, \hdr, in_summary, tz, ctx);
                }
            }

            if (exists cur_line) {
                push lines, finalizeLine(cur_line, cur_line_has_qty, msg.message_index, lines.size() + 1);
            }

            if (!exists hdr.order_number || !hdr.order_number.val()) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("message %d, field order_number: missing BGM order number",
                    msg.message_index);
            }
            if (!exists hdr.buyer) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("message %d, field buyer: missing required buyer party (NAD)",
                    msg.message_index);
            }
            if (lines.size() == 0) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("message %d, field lines: order must contain at least one LIN "
                    "line item", msg.message_index);
            }
            # Always check CNT+2 when present
            if (exists cnt_line_count && cnt_line_count != number(lines.size())) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("message %d, segment %d (CNT), field control_line_count: "
                    "CNT+2 does not match actual line count (%d)", msg.message_index, cnt_line_seg, lines.size());
            }
            # Check CNT+1 when present unless partner_profile.check_quantity_sum is False
            if (check_quantity_sum && exists cnt_qty_sum) {
                number sum_qty = 0n;
                foreach hash<EdiOrderLine> l in (lines) {
                    sum_qty += l.quantity_ordered;
                }
                if (cnt_qty_sum != sum_qty) {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("message %d, segment %d (CNT), field control_quantity_sum: "
                        "CNT+1 does not match sum of ordered line quantities", msg.message_index, cnt_qty_seg);
                }
            }

            return <EdiOrder>{
                "order_number": hdr.order_number,
                "document_type": hdr.doc_type,
                "raw_document_type": hdr.raw_doc_type,
                "order_date": hdr.order_date,
                "requested_delivery_date": hdr.req_del_date,
                "earliest_delivery_date": hdr.earliest_del_date,
                "latest_delivery_date": hdr.latest_del_date,
                "currency": hdr.currency,
                "buyer": hdr.buyer,
                "supplier": hdr.supplier,
                "ship_to": hdr.ship_to,
                "invoice_to": hdr.invoice_to,
                "references": hdr.hdr_refs.size() > 0 ? hdr.hdr_refs : NOTHING,
                "notes": hdr.hdr_notes.size() > 0 ? hdr.hdr_notes : NOTHING,
                "lines": lines,
                "interchange": <EdiInterchangeMeta>{
                    "sender_id": ic.sender_id,
                    "sender_qualifier": ic.sender_qualifier,
                    "recipient_id": ic.recipient_id,
                    "recipient_qualifier": ic.recipient_qualifier,
                    "control_reference": ic.control_reference,
                    "prepared_at": ic.prepared_at,
                    "test_indicator": ic.test_indicator,
                    "message_reference": msg.message_reference,
                    "standard": Eancom2002S3D01BProfile,
                },
            };
        }

        #! Applies a header-section segment to the order header accumulator
        private applyHeaderSegment(hash<EdifactValidatedSegment> seg, reference<hash<auto>> hdr, bool in_summary,
                TimeZone tz, string ctx) {
            switch (seg.tag) {
                case "BGM": {
                    if (in_summary) {
                        throw "EDIFACT-ORDERS-ERROR", sprintf("%s: BGM segment not allowed after LIN or UNS", ctx);
                    }
                    if (seg.data_elements.size() > 0 && seg.data_elements[0].size() > 0
                            && seg.data_elements[0][0].val()) {
                        hdr.raw_doc_type = seg.data_elements[0][0];
                        hdr.doc_type = DocumentTypeMap{hdr.raw_doc_type} ?? EdiOrderDocumentType::Other;
                    }
                    if (seg.data_elements.size() > 1 && seg.data_elements[1].size() > 0
                            && seg.data_elements[1][0].val()) {
                        hdr.order_number = seg.data_elements[1][0];
                    }
                    break;
                }
                case "DTM": {
                    if (seg.data_elements.size() == 0 || seg.data_elements[0].size() < 2) {
                        throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field date: missing DTM components", ctx);
                    }
                    if (in_summary) {
                        break;
                    }
                    string qual = seg.data_elements[0][0];
                    string val = seg.data_elements[0][1];
                    *string fmt = seg.data_elements[0].size() > 2 ? seg.data_elements[0][2] : NOTHING;
                    if (qual == date_qualifiers.order) {
                        hdr.order_date = EdifactEnvelopeValidator::parseDtmDate(val, fmt, tz,
                            sprintf("%s, field order_date", ctx));
                    } else if (qual == date_qualifiers.requested_delivery) {
                        hdr.req_del_date = EdifactEnvelopeValidator::parseDtmDate(val, fmt, tz,
                            sprintf("%s, field requested_delivery_date", ctx));
                    } else if (qual == date_qualifiers.earliest_delivery) {
                        hdr.earliest_del_date = EdifactEnvelopeValidator::parseDtmDate(val, fmt, tz,
                            sprintf("%s, field earliest_delivery_date", ctx));
                    } else if (qual == date_qualifiers.latest_delivery) {
                        hdr.latest_del_date = EdifactEnvelopeValidator::parseDtmDate(val, fmt, tz,
                            sprintf("%s, field latest_delivery_date", ctx));
                    }
                    break;
                }
                case "CUX": {
                    if (!in_summary && seg.data_elements.size() > 0 && seg.data_elements[0].size() >= 2
                            && seg.data_elements[0][0] == "2" && seg.data_elements[0][1].val()) {
                        hdr.currency = seg.data_elements[0][1];
                    }
                    break;
                }
                case "NAD": {
                    if (!in_summary && seg.data_elements.size() >= 2 && seg.data_elements[0].size() > 0) {
                        string role = seg.data_elements[0][0];
                        hash<EdiParty> party = parseParty(seg.data_elements, ctx);
                        if (role == party_qualifiers.buyer) {
                            hdr.buyer = party;
                        } else if (role == party_qualifiers.supplier) {
                            hdr.supplier = party;
                        } else if (role == party_qualifiers.ship_to) {
                            hdr.ship_to = party;
                        } else if (role == party_qualifiers.invoice_to) {
                            hdr.invoice_to = party;
                        }
                    }
                    break;
                }
                case "RFF": {
                    if (!in_summary && seg.data_elements.size() > 0 && seg.data_elements[0].size() >= 2
                            && seg.data_elements[0][0].val() && seg.data_elements[0][1].val()) {
                        push hdr.hdr_refs, <EdiReference>{
                            "qualifier": seg.data_elements[0][0],
                            "value": seg.data_elements[0][1],
                        };
                    }
                    break;
                }
                case "FTX": {
                    if (!in_summary && seg.data_elements.size() > 3 && seg.data_elements[3].size() > 0) {
                        *string txt = joinNonEmpty(seg.data_elements[3], " ");
                        if (txt.val()) {
                            push hdr.hdr_notes, txt;
                        }
                    }
                    break;
                }
                case "QTY": {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field quantity_ordered: QTY segment before first LIN",
                        ctx);
                }
                case "PRI": {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field unit_price: PRI segment before first LIN", ctx);
                }
            }
        }

        #! Initializes a new order line accumulator from a LIN segment
        private hash<auto> startLine(hash<EdifactValidatedSegment> seg,
                reference<hash<string, bool>> seen_line_numbers, string ctx) {
            if (seg.data_elements.size() == 0 || seg.data_elements[0].size() == 0 || !seg.data_elements[0][0].val()) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field line_number: missing line number", ctx);
            }
            string lnum = seg.data_elements[0][0];
            if (seen_line_numbers{lnum}) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field line_number: duplicate line number within order", ctx);
            }
            seen_line_numbers{lnum} = True;
            *string gtin;
            if (seg.data_elements.size() > 2 && seg.data_elements[2].size() >= 2 && seg.data_elements[2][0].val()) {
                string item_qual = seg.data_elements[2][1];
                if (item_qual == item_id_qualifiers.gtin || item_qual == "EN" || item_qual == "SRV") {
                    gtin = seg.data_elements[2][0];
                }
            }
            return {
                "line_number": lnum,
                "gtin": gtin,
                "supplier_sku": NOTHING,
                "buyer_sku": NOTHING,
                "description": NOTHING,
                "quantity_ordered": 0n,
                "unit_of_measure": EdiUnitOfMeasure::Piece,
                "raw_unit_of_measure": NOTHING,
                "unit_price": NOTHING,
                "price_basis": NOTHING,
                "price_unit": NOTHING,
                "requested_delivery_date": NOTHING,
                "references": (),
                "notes": (),
            };
        }

        #! Applies a line-section segment to the current order line accumulator
        private applyLineSegment(hash<EdifactValidatedSegment> seg, reference<*hash<auto>> cur_line,
                reference<bool> cur_line_has_qty, reference<bool> cur_line_has_preferred_price,
                string dec, TimeZone tz, string ctx) {
            switch (seg.tag) {
                case "BGM": {
                    throw "EDIFACT-ORDERS-ERROR", sprintf("%s: BGM segment not allowed after LIN or UNS", ctx);
                }
                case "PIA": {
                    if (seg.data_elements.size() >= 2) {
                        for (int idx = 1; idx < seg.data_elements.size(); ++idx) {
                            list<string> comp = seg.data_elements[idx];
                            if (comp.size() < 2 || !comp[0].val() || !comp[1].val()) {
                                continue;
                            }
                            string id_val = comp[0];
                            string id_qual = comp[1];
                            if (id_qual == item_id_qualifiers.supplier_sku) {
                                cur_line.supplier_sku = id_val;
                            } else if (id_qual == item_id_qualifiers.buyer_sku) {
                                cur_line.buyer_sku = id_val;
                            } else if ((id_qual == item_id_qualifiers.gtin || id_qual == "EN" || id_qual == "SRV")
                                    && !exists cur_line.gtin) {
                                cur_line.gtin = id_val;
                            }
                        }
                    }
                    break;
                }
                case "IMD": {
                    if (seg.data_elements.size() > 2 && seg.data_elements[2].size() > 3) {
                        list<string> parts = ();
                        for (int idx = 3; idx < seg.data_elements[2].size(); ++idx) {
                            if (seg.data_elements[2][idx].val()) {
                                push parts, seg.data_elements[2][idx];
                            }
                        }
                        if (parts.size() > 0) {
                            string dtxt = parts.join(" ");
                            cur_line.description = exists cur_line.description
                                ? cur_line.description + " " + dtxt : dtxt;
                        }
                    }
                    break;
                }
                case "QTY": {
                    if (seg.data_elements.size() == 0 || seg.data_elements[0].size() < 2) {
                        throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field quantity_ordered: missing QTY components",
                            ctx);
                    }
                    if (seg.data_elements[0][0] == quantity_qualifiers.ordered) {
                        number qty = EdifactEnvelopeValidator::parseDecimal(seg.data_elements[0][1], dec,
                            sprintf("%s, field quantity_ordered", ctx), False);
                        if (qty <= 0n) {
                            throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field quantity_ordered: quantity must be "
                                "positive", ctx);
                        }
                        cur_line.quantity_ordered = qty;
                        cur_line_has_qty = True;
                        if (seg.data_elements[0].size() > 2 && seg.data_elements[0][2].val()) {
                            string raw_u = seg.data_elements[0][2];
                            cur_line.raw_unit_of_measure = raw_u;
                            cur_line.unit_of_measure = UnitOfMeasureMap{raw_u} ?? EdiUnitOfMeasure::Other;
                        } else {
                            # Absent QTY unit defaults to pieces per GS1 EANCOM
                            cur_line.raw_unit_of_measure = NOTHING;
                            cur_line.unit_of_measure = EdiUnitOfMeasure::Piece;
                        }
                    }
                    break;
                }
                case "PRI": {
                    if (seg.data_elements.size() == 0 || seg.data_elements[0].size() < 2) {
                        throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field unit_price: missing PRI components", ctx);
                    }
                    string pqual = seg.data_elements[0][0];
                    *string basis = PriceBasisMap{pqual};
                    if (exists basis) {
                        number price = EdifactEnvelopeValidator::parseDecimal(seg.data_elements[0][1], dec,
                            sprintf("%s, field unit_price", ctx), False);
                        if (price < 0n) {
                            throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field unit_price: unit price must be "
                                "non-negative", ctx);
                        }
                        bool is_pref = exists preferred_price_qualifier && pqual == preferred_price_qualifier;
                        if (!exists cur_line.unit_price || (is_pref && !cur_line_has_preferred_price)) {
                            cur_line.unit_price = price;
                            cur_line.price_basis = basis;
                            cur_line.price_unit = (seg.data_elements[0].size() > 5 && seg.data_elements[0][5].val())
                                ? (UnitOfMeasureMap{seg.data_elements[0][5]} ?? EdiUnitOfMeasure::Other)
                                : NOTHING;
                            if (is_pref) {
                                cur_line_has_preferred_price = True;
                            }
                        }
                    }
                    break;
                }
                case "DTM": {
                    if (seg.data_elements.size() == 0 || seg.data_elements[0].size() < 2) {
                        throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field date: missing DTM components", ctx);
                    }
                    if (seg.data_elements[0][0] == date_qualifiers.requested_delivery) {
                        *string fmt = seg.data_elements[0].size() > 2 ? seg.data_elements[0][2] : NOTHING;
                        cur_line.requested_delivery_date = EdifactEnvelopeValidator::parseDtmDate(
                            seg.data_elements[0][1], fmt, tz, sprintf("%s, field requested_delivery_date", ctx));
                    }
                    break;
                }
                case "RFF": {
                    if (seg.data_elements.size() > 0 && seg.data_elements[0].size() >= 2
                            && seg.data_elements[0][0].val() && seg.data_elements[0][1].val()) {
                        push cur_line.references, <EdiReference>{
                            "qualifier": seg.data_elements[0][0],
                            "value": seg.data_elements[0][1],
                        };
                    }
                    break;
                }
                case "FTX": {
                    if (seg.data_elements.size() > 3 && seg.data_elements[3].size() > 0) {
                        *string txt = joinNonEmpty(seg.data_elements[3], " ");
                        if (txt.val()) {
                            push cur_line.notes, txt;
                        }
                    }
                    break;
                }
            }
        }

        #! Validates and converts the accumulated line hash into an EdiOrderLine
        private hash<EdiOrderLine> finalizeLine(hash<auto> cur_line, bool has_qty, int msg_index, int line_pos) {
            if (!has_qty) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("message %d, line %d, field quantity_ordered: missing ordered "
                    "quantity (QTY)", msg_index, line_pos);
            }
            return <EdiOrderLine>{
                "line_number": cur_line.line_number,
                "gtin": cur_line.gtin,
                "supplier_sku": cur_line.supplier_sku,
                "buyer_sku": cur_line.buyer_sku,
                "description": cur_line.description,
                "quantity_ordered": cur_line.quantity_ordered,
                "unit_of_measure": cur_line.unit_of_measure,
                "raw_unit_of_measure": cur_line.raw_unit_of_measure,
                "unit_price": cur_line.unit_price,
                "price_basis": cur_line.price_basis,
                "price_unit": cur_line.price_unit,
                "requested_delivery_date": cur_line.requested_delivery_date,
                "references": cur_line.references.size() > 0 ? cur_line.references : NOTHING,
                "notes": cur_line.notes.size() > 0 ? cur_line.notes : NOTHING,
            };
        }

        #! Parses a NAD segment into an EdiParty hash (uses partner_profile.party_id_qualifier when wire C082/3055 is absent)
        private hash<EdiParty> parseParty(list<list<string>> data_elems, string ctx) {
            string pid = (data_elems.size() > 1 && data_elems[1].size() > 0) ? data_elems[1][0] : "";
            if (!pid.val()) {
                throw "EDIFACT-ORDERS-ERROR", sprintf("%s, field party.id: missing party identifier", ctx);
            }
            *string pqual = (data_elems.size() > 1 && data_elems[1].size() > 2 && data_elems[1][2].val())
                ? data_elems[1][2] : default_party_id_qualifier;
            *string pname = (data_elems.size() > 3 && data_elems[3].size() > 0)
                ? joinNonEmpty(data_elems[3], " ") : NOTHING;
            *string street = (data_elems.size() > 4 && data_elems[4].size() > 0)
                ? joinNonEmpty(data_elems[4], " ") : NOTHING;
            *string city = (data_elems.size() > 5 && data_elems[5].size() > 0 && data_elems[5][0].val())
                ? data_elems[5][0] : NOTHING;
            *string postal = (data_elems.size() > 7 && data_elems[7].size() > 0 && data_elems[7][0].val())
                ? data_elems[7][0] : NOTHING;
            *string country = (data_elems.size() > 8 && data_elems[8].size() > 0 && data_elems[8][0].val())
                ? data_elems[8][0] : NOTHING;
            return <EdiParty>{
                "id": pid,
                "id_qualifier": pqual,
                "name": pname,
                "street": street,
                "city": city,
                "postal_code": postal,
                "country_code": country,
            };
        }

        #! Joins non-empty string components with sep, returning NOTHING if all are empty
        private static *string joinNonEmpty(list<string> parts, string sep) {
            list<string> non_empty = ();
            foreach string p in (parts) {
                if (p.val()) {
                    push non_empty, p;
                }
            }
            return non_empty.size() > 0 ? non_empty.join(sep) : NOTHING;
        }
    }

    #! DataProvider for reading GS1 EANCOM 2002 S3 (D.01B) ORDERS purchase orders
    public class EdifactOrdersReadDataProvider inherits DataProvider::AbstractDataProvider {
        public {
            #! Constructor options
            const ConstructorOptions = {
                "path": <DataProviderOptionInfo>{
                    "display_name": "File location",
                    "short_desc": "Location of the EDIFACT ORDERS file to read",
                    "type": AbstractDataProviderType::get(StringType, NOTHING, {
                        DTT_FromLocation: True,
                    }),
                    "desc": "Absolute or relative path or FileLocationHandler URI (such as `file://`, `data://`, "
                        "`http://`, `https://`, or `sftp://`) of the EDIFACT ORDERS interchange to read",
                },
                "data": <DataProviderOptionInfo>{
                    "display_name": "EDIFACT data",
                    "short_desc": "Inline EDIFACT ORDERS interchange data",
                    "type": AbstractDataProviderTypeMap."any",
                    "desc": "Inline EDIFACT ORDERS interchange as a string or binary payload. Use this option "
                        "instead of `path` when the interchange is already in memory",
                },
                "stream": <DataProviderOptionInfo>{
                    "display_name": "Input stream",
                    "short_desc": "Input stream containing EDIFACT ORDERS data",
                    "type": AbstractDataProviderTypeMap."any",
                    "desc": "An `InputStream` object providing raw EDIFACT ORDERS interchange bytes. Supported "
                        "for a single search; a second search raises `EDIFACT-READ-ERROR`",
                },
                "encoding": <DataProviderOptionInfo>{
                    "display_name": "Character encoding",
                    "short_desc": "Optional character encoding override",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional character encoding override. When omitted, the reader maps the `UNB` syntax "
                        "identifier (`UNOA`/`UNOB` to `ASCII`, `UNOC` to `ISO-8859-1`) and strictly enforces that "
                        "repertoire. When set, the explicit encoding takes precedence over the syntax identifier "
                        "repertoire so partners sending UTF-8 under `UNOA`/`UNOB` can be read",
                    "allowed_values": AllowedEncodings,
                },
                "encoding_errors": EncodingErrorsOptionInfo,
                "accept_test": <DataProviderOptionInfo>{
                    "display_name": "Accept test interchanges",
                    "short_desc": "Allow interchanges marked with UNB test indicator 1",
                    "type": AbstractDataProviderTypeMap."bool",
                    "desc": "When `False` (default), interchanges carrying `UNB` DE 0035 = `1` are refused with "
                        "`EDIFACT-ENVELOPE-ERROR`. Set to `True` to read test interchanges and set "
                        "`interchange.test_indicator` to `True`",
                    "default_value": False,
                },
                "timezone": <DataProviderOptionInfo>{
                    "display_name": "Timezone",
                    "short_desc": "Timezone for EDIFACT dates without a timezone",
                    "type": AbstractDataProviderTypeMap."string",
                    "desc": "IANA timezone name (default `UTC`) applied to `DTM` and `UNB` dates that carry no "
                        "timezone. Date-only `DTM` format `102` (`CCYYMMDD`) is kept at midnight in this timezone "
                        "so the calendar date does not shift",
                    "default_value": "UTC",
                },
                "partner_profile": <DataProviderOptionInfo>{
                    "display_name": "Partner profile",
                    "short_desc": "Bounded qualifier overrides for a trading partner",
                    "type": EdiPartnerProfileOptionType,
                    "desc": "Optional bounded qualifier overrides (`party_qualifiers`, `party_id_qualifier`, "
                        "`item_id_qualifiers`, `price_qualifier`, `date_qualifiers`, `quantity_qualifiers`, "
                        "and `check_quantity_sum`)",
                },
                "limits": <DataProviderOptionInfo>{
                    "display_name": "Parser limits",
                    "short_desc": "Resource limits for streaming and decoded parsing",
                    "type": EdifactReadLimitsOptionType,
                    "desc": "Optional parser limits (`max_input_bytes`, `max_segment_bytes`, `max_segments`, "
                        "`max_messages`, `max_lines_per_message`, `max_decoded_elements`). Hard caps cannot be "
                        "raised above the module ceilings",
                },
                "schema_release": <DataProviderOptionInfo>{
                    "display_name": "Schema release",
                    "short_desc": "Optional EDIFACT directory release to validate strictly",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional EDIFACT directory release name (for example `D01B`) loaded strictly via "
                        "`EdifactSchemaRegistry::loadRelease()` to validate the directory itself (does not perform "
                        "per-segment EDMD grammar validation)",
                },
                "schema_dir": <DataProviderOptionInfo>{
                    "display_name": "Schema directory",
                    "short_desc": "Optional flat-file directory path for schema_release",
                    "type": AbstractDataProviderTypeMap."*string",
                    "desc": "Optional local directory containing EDIFACT flat-file schema definitions for "
                        "`schema_release`",
                },
            };

            #! Provider info
            const ProviderInfo = <DataProviderInfo>{
                "name": "edifactordersread",
                "desc": "EDIFACT EANCOM 2002 S3 (D.01B) ORDERS purchase order read data provider",
                "type": "EdifactOrdersReadDataProvider",
                "supports_read": True,
                "supports_search_expressions": True,
                "has_record": True,
                "constructor_options": ConstructorOptions,
            };
        }

        private {
            *code open_input;
            *Qore::InputStream stream;
            auto inline_data;
            bool has_inline_data = False;
            *hash<auto> reader_opts;
            EdifactOrdersReader reader;
        }

        #! Creates the data provider from a file path or location
        constructor(string path, *hash<auto> opts) {
            reader_opts = opts;
            reader = new EdifactOrdersReader(opts);
            setPath(path);
        }

        #! Creates the data provider from an options hash
        constructor(*hash<auto> opts) {
            reader_opts = opts;
            reader = new EdifactOrdersReader(opts);
            if (exists opts.path && opts.path.val()) {
                setPath(string(opts.path));
                return;
            }
            if (exists opts.data) {
                if (opts.data.typeCode() != NT_STRING && opts.data.typeCode() != NT_BINARY) {
                    throw "EDIFACT-READ-ERROR", sprintf("option 'data' must be a string or binary (got %y)",
                        opts.data.type());
                }
                inline_data = opts.data;
                has_inline_data = True;
            } else if (exists opts.stream) {
                stream = opts.stream;
            } else {
                throw "EDIFACT-READ-ERROR", "one of 'path', 'data', or 'stream' must be provided";
            }
        }

        private setPath(string path) {
            @assert(path.val(), "file path cannot be empty");
            UrlParseMode creator_url_mode = get_url_parse_mode();
            code open = Qore::InputStream sub () {
                return call_with_url_parse_mode_floor(creator_url_mode, Qore::InputStream sub () {
                    return EdifactFileIterator::openInput(path);
                });
            };
            Qore::InputStream is = open();
            bool read_once = call_with_url_parse_mode_floor(creator_url_mode, bool sub () {
                return EdifactFileIterator::isReadOnce(path);
            });
            if (read_once) {
                stream = is;
            } else {
                open_input = open;
            }
        }

        private synchronized Qore::InputStream takeStream() {
            if (!stream) {
                throw "EDIFACT-READ-ERROR", "an EDIFACT input stream, or a path that is not a regular file, can "
                    "be searched only once";
            }
            return remove stream;
        }

        #! Returns the data provider name
        string getName() {
            return "edifactordersread";
        }

        #! Returns the data provider static info
        hash<DataProviderInfo> getStaticInfoImpl() {
            return ProviderInfo;
        }

        #! Returns the typed EdiOrder record fields
        *hash<string, DataProvider::AbstractDataField> getRecordTypeImpl(*hash<auto> search_options) {
            return EdiOrderRecordType.getFields();
        }

        #! Reads and validates all orders, then yields them through an iterator
        AbstractDataProviderRecordIterator<hash<auto>> searchRecordsImpl(*hash<auto> where_cond,
                *hash<auto> search_options) {
            *object kept = keep_limited ? countKeptData("edifact-orders-read") : NOTHING;
            list<hash<EdiOrder>> orders;
            if (has_inline_data) {
                if (kept) {
                    kept.add(inline_data.size());
                }
                if (inline_data.typeCode() == NT_BINARY) {
                    orders = reader.readBinary(inline_data);
                } else {
                    orders = reader.readString(inline_data);
                }
            } else {
                Qore::InputStream is = open_input ? open_input() : takeStream();
                orders = reader.readStream(is, kept);
            }
            return new EdifactOrdersRecordIterator(orders, kept);
        }
    }

    #! Record iterator yielding validated EdiOrder hashes
    class EdifactOrdersRecordIterator inherits DataProvider::AbstractDataProviderRecordIterator<hash<auto>> {
        private {
            list<hash<EdiOrder>> orders;
            int idx = -1;
        }

        private:internal {
            transient *object kept;
        }

        constructor(list<hash<EdiOrder>> orders, *object kept) {
            self.orders = orders;
            self.kept = kept;
        }

        bool valid() {
            return idx >= 0 && idx < orders.size();
        }

        bool nextImpl() {
            ++idx;
            return idx < orders.size();
        }

        hash<auto> getValue() {
            if (!valid()) {
                throw "INVALID-ITERATOR", "iterator is not valid; call next() first";
            }
            return orders[idx];
        }

        *hash<string, DataProvider::AbstractDataField> getRecordType() {
            return EdiOrderRecordType.getFields();
        }
    }

    #! Factory for EdifactOrdersReadDataProvider
    public class EdifactOrdersReadDataProviderFactory inherits DataProvider::AbstractDataProviderFactory {
        public {
            #! Factory info
            const FactoryInfo = <DataProviderFactoryInfo>{
                "name": "edifactordersread",
                "desc": "EDIFACT EANCOM 2002 S3 (D.01B) ORDERS read data provider factory",
                "children_can_support_records": True,
            };
        }

        #! Returns the factory name
        string getName() {
            return "edifactordersread";
        }

        #! Returns the factory info
        hash<DataProviderFactoryInfo> getInfoImpl() {
            return FactoryInfo;
        }

        #! Returns the provider info
        hash<DataProviderInfo> getProviderInfoImpl() {
            return EdifactOrdersReadDataProvider::ProviderInfo;
        }

        #! Returns the class for the data provider
        Class getClassImpl() {
            return Class::forName("EdifactUtil::EdifactOrdersReadDataProvider");
        }
    }
}
