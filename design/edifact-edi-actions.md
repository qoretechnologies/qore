# Ready EDI Actions in `EdifactUtil` (`EANCOM-2002-S3-D01B`)

## Overview

`EdifactUtil` provides transport-neutral EDI business actions built on top of the module's EDIFACT
scanner and DataProvider framework. Version 1 implements a single pinned profile:

- **Profile:** `eancom-2002-s3-d01b` — **GS1 EANCOM 2002 (Edition 2012), UN/EDIFACT Directory `D.01B`, Syntax Version 3**
- **Supported syntax identifiers:** `UNOA:3` (ASCII uppercase), `UNOB:3` (ASCII), `UNOC:3` (ISO-8859-1)
- **Pinned `UNH` message identifiers (GS1 EANCOM 2002 S3 PDFs):**
  - `ORDERS`: `UNH+<ref>+ORDERS:D:01B:UN:EAN010` (GS1 EANCOM 2002 S3 `orders.pdf`)
  - `ORDRSP`: `UNH+<ref>+ORDRSP:D:01B:UN:EAN009` (GS1 EANCOM 2002 S3 `ordrsp.pdf`)
  - `DESADV`: `UNH+<ref>+DESADV:D:01B:UN:EAN007` (GS1 EANCOM 2002 S3 `desadv.pdf`, p. 97)
- **Refused profiles:** Other UN/EDIFACT releases (such as `D.96A`), generic UN/EDIFACT without EANCOM S3
  association codes, ANSI X12 (`ISA...`), and TRADACOMS (`STX=...`) are refused with `EDIFACT-PROFILE-ERROR`.
  `UNG`/`UNE` functional groups are refused in v1 with `EDIFACT-ENVELOPE-ERROR`.
- **Existing generic example:** `examples/edifact-orders.qr` uses the low-level segment iterator and accepts
  generic UN/EDIFACT `ORDERS` without EANCOM association codes; it remains unchanged.

## Implemented Actions

- **Commit 1 (`ORDERS`):** `Edifact/read-orders` (`DPAT_FIND`, `path` via `FileLocationHandler`) and
  `Edifact/read-orders-data` (`DPAT_FIND`, inline `data` or `stream`), backed by `EdifactOrdersReader` and
  `EdifactEnvelopeValidator`.
- **Commit 2 (`ORDRSP`):** `Edifact/write-order-response` (`DPAT_CREATE`, `path`) and
  `Edifact/write-order-response-data` (`DPAT_CREATE`, `mutates_state: False`, `DPAD_CREATE_OUTPUT`,
  `GeneratedDataOutputDataType`), backed by `EdifactOrderResponseWriter`. Validates and stages all responses
  in memory before writing or returning bytes (`max_output_bytes` enforced on both sinks; 0 bytes on failure).
- **Commit 3 (`DESADV`):** `Edifact/write-despatch-advice` (`DPAT_CREATE`, `path`) and
  `Edifact/write-despatch-advice-data` (`DPAT_CREATE`, `mutates_state: False`, `DPAD_CREATE_OUTPUT`,
  `GeneratedDataOutputDataType`), backed by `EdifactDespatchAdviceWriter`. Emits pinned
  `DESADV:D:01B:UN:EAN007` with acyclic hierarchical SSCC-18 packaging (`CPS`/`PAC`/`MEA`/`PCI`/`GIN`),
  enforcing `max_output_bytes` on both sinks (0 bytes on failure).

## GS1 EANCOM 2002 S3 (`D.01B`) Field Mapping Table

### Envelope (`UNB`, `UNH`, `UNT`, `UNZ`)

| Neutral Field | Segment | Element / Composite | Qualifier / Rule | GS1 S3 Reference |
|---|---|---|---|---|
| `interchange.sender_id` | `UNB` | `S002/0004` | Required | ISO 9735 S3 / EANCOM Part I |
| `interchange.sender_qualifier` | `UNB` | `S002/0007` | e.g. `14` (GS1 GLN) | ISO 9735 S3 / EANCOM Part I |
| `interchange.recipient_id` | `UNB` | `S003/0010` | Required | ISO 9735 S3 / EANCOM Part I |
| `interchange.recipient_qualifier` | `UNB` | `S003/0007` | e.g. `14` (GS1 GLN) | ISO 9735 S3 / EANCOM Part I |
| `interchange.prepared_at` | `UNB` | `S004/0017`, `0019` | `YYMMDD:HHMM` or `CCYYMMDD:HHMM` | ISO 9735 S3 / EANCOM Part I |
| `interchange.control_reference` | `UNB` / `UNZ` | `0020` | Must match `UNZ` DE `0020` | ISO 9735 S3 / EANCOM Part I |
| `interchange.test_indicator` | `UNB` | `0035` (elem 11) | `1` refused unless `accept_test: True` | ISO 9735 S3 / EANCOM Part I |
| `interchange.message_reference` | `UNH` / `UNT` | `0062` | Unique per interchange; matches `UNT` | ISO 9735 S3 / EANCOM Part I |
| `interchange.standard` | `UNH` | `S009` | Always `EANCOM-2002-S3-D01B` | EANCOM 2002 S3 Part II |

### Purchase Order (`ORDERS:D:01B:UN:EAN010`) — GS1 `s3/orders.pdf`

| Neutral Field | Segment | Element / Composite | Qualifier / Rule | GS1 `orders.pdf` |
|---|---|---|---|---|
| `document_type` / `raw_document_type` | `BGM` | `C002/1001` | `220`=`standard`, `221`=`blanket`, `227`=`consignment`, else `other` | Segment `BGM` (p. 25) |
| `order_number` | `BGM` | `C106/1004` | Required, non-empty | Segment `BGM` (p. 25) |
| `order_date` | `DTM` (header) | `C507/2005,2380,2379` | `137` (`102`/`203`/`204`) | Segment `DTM` (p. 28) |
| `requested_delivery_date` | `DTM` (header) | `C507/2005,2380,2379` | `2` (`102`/`203`/`204`) | Segment `DTM` (p. 28) |
| `earliest_delivery_date` | `DTM` (header) | `C507/2005,2380,2379` | `64` (`102`/`203`/`204`) | Segment `DTM` (p. 28) |
| `latest_delivery_date` | `DTM` (header) | `C507/2005,2380,2379` | `63` (`102`/`203`/`204`) | Segment `DTM` (p. 28) |
| `notes` | `FTX` (header) | `C108/4440` | Joined components in wire order | Segment `FTX` (p. 37) |
| `references[]` | `RFF` (SG1) | `C506/1153,1154` | Preserved in wire order with duplicates | Segment `RFF` (p. 40) |
| `buyer` / `supplier` / `ship_to` / `invoice_to` | `NAD` (SG2) | `3035`, `C082`, `C080`, `C059`, `3164`, `3251`, `3207` | `BY` (required), `SU`, `DP`, `IV` | Segment `NAD` (p. 42) |
| `currency` | `CUX` (SG7) | `C504/6347,6345` | `2` (reference currency, ISO 4217) | Segment `CUX` (p. 64) |
| `lines[].line_number` | `LIN` (SG28) | `1082` | Required, unique within order | Segment `LIN` (p. 113) |
| `lines[].gtin` | `LIN` / `PIA` | `C212/7140,7143` | `SRV` (or `EN`) | `LIN` (p. 113) / `PIA` (p. 116) |
| `lines[].supplier_sku` / `buyer_sku` | `PIA` (SG28) | `C212/7140,7143` | `SA` (supplier), `BP` (buyer) | Segment `PIA` (p. 116) |
| `lines[].description` | `IMD` (SG28) | `C273/7008` | Free-text description components | Segment `IMD` (p. 119) |
| `lines[].quantity_ordered` | `QTY` (SG28) | `C186/6063,6060` | `21` (ordered), strictly `> 0` | Segment `QTY` (p. 125) |
| `lines[].unit_of_measure` / `raw_unit_of_measure` | `QTY` (SG28) | `C186/6411` | Absent defaults to `piece`; `PCE`/`EA`/`CS`/`BX`/`PF`/`KGM`/`GRM`/`LTR`/`MTR` | Segment `QTY` (p. 125) |
| `lines[].requested_delivery_date` | `DTM` (SG28) | `C507/2005,2380,2379` | `2` (`102`/`203`/`204`) | Segment `DTM` (p. 129) |
| `lines[].unit_price` / `price_basis` / `price_unit` | `PRI` (SG32) | `C509/5125,5118,6411` | `AAA` (`net`), `AAB` (`gross`), `>= 0` | Segment `PRI` (p. 151) |
| `lines[].references[]` | `RFF` (SG33) | `C506/1153,1154` | Preserved in wire order | Segment `RFF` (p. 155) |
| `lines[].notes[]` | `FTX` (SG28) | `C108/4440` | Joined components in wire order | Segment `FTX` (p. 139) |
| Control totals (validated) | `UNS` + `CNT` | `C270/6069,6066` | `CNT+2` always checked when present; `CNT+1` checked unless `check_quantity_sum: False` | `UNS` (p. 221), `CNT` (p. 225) |

### Order Response (`ORDRSP:D:01B:UN:EAN009`) — GS1 `s3/ordrsp.pdf`

| Neutral Field | Segment | Element / Composite | Qualifier / Rule | GS1 `ordrsp.pdf` |
|---|---|---|---|---|
| `response_number` | `BGM` | `C002/1001=231`, `C106/1004` | Required, separate from `order_number` | Segment `BGM` (p. 24) |
| `response_status` | `BGM` | `1225` | `29` (`accepted`), `4` (`accepted_with_changes`), `27` (`rejected`) | Segment `BGM` (p. 24) |
| `response_date` / `confirmed_delivery_date` | `DTM` | `C507` | `137` (response date), `69` (promised delivery) | Segment `DTM` (p. 27) |
| `order_number` | `RFF` (SG1) | `C506/1153=ON,1154` | Required buyer order reference | Segment `RFF` (p. 36) |
| `buyer` / `supplier` / `ship_to` | `NAD` (SG3) | `3035`, `C082`, `C080` | `BY`, `SU`, `DP` | Segment `NAD` (p. 40) |
| `currency` | `CUX` (SG8) | `C504/6347=2,6345` | ISO 4217 currency code | Segment `CUX` (p. 60) |
| `lines[].line_number` / `line_status` | `LIN` (SG26) | `1082`, `1229`, `C212` | `5` (`accepted`), `3` (`changed`), `7` (`rejected`) | Segment `LIN` (p. 95) |
| `lines[].quantity_confirmed` / `quantity_backordered` | `QTY` (SG26) | `C186` | `113` (confirmed), `83` (backordered), `21` (ordered) | Segment `QTY` (p. 106) |
| `lines[].unit_price` / `price_basis` | `PRI` (SG30) | `C509` | `AAA` (`net`), `AAB` (`gross`) | Segment `PRI` (p. 129) |
| `lines[].line_amount` | `MOA` (SG26) | `C516/5025=203,5004` | Line item monetary amount | Segment `MOA` (p. 114) |

### Despatch Advice (`DESADV:D:01B:UN:EAN007`) — GS1 `s3/desadv.pdf`

| Neutral Field | Segment | Element / Composite | Qualifier / Rule | GS1 `desadv.pdf` |
|---|---|---|---|---|
| `shipment_number` | `BGM` | `C002/1001=351`, `C106/1004` | Required despatch advice number | Segment `BGM` (p. 22) |
| `despatch_date` / `estimated_delivery_date` | `DTM` | `C507` | `137`/`11` (despatch), `17` (estimated delivery) | Segment `DTM` (p. 25) |
| `order_number` | `RFF` (SG1) | `C506/1153=ON,1154` | Buyer order reference | Segment `RFF` (p. 32) |
| `buyer` / `supplier` / `ship_to` | `NAD` (SG2) | `3035`, `C082`, `C080` | `BY`, `SU`, `DP` | Segment `NAD` (p. 35) |
| `carrier` / `tracking_number` | `TDT` (SG6) / `RFF` | `C040`, `C506/1153=CN` | Carrier and consignment tracking reference | Segment `TDT` (p. 50) |
| `packages[]` | `CPS` / `PAC` / `PCI` / `GIN` (SG10-SG15) | `7164`, `7166`, `C202`, `4233=33E`, `C208/7402` | Hierarchical packaging + SSCC-18 (`BJ`) | `CPS`/`PAC`/`PCI`/`GIN` (pp. 68–97) |
| `packages[].gross_weight` | `MEA` (SG11) | `6311=PD`, `C502=AAE`, `C174` | Gross weight and unit (`KGM`) | Segment `MEA` (p. 75) |
| `lines[]` | `LIN` / `QTY` / `RFF` / `DTM` (SG17) | `LIN`, `QTY+12` (despatched `> 0`), `RFF+ON` | Line items under packaging hierarchy | `LIN`/`QTY` (pp. 98–112) |

## Resource Limits, Cancellation, and Error Privacy

- **Limits (`EdifactReadLimits`):**
  - `max_input_bytes`: default 10 MiB, hard cap 50 MiB (enforced incrementally during streaming read on both encoded wire bytes and decoded UTF-8 text bytes)
  - `max_segment_bytes`: default 64 KiB, hard cap 1 MiB (enforced on both raw segment bytes and decoded UTF-8 segment text before keeping)
  - `max_segments`: default 50,000, hard cap 500,000
  - `max_messages`: default 5,000, hard cap 50,000
  - `max_lines_per_message`: default 10,000, hard cap 100,000 (enforced incrementally as `LIN` segments are scanned)
  - `max_decoded_elements`: default 200,000, hard cap 500,000 (counts every element and component, including empty repeats; measured ~220 B/element RSS on tiny-field expansion -> ~43 MiB at default, ~107 MiB at hard cap)
  - Hard caps cannot be raised by any caller, including sandboxed code.
- **Writer envelope precedence and consistency:**
  - Explicit writer constructor options (`sender_id`, `sender_qualifier`, `recipient_id`, `recipient_qualifier`,
    `control_reference`, `prepared_at`, `test_indicator`) take precedence over per-record `interchange` metadata.
  - Across multiple records written to a single interchange, the effective `UNB` envelope fields (`sender_id`,
    `sender_qualifier`, `recipient_id`, `recipient_qualifier`, `control_reference`, `test_indicator`) must agree;
    any conflicting record is refused with `EDIFACT-VALIDATION-ERROR` naming the record number and field, and zero
    bytes are written.
  - Qualifiers (`sender_qualifier`, `recipient_qualifier`, party/item qualifiers) are validated to 1–3 ASCII letters
    or digits on both options and record-inherited values.
  - Numeric wire lengths follow UN/EDIFACT ISO 9735 digit-count limits (`QTY` n..15, `PRI` n..15, `MOA` n..18,
    `MEA` n..18; minus sign and decimal mark do not count toward the digit limit).
  - `max_output_bytes` is enforced incrementally in encoded target character set bytes (including `UNZ`) before
    staging each segment.
- **Cancellation:** `EdifactEnvelopeValidator` checks `thread_cancelled()` every 1,000 segments.
- **Error privacy:** User-facing error messages name position and field only (for example,
  `message 2, segment 14 (QTY), field quantity_ordered: invalid decimal value`), never raw element values
  or raw segment text.
- **Strict directory option (`schema_release` / `schema_dir`):** Strictly loads and validates the local
  UN/EDIFACT directory via `EdifactSchemaRegistry::loadRelease()` with `loader_opts.strict = True` (preserving
  `EDIFACT-DIR-ERROR` / `EDIFACT-EDMD-ERROR` checks). It validates the directory itself rather than performing
  per-segment EDMD grammar validation.
- **Partner profile (`partner_profile.party_id_qualifier`):** When `NAD` C082/3055 is absent on the wire,
  `EdifactOrdersReader` falls back to `party_id_qualifier`; wire values take precedence. Qualifier overrides are
  validated to 1–3 ASCII letters or digits.
