# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright 2026 Qore Technologies, s.r.o. SPDX-License-Identifier: MIT

#! Returns a cyclic type that exceeds the tree description limit
HashDataType sub large_index_type() {
    # Three paths to the same subtype at each level, with the last type referring back to the first.
    # The tree needs more than 10000 descriptions, the graph only ten.
    HashDataType leaf("Level0");
    HashDataType top = leaf;
    for (int i = 1; i <= 9; ++i) {
        HashDataType next("Level" + i);
        foreach string name in ("a", "b", "c") {
            next.addField(new QoreDataField(name, "shared subtype", top));
        }
        top = next;
    }
    leaf.addField(new QoreDataField("top", "back to the top", top));
    return top;
}
