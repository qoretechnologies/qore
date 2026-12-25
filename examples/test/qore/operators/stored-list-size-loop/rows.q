# the program of stored-list-size-loop.qtest: loops that read the elements of a local list up to a size read
# before the loop, while code between can change the list; each function prints its result

string sub for_bound_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) {  }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) {  }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) {  }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) {  }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) {  }
    }
    return sprintf("%y", r);
}

string sub for_size_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) {  }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) {  }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_none(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) {  }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { shift l; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { shift l; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) { shift l; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) { shift l; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { shift l; }
    }
    return sprintf("%y", r);
}

string sub for_size_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { shift l; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { shift l; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_shift(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { shift l; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { pop l; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { pop l; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) { pop l; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) { pop l; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { pop l; }
    }
    return sprintf("%y", r);
}

string sub for_size_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { pop l; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { pop l; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_pop(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { pop l; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) { splice l, 1, 3; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) { splice l, 1, 3; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { splice l, 1, 3; }
    }
    return sprintf("%y", r);
}

string sub for_size_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_splice(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) { extract l, 0, 4; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) { extract l, 0, 4; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { extract l, 0, 4; }
    }
    return sprintf("%y", r);
}

string sub for_size_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_extract(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { remove l[5]; remove l[4]; remove l[3]; }
    }
    return sprintf("%y", r);
}

string sub for_size_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_remove(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { l = (); }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { l = (); }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) { l = (); }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) { l = (); }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { l = (); }
    }
    return sprintf("%y", r);
}

string sub for_size_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { l = (); }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { l = (); }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_clear(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { l = (); }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { l += 7; l += 7; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    if (c) { l += 7; l += 7; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int s = l.size() - 1;
    if (c) { l += 7; l += 7; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int i = l.size() - 1;
    if (c) { l += 7; l += 7; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { l += 7; l += 7; }
    }
    return sprintf("%y", r);
}

string sub for_size_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { l += 7; l += 7; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { l += 7; l += 7; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_own_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l += 7; l += 7; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_int_grow(bool c) {
    list<int> l = (1, 2, 3, 4, 5, 6);
    int r = 0;
    if (c) { l += 7; l += 7; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) {  }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) {  }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) {  }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) {  }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) {  }
    }
    return sprintf("%y", r);
}

string sub for_size_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) {  }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) {  }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_none(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) {  }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { shift l; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { shift l; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) { shift l; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) { shift l; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { shift l; }
    }
    return sprintf("%y", r);
}

string sub for_size_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { shift l; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { shift l; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_shift(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { shift l; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { pop l; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { pop l; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) { pop l; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) { pop l; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { pop l; }
    }
    return sprintf("%y", r);
}

string sub for_size_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { pop l; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { pop l; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_pop(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { pop l; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) { splice l, 1, 3; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) { splice l, 1, 3; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { splice l, 1, 3; }
    }
    return sprintf("%y", r);
}

string sub for_size_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_splice(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) { extract l, 0, 4; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) { extract l, 0, 4; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { extract l, 0, 4; }
    }
    return sprintf("%y", r);
}

string sub for_size_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_extract(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { remove l[5]; remove l[4]; remove l[3]; }
    }
    return sprintf("%y", r);
}

string sub for_size_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_remove(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { l = (); }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { l = (); }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) { l = (); }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) { l = (); }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { l = (); }
    }
    return sprintf("%y", r);
}

string sub for_size_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { l = (); }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { l = (); }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_clear(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { l = (); }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { l += 7.5; l += 7.5; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    if (c) { l += 7.5; l += 7.5; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int s = l.size() - 1;
    if (c) { l += 7.5; l += 7.5; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int i = l.size() - 1;
    if (c) { l += 7.5; l += 7.5; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { l += 7.5; l += 7.5; }
    }
    return sprintf("%y", r);
}

string sub for_size_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { l += 7.5; l += 7.5; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { l += 7.5; l += 7.5; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_own_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l += 7.5; l += 7.5; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_float_grow(bool c) {
    list<float> l = (1.5, 2.5, 3.5, 4.5, 5.5, 6.5);
    float r = 0.0;
    if (c) { l += 7.5; l += 7.5; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) {  }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) {  }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) {  }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) {  }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) {  }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) {  }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) {  }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_size_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_none(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) {  }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { shift l; }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { shift l; }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) { shift l; }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) { shift l; }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) { shift l; }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { shift l; }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { shift l; }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_size_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_shift(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { shift l; }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { pop l; }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { pop l; }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) { pop l; }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) { pop l; }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) { pop l; }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { pop l; }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { pop l; }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_size_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_pop(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { pop l; }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) { splice l, 1, 3; }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) { splice l, 1, 3; }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) { splice l, 1, 3; }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_size_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_splice(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) { extract l, 0, 4; }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) { extract l, 0, 4; }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) { extract l, 0, 4; }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_size_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_extract(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) { remove l[5]; remove l[4]; remove l[3]; }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_size_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_remove(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { l = (); }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { l = (); }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) { l = (); }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) { l = (); }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) { l = (); }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { l = (); }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { l = (); }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_size_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_clear(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { l = (); }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { l += True; l += True; }
    for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_bound_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    if (c) { l += True; l += True; }
    int i = 0;
    while (i < e) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub for_down_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int s = l.size() - 1;
    if (c) { l += True; l += True; }
    for (int i = s; i >= 0; --i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_down_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int i = l.size() - 1;
    if (c) { l += True; l += True; }
    while (i >= 0) { if (l[i]) { r += i + 1; } --i; }
    return sprintf("%y", r);
}

string sub outer_bound_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { if (l[i]) { r += i + 1; } }
        if (c) { l += True; l += True; }
    }
    return sprintf("%y", r);
}

string sub for_size_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { l += True; l += True; }
    for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub while_size_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { l += True; l += True; }
    int i = 0;
    while (i < l.size()) { if (l[i]) { r += i + 1; } ++i; }
    return sprintf("%y", r);
}

string sub nested_own_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l += True; l += True; }
            for (int i = 0; i < l.size(); ++i) { if (l[i]) { r += i + 1; } }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_bool_grow(bool c) {
    list<bool> l = (True, False, True, True, False, True);
    int r = 0;
    if (c) { l += True; l += True; }
    for (int i = 0; i < l.size(); i += 2) { if (l[i]) { r += i + 1; } }
    return sprintf("%y", r);
}

string sub for_bound_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) {  }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) {  }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) {  }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) {  }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) {  }
    }
    return sprintf("%y", r);
}

string sub for_size_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) {  }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) {  }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) {  }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_none(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) {  }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { shift l; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { shift l; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) { shift l; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) { shift l; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { shift l; }
    }
    return sprintf("%y", r);
}

string sub for_size_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { shift l; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { shift l; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { shift l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_shift(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { shift l; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { pop l; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { pop l; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) { pop l; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) { pop l; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { pop l; }
    }
    return sprintf("%y", r);
}

string sub for_size_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { pop l; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { pop l; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { pop l; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_pop(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { pop l; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) { splice l, 1, 3; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) { splice l, 1, 3; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { splice l, 1, 3; }
    }
    return sprintf("%y", r);
}

string sub for_size_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { splice l, 1, 3; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { splice l, 1, 3; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_splice(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { splice l, 1, 3; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) { extract l, 0, 4; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) { extract l, 0, 4; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { extract l, 0, 4; }
    }
    return sprintf("%y", r);
}

string sub for_size_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { extract l, 0, 4; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { extract l, 0, 4; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_extract(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { extract l, 0, 4; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { remove l[5]; remove l[4]; remove l[3]; }
    }
    return sprintf("%y", r);
}

string sub for_size_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { remove l[5]; remove l[4]; remove l[3]; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_remove(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { remove l[5]; remove l[4]; remove l[3]; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { l = (); }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { l = (); }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) { l = (); }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) { l = (); }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { l = (); }
    }
    return sprintf("%y", r);
}

string sub for_size_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { l = (); }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { l = (); }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_size_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; while (False) {} }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub nested_own_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l = (); }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_clear(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { l = (); }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

string sub for_bound_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { l += "g"; l += "g"; }
    for (int i = 0; i < e; ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_bound_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    if (c) { l += "g"; l += "g"; }
    int i = 0;
    while (i < e) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub for_down_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int s = l.size() - 1;
    if (c) { l += "g"; l += "g"; }
    for (int i = s; i >= 0; --i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_down_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int i = l.size() - 1;
    if (c) { l += "g"; l += "g"; }
    while (i >= 0) { r += l[i]; --i; }
    return sprintf("%y", r);
}

string sub outer_bound_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    int e = l.size();
    for (int k = 0; k < 2; ++k) {
        for (int i = 0; i < e; ++i) { r += l[i]; }
        if (c) { l += "g"; l += "g"; }
    }
    return sprintf("%y", r);
}

string sub for_size_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { l += "g"; l += "g"; }
    for (int i = 0; i < l.size(); ++i) { r += l[i]; }
    return sprintf("%y", r);
}

string sub while_size_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { l += "g"; l += "g"; }
    int i = 0;
    while (i < l.size()) { r += l[i]; ++i; }
    return sprintf("%y", r);
}

string sub nested_own_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    for (int k = 0; k < l.size(); ++k) {
        {
            if (c) { l += "g"; l += "g"; }
            for (int i = 0; i < l.size(); ++i) { r += l[i]; }
        }
        break;
    }
    return sprintf("%y", r);
}

string sub step_size_string_grow(bool c) {
    list<string> l = ("a", "bb", "ccc", "dddd", "eeeee", "ffffff");
    string r = "";
    if (c) { l += "g"; l += "g"; }
    for (int i = 0; i < l.size(); i += 2) { r += l[i]; }
    return sprintf("%y", r);
}

const RowFunctions = (
    "for_bound_int_none", "while_bound_int_none", "for_down_int_none", "while_down_int_none",
    "outer_bound_int_none", "for_size_int_none", "while_size_int_none", "nested_size_int_none",
    "nested_own_int_none", "step_size_int_none", "for_bound_int_shift", "while_bound_int_shift",
    "for_down_int_shift", "while_down_int_shift", "outer_bound_int_shift", "for_size_int_shift",
    "while_size_int_shift", "nested_size_int_shift", "nested_own_int_shift", "step_size_int_shift",
    "for_bound_int_pop", "while_bound_int_pop", "for_down_int_pop", "while_down_int_pop",
    "outer_bound_int_pop", "for_size_int_pop", "while_size_int_pop", "nested_size_int_pop",
    "nested_own_int_pop", "step_size_int_pop", "for_bound_int_splice", "while_bound_int_splice",
    "for_down_int_splice", "while_down_int_splice", "outer_bound_int_splice", "for_size_int_splice",
    "while_size_int_splice", "nested_size_int_splice", "nested_own_int_splice", "step_size_int_splice",
    "for_bound_int_extract", "while_bound_int_extract", "for_down_int_extract", "while_down_int_extract",
    "outer_bound_int_extract", "for_size_int_extract", "while_size_int_extract", "nested_size_int_extract",
    "nested_own_int_extract", "step_size_int_extract", "for_bound_int_remove", "while_bound_int_remove",
    "for_down_int_remove", "while_down_int_remove", "outer_bound_int_remove", "for_size_int_remove",
    "while_size_int_remove", "nested_size_int_remove", "nested_own_int_remove", "step_size_int_remove",
    "for_bound_int_clear", "while_bound_int_clear", "for_down_int_clear", "while_down_int_clear",
    "outer_bound_int_clear", "for_size_int_clear", "while_size_int_clear", "nested_size_int_clear",
    "nested_own_int_clear", "step_size_int_clear", "for_bound_int_grow", "while_bound_int_grow",
    "for_down_int_grow", "while_down_int_grow", "outer_bound_int_grow", "for_size_int_grow",
    "while_size_int_grow", "nested_own_int_grow", "step_size_int_grow", "for_bound_float_none",
    "while_bound_float_none", "for_down_float_none", "while_down_float_none", "outer_bound_float_none",
    "for_size_float_none", "while_size_float_none", "nested_size_float_none", "nested_own_float_none",
    "step_size_float_none", "for_bound_float_shift", "while_bound_float_shift", "for_down_float_shift",
    "while_down_float_shift", "outer_bound_float_shift", "for_size_float_shift", "while_size_float_shift",
    "nested_size_float_shift", "nested_own_float_shift", "step_size_float_shift", "for_bound_float_pop",
    "while_bound_float_pop", "for_down_float_pop", "while_down_float_pop", "outer_bound_float_pop",
    "for_size_float_pop", "while_size_float_pop", "nested_size_float_pop", "nested_own_float_pop",
    "step_size_float_pop", "for_bound_float_splice", "while_bound_float_splice", "for_down_float_splice",
    "while_down_float_splice", "outer_bound_float_splice", "for_size_float_splice", "while_size_float_splice",
    "nested_size_float_splice", "nested_own_float_splice", "step_size_float_splice", "for_bound_float_extract",
    "while_bound_float_extract", "for_down_float_extract", "while_down_float_extract", "outer_bound_float_extract",
    "for_size_float_extract", "while_size_float_extract", "nested_size_float_extract", "nested_own_float_extract",
    "step_size_float_extract", "for_bound_float_remove", "while_bound_float_remove", "for_down_float_remove",
    "while_down_float_remove", "outer_bound_float_remove", "for_size_float_remove", "while_size_float_remove",
    "nested_size_float_remove", "nested_own_float_remove", "step_size_float_remove", "for_bound_float_clear",
    "while_bound_float_clear", "for_down_float_clear", "while_down_float_clear", "outer_bound_float_clear",
    "for_size_float_clear", "while_size_float_clear", "nested_size_float_clear", "nested_own_float_clear",
    "step_size_float_clear", "for_bound_float_grow", "while_bound_float_grow", "for_down_float_grow",
    "while_down_float_grow", "outer_bound_float_grow", "for_size_float_grow", "while_size_float_grow",
    "nested_own_float_grow", "step_size_float_grow", "for_bound_bool_none", "while_bound_bool_none",
    "for_down_bool_none", "while_down_bool_none", "outer_bound_bool_none", "for_size_bool_none",
    "while_size_bool_none", "nested_size_bool_none", "nested_own_bool_none", "step_size_bool_none",
    "for_bound_bool_shift", "while_bound_bool_shift", "for_down_bool_shift", "while_down_bool_shift",
    "outer_bound_bool_shift", "for_size_bool_shift", "while_size_bool_shift", "nested_size_bool_shift",
    "nested_own_bool_shift", "step_size_bool_shift", "for_bound_bool_pop", "while_bound_bool_pop",
    "for_down_bool_pop", "while_down_bool_pop", "outer_bound_bool_pop", "for_size_bool_pop",
    "while_size_bool_pop", "nested_size_bool_pop", "nested_own_bool_pop", "step_size_bool_pop",
    "for_bound_bool_splice", "while_bound_bool_splice", "for_down_bool_splice", "while_down_bool_splice",
    "outer_bound_bool_splice", "for_size_bool_splice", "while_size_bool_splice", "nested_size_bool_splice",
    "nested_own_bool_splice", "step_size_bool_splice", "for_bound_bool_extract", "while_bound_bool_extract",
    "for_down_bool_extract", "while_down_bool_extract", "outer_bound_bool_extract", "for_size_bool_extract",
    "while_size_bool_extract", "nested_size_bool_extract", "nested_own_bool_extract", "step_size_bool_extract",
    "for_bound_bool_remove", "while_bound_bool_remove", "for_down_bool_remove", "while_down_bool_remove",
    "outer_bound_bool_remove", "for_size_bool_remove", "while_size_bool_remove", "nested_size_bool_remove",
    "nested_own_bool_remove", "step_size_bool_remove", "for_bound_bool_clear", "while_bound_bool_clear",
    "for_down_bool_clear", "while_down_bool_clear", "outer_bound_bool_clear", "for_size_bool_clear",
    "while_size_bool_clear", "nested_size_bool_clear", "nested_own_bool_clear", "step_size_bool_clear",
    "for_bound_bool_grow", "while_bound_bool_grow", "for_down_bool_grow", "while_down_bool_grow",
    "outer_bound_bool_grow", "for_size_bool_grow", "while_size_bool_grow", "nested_own_bool_grow",
    "step_size_bool_grow", "for_bound_string_none", "while_bound_string_none", "for_down_string_none",
    "while_down_string_none", "outer_bound_string_none", "for_size_string_none", "while_size_string_none",
    "nested_size_string_none", "nested_own_string_none", "step_size_string_none", "for_bound_string_shift",
    "while_bound_string_shift", "for_down_string_shift", "while_down_string_shift", "outer_bound_string_shift",
    "for_size_string_shift", "while_size_string_shift", "nested_size_string_shift", "nested_own_string_shift",
    "step_size_string_shift", "for_bound_string_pop", "while_bound_string_pop", "for_down_string_pop",
    "while_down_string_pop", "outer_bound_string_pop", "for_size_string_pop", "while_size_string_pop",
    "nested_size_string_pop", "nested_own_string_pop", "step_size_string_pop", "for_bound_string_splice",
    "while_bound_string_splice", "for_down_string_splice", "while_down_string_splice", "outer_bound_string_splice",
    "for_size_string_splice", "while_size_string_splice", "nested_size_string_splice", "nested_own_string_splice",
    "step_size_string_splice", "for_bound_string_extract", "while_bound_string_extract", "for_down_string_extract",
    "while_down_string_extract", "outer_bound_string_extract", "for_size_string_extract", "while_size_string_extract",
    "nested_size_string_extract", "nested_own_string_extract", "step_size_string_extract", "for_bound_string_remove",
    "while_bound_string_remove", "for_down_string_remove", "while_down_string_remove", "outer_bound_string_remove",
    "for_size_string_remove", "while_size_string_remove", "nested_size_string_remove", "nested_own_string_remove",
    "step_size_string_remove", "for_bound_string_clear", "while_bound_string_clear", "for_down_string_clear",
    "while_down_string_clear", "outer_bound_string_clear", "for_size_string_clear", "while_size_string_clear",
    "nested_size_string_clear", "nested_own_string_clear", "step_size_string_clear", "for_bound_string_grow",
    "while_bound_string_grow", "for_down_string_grow", "while_down_string_grow", "outer_bound_string_grow",
    "for_size_string_grow", "while_size_string_grow", "nested_own_string_grow", "step_size_string_grow",
);

#! returns one line for each function, run without the change, or with it if \a c: "<function>.<c>=<result>"
list<string> sub rows(bool c) {
    list<string> rv = ();
    foreach string f in (RowFunctions) {
        {
            string r;
            try {
                r = call_function(f, c);
            } catch (hash<ExceptionInfo> ex) {
                r = ex.err;
            }
            rv += sprintf("%s.%s=%s", f, c ? "changed" : "unchanged", r);
        }
    }
    return rv;
}
