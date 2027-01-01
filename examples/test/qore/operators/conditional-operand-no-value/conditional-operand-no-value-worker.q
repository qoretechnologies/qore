# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# uses a local int or float variable that has no value (deleted, never assigned, or deleted on one path) as an operand
# of the ?: operator, uses the result in expressions, and prints the type and value of each, which
# conditional-operand-no-value.qtest checks
%modern
%disable-warning unassigned-variable

auto sub list_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return ((n ? b : v), 1);
}

auto sub list_same_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return ((n ? v : v), 1);
}

auto sub list_nested_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return ((n ? v : v), 1)[0];
}

auto sub add_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return (n ? v : v) + 1;
}

auto sub sub_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return (n ? v : v) - 1;
}

auto sub mul_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return (n ? v : v) * 2;
}

auto sub right_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return 1 - (n ? v : v);
}

auto sub minus_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return -(n ? v : v);
}

auto sub two_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_deleted_int(bool n, int b) {
    int v = b;
    delete v;
    auto r = (n ? v : v);
    return r - 1;
}

auto sub list_unassigned_int(bool n, int b) {
    int v;
    return ((n ? b : v), 1);
}

auto sub list_same_unassigned_int(bool n, int b) {
    int v;
    return ((n ? v : v), 1);
}

auto sub list_nested_unassigned_int(bool n, int b) {
    int v;
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_unassigned_int(bool n, int b) {
    int v;
    return ((n ? v : v), 1)[0];
}

auto sub add_unassigned_int(bool n, int b) {
    int v;
    return (n ? v : v) + 1;
}

auto sub sub_unassigned_int(bool n, int b) {
    int v;
    return (n ? v : v) - 1;
}

auto sub mul_unassigned_int(bool n, int b) {
    int v;
    return (n ? v : v) * 2;
}

auto sub right_unassigned_int(bool n, int b) {
    int v;
    return 1 - (n ? v : v);
}

auto sub minus_unassigned_int(bool n, int b) {
    int v;
    return -(n ? v : v);
}

auto sub two_unassigned_int(bool n, int b) {
    int v;
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_unassigned_int(bool n, int b) {
    int v;
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_unassigned_int(bool n, int b) {
    int v;
    auto r = (n ? v : v);
    return r - 1;
}

auto sub list_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return ((n ? b : v), 1);
}

auto sub list_same_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return ((n ? v : v), 1);
}

auto sub list_nested_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return ((n ? v : v), 1)[0];
}

auto sub add_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) + 1;
}

auto sub sub_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) - 1;
}

auto sub mul_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) * 2;
}

auto sub right_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return 1 - (n ? v : v);
}

auto sub minus_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return -(n ? v : v);
}

auto sub two_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_one_path_int(bool n, int b) {
    int v = b;
    if (!n) {
        delete v;
    }
    auto r = (n ? v : v);
    return r - 1;
}

auto sub list_value_int(bool n, int b) {
    int v = b;
    return ((n ? b : v), 1);
}

auto sub list_same_value_int(bool n, int b) {
    int v = b;
    return ((n ? v : v), 1);
}

auto sub list_nested_value_int(bool n, int b) {
    int v = b;
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_value_int(bool n, int b) {
    int v = b;
    return ((n ? v : v), 1)[0];
}

auto sub add_value_int(bool n, int b) {
    int v = b;
    return (n ? v : v) + 1;
}

auto sub sub_value_int(bool n, int b) {
    int v = b;
    return (n ? v : v) - 1;
}

auto sub mul_value_int(bool n, int b) {
    int v = b;
    return (n ? v : v) * 2;
}

auto sub right_value_int(bool n, int b) {
    int v = b;
    return 1 - (n ? v : v);
}

auto sub minus_value_int(bool n, int b) {
    int v = b;
    return -(n ? v : v);
}

auto sub two_value_int(bool n, int b) {
    int v = b;
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_value_int(bool n, int b) {
    int v = b;
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_value_int(bool n, int b) {
    int v = b;
    auto r = (n ? v : v);
    return r - 1;
}

auto sub list_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return ((n ? b : v), 1);
}

auto sub list_same_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return ((n ? v : v), 1);
}

auto sub list_nested_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return ((n ? v : v), 1)[0];
}

auto sub add_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return (n ? v : v) + 1;
}

auto sub sub_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return (n ? v : v) - 1;
}

auto sub mul_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return (n ? v : v) * 2;
}

auto sub right_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return 1 - (n ? v : v);
}

auto sub minus_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return -(n ? v : v);
}

auto sub two_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_deleted_float(bool n, float b) {
    float v = b;
    delete v;
    auto r = (n ? v : v);
    return r - 1;
}

auto sub list_unassigned_float(bool n, float b) {
    float v;
    return ((n ? b : v), 1);
}

auto sub list_same_unassigned_float(bool n, float b) {
    float v;
    return ((n ? v : v), 1);
}

auto sub list_nested_unassigned_float(bool n, float b) {
    float v;
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_unassigned_float(bool n, float b) {
    float v;
    return ((n ? v : v), 1)[0];
}

auto sub add_unassigned_float(bool n, float b) {
    float v;
    return (n ? v : v) + 1;
}

auto sub sub_unassigned_float(bool n, float b) {
    float v;
    return (n ? v : v) - 1;
}

auto sub mul_unassigned_float(bool n, float b) {
    float v;
    return (n ? v : v) * 2;
}

auto sub right_unassigned_float(bool n, float b) {
    float v;
    return 1 - (n ? v : v);
}

auto sub minus_unassigned_float(bool n, float b) {
    float v;
    return -(n ? v : v);
}

auto sub two_unassigned_float(bool n, float b) {
    float v;
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_unassigned_float(bool n, float b) {
    float v;
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_unassigned_float(bool n, float b) {
    float v;
    auto r = (n ? v : v);
    return r - 1;
}

auto sub list_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return ((n ? b : v), 1);
}

auto sub list_same_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return ((n ? v : v), 1);
}

auto sub list_nested_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return ((n ? v : v), 1)[0];
}

auto sub add_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) + 1;
}

auto sub sub_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) - 1;
}

auto sub mul_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) * 2;
}

auto sub right_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return 1 - (n ? v : v);
}

auto sub minus_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return -(n ? v : v);
}

auto sub two_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_one_path_float(bool n, float b) {
    float v = b;
    if (!n) {
        delete v;
    }
    auto r = (n ? v : v);
    return r - 1;
}

auto sub list_value_float(bool n, float b) {
    float v = b;
    return ((n ? b : v), 1);
}

auto sub list_same_value_float(bool n, float b) {
    float v = b;
    return ((n ? v : v), 1);
}

auto sub list_nested_value_float(bool n, float b) {
    float v = b;
    return ((n ? b : (n ? b : v)), 1);
}

auto sub element_value_float(bool n, float b) {
    float v = b;
    return ((n ? v : v), 1)[0];
}

auto sub add_value_float(bool n, float b) {
    float v = b;
    return (n ? v : v) + 1;
}

auto sub sub_value_float(bool n, float b) {
    float v = b;
    return (n ? v : v) - 1;
}

auto sub mul_value_float(bool n, float b) {
    float v = b;
    return (n ? v : v) * 2;
}

auto sub right_value_float(bool n, float b) {
    float v = b;
    return 1 - (n ? v : v);
}

auto sub minus_value_float(bool n, float b) {
    float v = b;
    return -(n ? v : v);
}

auto sub two_value_float(bool n, float b) {
    float v = b;
    return (n ? v : v) + (n ? v : v);
}

auto sub nested_value_float(bool n, float b) {
    float v = b;
    return (n ? b : (n ? b : v)) - 1;
}

auto sub assigned_value_float(bool n, float b) {
    float v = b;
    auto r = (n ? v : v);
    return r - 1;
}

sub show(string name, code c, auto b) {
    try {
        auto v = c(False, b);
        printf("%s: %s %y\n", name, v.fullType(), v);
    } catch (hash<ExceptionInfo> ex) {
        printf("%s: %s\n", name, ex.err);
    }
}

show("list_deleted_int", \list_deleted_int(), 7);
show("list_same_deleted_int", \list_same_deleted_int(), 7);
show("list_nested_deleted_int", \list_nested_deleted_int(), 7);
show("element_deleted_int", \element_deleted_int(), 7);
show("add_deleted_int", \add_deleted_int(), 7);
show("sub_deleted_int", \sub_deleted_int(), 7);
show("mul_deleted_int", \mul_deleted_int(), 7);
show("right_deleted_int", \right_deleted_int(), 7);
show("minus_deleted_int", \minus_deleted_int(), 7);
show("two_deleted_int", \two_deleted_int(), 7);
show("nested_deleted_int", \nested_deleted_int(), 7);
show("assigned_deleted_int", \assigned_deleted_int(), 7);
show("list_unassigned_int", \list_unassigned_int(), 7);
show("list_same_unassigned_int", \list_same_unassigned_int(), 7);
show("list_nested_unassigned_int", \list_nested_unassigned_int(), 7);
show("element_unassigned_int", \element_unassigned_int(), 7);
show("add_unassigned_int", \add_unassigned_int(), 7);
show("sub_unassigned_int", \sub_unassigned_int(), 7);
show("mul_unassigned_int", \mul_unassigned_int(), 7);
show("right_unassigned_int", \right_unassigned_int(), 7);
show("minus_unassigned_int", \minus_unassigned_int(), 7);
show("two_unassigned_int", \two_unassigned_int(), 7);
show("nested_unassigned_int", \nested_unassigned_int(), 7);
show("assigned_unassigned_int", \assigned_unassigned_int(), 7);
show("list_one_path_int", \list_one_path_int(), 7);
show("list_same_one_path_int", \list_same_one_path_int(), 7);
show("list_nested_one_path_int", \list_nested_one_path_int(), 7);
show("element_one_path_int", \element_one_path_int(), 7);
show("add_one_path_int", \add_one_path_int(), 7);
show("sub_one_path_int", \sub_one_path_int(), 7);
show("mul_one_path_int", \mul_one_path_int(), 7);
show("right_one_path_int", \right_one_path_int(), 7);
show("minus_one_path_int", \minus_one_path_int(), 7);
show("two_one_path_int", \two_one_path_int(), 7);
show("nested_one_path_int", \nested_one_path_int(), 7);
show("assigned_one_path_int", \assigned_one_path_int(), 7);
show("list_value_int", \list_value_int(), 7);
show("list_same_value_int", \list_same_value_int(), 7);
show("list_nested_value_int", \list_nested_value_int(), 7);
show("element_value_int", \element_value_int(), 7);
show("add_value_int", \add_value_int(), 7);
show("sub_value_int", \sub_value_int(), 7);
show("mul_value_int", \mul_value_int(), 7);
show("right_value_int", \right_value_int(), 7);
show("minus_value_int", \minus_value_int(), 7);
show("two_value_int", \two_value_int(), 7);
show("nested_value_int", \nested_value_int(), 7);
show("assigned_value_int", \assigned_value_int(), 7);
show("list_deleted_float", \list_deleted_float(), 2.5);
show("list_same_deleted_float", \list_same_deleted_float(), 2.5);
show("list_nested_deleted_float", \list_nested_deleted_float(), 2.5);
show("element_deleted_float", \element_deleted_float(), 2.5);
show("add_deleted_float", \add_deleted_float(), 2.5);
show("sub_deleted_float", \sub_deleted_float(), 2.5);
show("mul_deleted_float", \mul_deleted_float(), 2.5);
show("right_deleted_float", \right_deleted_float(), 2.5);
show("minus_deleted_float", \minus_deleted_float(), 2.5);
show("two_deleted_float", \two_deleted_float(), 2.5);
show("nested_deleted_float", \nested_deleted_float(), 2.5);
show("assigned_deleted_float", \assigned_deleted_float(), 2.5);
show("list_unassigned_float", \list_unassigned_float(), 2.5);
show("list_same_unassigned_float", \list_same_unassigned_float(), 2.5);
show("list_nested_unassigned_float", \list_nested_unassigned_float(), 2.5);
show("element_unassigned_float", \element_unassigned_float(), 2.5);
show("add_unassigned_float", \add_unassigned_float(), 2.5);
show("sub_unassigned_float", \sub_unassigned_float(), 2.5);
show("mul_unassigned_float", \mul_unassigned_float(), 2.5);
show("right_unassigned_float", \right_unassigned_float(), 2.5);
show("minus_unassigned_float", \minus_unassigned_float(), 2.5);
show("two_unassigned_float", \two_unassigned_float(), 2.5);
show("nested_unassigned_float", \nested_unassigned_float(), 2.5);
show("assigned_unassigned_float", \assigned_unassigned_float(), 2.5);
show("list_one_path_float", \list_one_path_float(), 2.5);
show("list_same_one_path_float", \list_same_one_path_float(), 2.5);
show("list_nested_one_path_float", \list_nested_one_path_float(), 2.5);
show("element_one_path_float", \element_one_path_float(), 2.5);
show("add_one_path_float", \add_one_path_float(), 2.5);
show("sub_one_path_float", \sub_one_path_float(), 2.5);
show("mul_one_path_float", \mul_one_path_float(), 2.5);
show("right_one_path_float", \right_one_path_float(), 2.5);
show("minus_one_path_float", \minus_one_path_float(), 2.5);
show("two_one_path_float", \two_one_path_float(), 2.5);
show("nested_one_path_float", \nested_one_path_float(), 2.5);
show("assigned_one_path_float", \assigned_one_path_float(), 2.5);
show("list_value_float", \list_value_float(), 2.5);
show("list_same_value_float", \list_same_value_float(), 2.5);
show("list_nested_value_float", \list_nested_value_float(), 2.5);
show("element_value_float", \element_value_float(), 2.5);
show("add_value_float", \add_value_float(), 2.5);
show("sub_value_float", \sub_value_float(), 2.5);
show("mul_value_float", \mul_value_float(), 2.5);
show("right_value_float", \right_value_float(), 2.5);
show("minus_value_float", \minus_value_float(), 2.5);
show("two_value_float", \two_value_float(), 2.5);
show("nested_value_float", \nested_value_float(), 2.5);
show("assigned_value_float", \assigned_value_float(), 2.5);
