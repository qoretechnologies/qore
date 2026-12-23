# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
# Performance only (qore#9771). The CI sweep always visits all current methods and members.
# Run with SharedSchemaProbe.list as the only argument. To intentionally replace the baseline,
# run with --record instead, review the sorted output, and measure both lists on the same build.
%define FrozenSchemaProbe
%include SharedSchemaSweep.q

class SweepPlan {
    private {
        bool recording;
        hash<string, bool> required;
        hash<string, bool> seen;
        hash<string, list<Class>> hierarchy;
        hash<string, list<AbstractClassMember>> fields;
    }

    constructor(string file) {
        recording = file == "--record";
        if (!recording) {
            list<string> lines = split("\n", trim(ReadOnlyFile::readTextFile(file)));
            string header = shift lines;
            foreach string key in (lines) {
                if (!key || required{key}) {
                    throw "SWEEP-PLAN-ERROR", "empty or duplicate entry " + key;
                }
                required{key} = True;
            }
            if (header != counts(required)) {
                throw "SWEEP-PLAN-ERROR", sprintf("expected %s, found %s", header, counts(required));
            }
        }
    }

    private string counts(hash<string, bool> entries) {
        hash<string, int> totals = {"class": 0, "member": 0, "method": 0};
        foreach string key in (keys entries) {
            ++totals{split(" ", key)[0]};
        }
        return sprintf("classes %d members %d methods %d", totals{"class"}, totals.member, totals.method);
    }

    bool wants(string key) {
        return recording || required{key} == True;
    }

    # Count only a method that was actually called. Argument construction can rule a variant out.
    called(string key) {
        if (seen{key}) {
            throw "SWEEP-PLAN-ERROR", "duplicate call " + key;
        }
        seen{key} = True;
    }

    private bool accepts(string key) {
        if (!wants(key)) {
            return False;
        }
        seen{key} = True;
        return True;
    }

    # Resolve each receiver's walk once. An added base class or field does not add a read per snapshot.
    list<Class> bases(Class cls) {
        string path = cls.getPathName();
        if (!exists hierarchy{path}) {
            list<Class> selected = ();
            foreach Class c in (cls.getClassHierarchy()) {
                string base = c.getPathName();
                if (!accepts("class " + path + " " + base)) {
                    continue;
                }
                selected += c;
                if (!exists fields{base}) {
                    list<AbstractClassMember> members = ();
                    foreach AbstractClassMember m in (c.getMembers()) {
                        if (!m.isStatic() && m instanceof NormalMember && !CacheMembers{m.getName()}
                            && accepts("member " + base + " " + m.getName())) {
                            members += m;
                        }
                    }
                    fields{base} = members;
                }
            }
            hierarchy{path} = selected;
        }
        return hierarchy{path};
    }

    list<AbstractClassMember> membersOf(Class c) {
        return fields{c.getPathName()};
    }

    finish(int calls, list<string> changed) {
        if (changed || !calls) {
            throw "SWEEP-PLAN-ERROR", sprintf("%d calls, unexpected changes %y", calls, changed);
        }
        foreach string key in (keys required) {
            if (!seen{key}) {
                throw "SWEEP-PLAN-ERROR", "missing entry " + key;
            }
        }
        if (recording) {
            printf("%s\n%s\n", counts(seen), join("\n", sort(keys seen)));
        } else {
            printf("shared schema probe: %d calls, %d entries\n", calls, seen.size());
        }
    }
}
