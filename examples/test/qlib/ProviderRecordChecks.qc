# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o.

# A minimal record names the required fields. Omit each in turn to check the refusal as well as the metadata.
class ProviderRecordChecks inherits QUnit::Test {
    constructor(string name) : QUnit::Test(name, "1.0", \ARGV) {
    }

    checkRecord(HashDataType dt, hash<auto> record, list<auto> optional = (), *hash<auto> bad) {
        string name = dt.getName();
        hash<string, AbstractDataField> fields = dt.getFields();
        assertEq(sort((keys record) + optional), sort(keys fields), name);
        foreach AbstractDataField field in (fields.iterator()) {
            assertEq(record.hasKey(field.getName()), field.isMandatory(), name + "." + field.getName());
        }
        hash<auto> accepted = dt.acceptsValue(record);
        foreach string key in (keys record) {
            assertTrue(accepted.hasKey(key), name + "." + key);
            hash<auto> missing = record;
            remove missing{key};
            assertThrows("MISSING-VALUE-ERROR", key, \dt.acceptsValue(), missing, name);
        }
        if (exists bad) {
            assertThrows("TYPE-VALUE-ERROR", \dt.acceptsValue(), bad, name);
        }
    }

    checkFactory(AbstractDataProviderFactory factory, string name) {
        assertEq(name, factory.getName());
        assertEq(name, factory.getInfo().name);
        assertTrue(factory.getInfo().children_can_support_records);
        assertEq(name, factory.getProviderInfo().name);
    }
}
