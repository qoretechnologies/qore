# Copyright (C) 2026 Qore Technologies, s.r.o.
# summarize is a legacy statement excluded by %modern.
%new-style

sub groups(hash data) {
    summarize (data) by (%a) {
        printf("[%d:", %a);
        subcontext {
            printf("%s", %b);
        }
        printf("]");
    }
    printf("\n");
}

hash rows = {"a": (3, 1, 2, 1), "b": ("x", "y", "z", "w")};
groups(rows);
groups({"a": (1, 1, 2, 3), "b": ("a", "b", "c", "d")});
groups({"a": (4, 4, 4), "b": ("a", "b", "c")});
groups({"a": (7,), "b": ("s",)});
groups({"a": (), "b": ()});

# The summary filters and orders the input before grouping. A subcontext works on its own copy.
summarize (rows) by (%a) where (%a != 2) sortBy (%b) {
    printf("[%d:", %a);
    subcontext where (%b != "y") {
        printf("%s", %b);
    }
    printf("/");
    subcontext sortDescendingBy (%b) {
        printf("%s", %b);
    }
    printf("]");
}
printf("\n");

context ({"k": (8, 9)}) {
    printf("%d:", %k);
    summarize (rows) by (%a) {
        if (%a == 3) {
            continue;
        }
        printf("%d", %a);
        subcontext {
            if (%b == "y") {
                continue;
            }
            printf("%s", %b);
            break;
        }
        break;
    }
    printf(":%d\n", %k);
}

try {
    summarize (rows) by (%a) {
        subcontext {
            if (%b == "w") {
                throw "GROUP-ERROR", "stop";
            }
        }
    }
} catch (hash ex) {
    printf("%s\n", ex.err);
}
groups(rows);

# Grow both the set of groups and the row list of a single group past a block of 40.
list group_keys;
for (int i = 0; i < 50; ++i) {
    push group_keys, "same";
    push group_keys, sprintf("key-%d", i);
}
int group_count = 0;
int row_count = 0;
summarize ({"k": group_keys}) by (%k) {
    ++group_count;
    subcontext {
        ++row_count;
    }
}
printf("%d %d\n", group_count, row_count);

# Rows with different values in the column can have the same computed key.
summarize (rows) by (%a % 2) {
    printf("[");
    subcontext {
        printf("%s", %b);
    }
    printf("]");
}
printf("\n");

# Compare keys by legacy soft equality. Print the members so equal-looking keys cannot hide a split.
summarize ({"k": (NOTHING, NULL, NOTHING, NULL, 1, "1"), "id": ("a", "b", "c", "d", "e", "f")}) by (%k) {
    printf("[");
    subcontext {
        printf("%s", %id);
    }
    printf("]");
}
printf("\n");

# Fail after processing the first row and check that the enclosing context is restored.
sub checkedKey(int key, string clause) {
    if (key == 1) {
        throw "KEY-ERROR", clause;
    }
    return key;
}

context ({"outer": (42,)}) {
    try {
        summarize (rows) by (%a) where (checkedKey(%a, "where")) {
            printf("unexpected");
        }
    } catch (hash ex) {
        printf("%s:%s:%d\n", ex.err, ex.desc, %outer);
    }
    try {
        summarize (rows) by (%a) sortBy (checkedKey(%a, "sortBy")) {
            printf("unexpected");
        }
    } catch (hash ex) {
        printf("%s:%s:%d\n", ex.err, ex.desc, %outer);
    }
    try {
        summarize (rows) by (checkedKey(%a, "by")) {
            printf("unexpected");
        }
    } catch (hash ex) {
        printf("%s:%s:%d\n", ex.err, ex.desc, %outer);
    }
}
