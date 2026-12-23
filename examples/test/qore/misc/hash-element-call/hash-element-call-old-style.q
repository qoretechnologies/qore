#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# the calls of hash-element-call.q in code with the old style: $x{"name"}() and $x.name() (hash-element-call.qtest,
# qore#9710)

%old-style

sub stored($a) {
    return exists $a ? sprintf("stored %d", $a) : "stored";
}

class OldMethods {
    public {
        $.a;
        $.val;
    }

    constructor() {
        $.val = \stored();
    }

    size() {
        return "method size";
    }

    self_size() {
        return $self{"size"}();
    }
}

class OldGate {
    methodGate($name) {
        return "gate " + $name;
    }
}

sub u_size($x) { return $x{"size"}(); }
sub u_size_arg($x) { return $x{"size"}(1); }
sub u_get($x) { return $x{"get"}(); }
sub u_val($x) { return $x{"val"}(); }
sub u_keys($x) { return $x{"keys"}(); }
sub d_size($x) { return $x.size(); }
sub d_get($x) { return $x.get(); }
sub d_val($x) { return $x.val(); }
sub d_keys($x) { return $x.keys(); }

sub result($c, $x) {
    try {
        return sprintf("%y", $c($x));
    } catch ($ex) {
        return sprintf("%s: %s", $ex.err, split("\n", $ex.desc)[0]);
    }
}

sub run($round) {
    my $h = ("size": \stored(), "keys": \stored(), "a": 1);
    printf("%d hash size: %s, %s, %s\n", $round, result(\u_size(), $h), result(\u_size_arg(), $h),
        result(\d_size(), $h));
    printf("%d hash keys: %s, %s\n", $round, result(\u_keys(), $h), result(\d_keys(), $h));
    printf("%d hash without code: %s, %s\n", $round, result(\u_size(), ("a": 1)), result(\u_val(), $h));
    printf("%d hash expression: %y\n", $round, ("size": \stored()){"size"}(2));
    my $m = new OldMethods();
    printf("%d self: %y\n", $round, $m.self_size());
    my $values = ("OldMethods": $m, "OldGate": new OldGate(), "string": "abc", "list": (1, 2), "nothing": NOTHING);
    foreach my $k in (keys $values) {
        printf("%d %s: size %s, %s; get %s, %s; val %s, %s; keys %s, %s\n", $round, $k,
            result(\u_size(), $values{$k}), result(\d_size(), $values{$k}),
            result(\u_get(), $values{$k}), result(\d_get(), $values{$k}),
            result(\u_val(), $values{$k}), result(\d_val(), $values{$k}),
            result(\u_keys(), $values{$k}), result(\d_keys(), $values{$k}));
    }
}

for (my $i = 0; $i < 3; $i++) {
    run($i);
}
