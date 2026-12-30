#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# prints a local time in a gap of the current time zone (TZ), converted in every way that the language has; each way is
# called often enough to be compiled in every execution mode

%modern

const Fmt = "YYYY-MM-DDTHH:mm:SS.xxZ";
const Calls = 200;

# constants, which the parser evaluates
const Santiago = 2024-09-08;
const SantiagoSum = 2024-09-07 + 1D;
const Beirut = 2024-03-31;
const BeirutSum = 2024-03-30 + 1D;
const Havana = 2024-03-10;
const HavanaSum = 2024-03-09 + 1D;
const Cairo = 2024-04-26;
const CairoSum = 2024-04-25 + 1D;
const SantiagoRule = 2050-09-04;
const SantiagoRuleSum = 2050-09-03 + 1D;
const Prague = 2026-03-29T02:30:00;
const PragueSum = 2026-03-28T02:30:00 + 1D;
const LordHowe = 2024-10-06T02:15:00;
const LordHoweSum = 2024-10-05T02:15:00 + 1D;
const Dublin = 2026-03-29T01:30:00;
const DublinSum = 2026-03-28T01:30:00 + 1D;
const Apia = 2011-12-30;
const ApiaSum = 2011-12-29 + 1D;
const Kwajalein = 1993-08-21T12:00:00;
const KwajaleinSum = 1993-08-20T12:00:00 + 1D;

#! literals and literals in expressions, which the compilers can evaluate
hash<string, date> sub literals(string name) {
    switch (name) {
        case "santiago":
            return {"const": Santiago, "const sum": SantiagoSum, "literal": 2024-09-08, "sum": 2024-09-07 + 1D,
                "difference": 2024-09-09 - 1D, "month": 2024-08-08 + 1M, "year": 2025-09-08 - 1Y};
        case "beirut":
            return {"const": Beirut, "const sum": BeirutSum, "literal": 2024-03-31, "sum": 2024-03-30 + 1D,
                "difference": 2024-04-01 - 1D, "month": 2024-01-31 + 2M, "year": 2023-03-31 + 1Y};
        case "havana":
            return {"const": Havana, "const sum": HavanaSum, "literal": 2024-03-10, "sum": 2024-03-09 + 1D,
                "difference": 2024-03-11 - 1D, "month": 2024-02-10 + 1M, "year": 2023-03-10 + 1Y};
        case "cairo":
            return {"const": Cairo, "const sum": CairoSum, "literal": 2024-04-26, "sum": 2024-04-25 + 1D,
                "difference": 2024-04-27 - 1D, "month": 2024-03-26 + 1M, "year": 2025-04-26 - 1Y};
        case "santiago-rule":
            return {"const": SantiagoRule, "const sum": SantiagoRuleSum, "literal": 2050-09-04,
                "sum": 2050-09-03 + 1D, "difference": 2050-09-05 - 1D, "month": 2050-08-04 + 1M,
                "year": 2049-09-04 + 1Y};
        case "prague":
            return {"const": Prague, "const sum": PragueSum, "literal": 2026-03-29T02:30:00,
                "sum": 2026-03-28T02:30:00 + 1D, "difference": 2026-03-30T02:30:00 - 1D,
                "month": 2026-01-29T02:30:00 + 2M, "year": 2025-03-29T02:30:00 + 1Y};
        case "lord-howe":
            return {"const": LordHowe, "const sum": LordHoweSum, "literal": 2024-10-06T02:15:00,
                "sum": 2024-10-05T02:15:00 + 1D, "difference": 2024-10-07T02:15:00 - 1D,
                "month": 2024-09-06T02:15:00 + 1M, "year": 2023-10-06T02:15:00 + 1Y};
        case "dublin":
            return {"const": Dublin, "const sum": DublinSum, "literal": 2026-03-29T01:30:00,
                "sum": 2026-03-28T01:30:00 + 1D, "difference": 2026-03-30T01:30:00 - 1D,
                "month": 2026-01-29T01:30:00 + 2M, "year": 2025-03-29T01:30:00 + 1Y};
        case "apia":
            return {"const": Apia, "const sum": ApiaSum, "literal": 2011-12-30, "sum": 2011-12-29 + 1D,
                "difference": 2011-12-31 - 1D, "month": 2011-11-30 + 1M, "year": 2010-12-30 + 1Y};
        case "kwajalein":
            return {"const": Kwajalein, "const sum": KwajaleinSum, "literal": 1993-08-21T12:00:00,
                "sum": 1993-08-20T12:00:00 + 1D, "difference": 1993-08-22T12:00:00 - 1D,
                "month": 1993-07-21T12:00:00 + 1M, "year": 1992-08-21T12:00:00 + 1Y};
    }
    throw "UNKNOWN-CASE", name;
}

#! the same with values that only the running program knows; the local time is given as text, and as a date in UTC
hash<string, date> sub values(string local, date utc, date day) {
    TimeZone utc_zone("UTC");
    date before = date(utc_zone.date(utc - day).format("YYYYMMDDHHmmSS.xx"));
    date after = date(utc_zone.date(utc + day).format("YYYYMMDDHHmmSS.xx"));
    after -= day;
    return {
        "date()": date(local),
        "date() with a mask": date(utc_zone.date(utc).format("DD/MM/YYYY HH-mm-SS"), "DD/MM/YYYY HH-mm-SS"),
        "date_us()": date_us(utc.getEpochSeconds() * 1000000 + get_microseconds(utc)),
        "TimeZone::date()": TimeZone::get().date(local),
        "sum of values": before + day,
        "difference of values": after,
    };
}

sub main() {
    string name = shift ARGV;
    string local = shift ARGV;
    date utc = date(local + "Z");
    hash<string, date> result;
    for (int i = 0; i < Calls; ++i) {
        result = literals(name) + values(local, utc, 1D);
    }
    map printf("%s: %s\n", $1.key, $1.value.format(Fmt)), result.pairIterator();
}

main();
