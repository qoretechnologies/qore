# fixture of functional-weak-elements-entries.qtest: the loops that keep their state over a list whose entries have
# another type than the list's declared element type

%modern

# a list of another element type than declared (an override): map, map with select, select and foldl give the result
# of each mode's named limit; a map whose expression is a conditional expression with the element as a branch raises
# in every mode; only the type of a result or the error is printed
class IntListBase {
    list<int> get() {
        return (1, 2);
    }
}

class IntListOverride inherits IntListBase {
    auto get() {
        return ("a", "b");
    }
}

class FloatListBase {
    list<float> get() {
        return (1.5, 2.5);
    }
}

class FloatListOverride inherits FloatListBase {
    auto get() {
        return ("a", "b");
    }
}

sub entry_ok(string name, auto v) {
    printf("%s: %s\n", name, v.fullType());
}

sub entry_err(string name, hash<ExceptionInfo> ex) {
    printf("%s: %s\n", name, ex.err);
}

sub int_entries(IntListBase b, bool c) {
    try { entry_ok("int map", map $1, b.get()); } catch (hash<ExceptionInfo> ex) { entry_err("int map", ex); }
    try { entry_ok("int map-select", map $1, b.get(), c); } catch (hash<ExceptionInfo> ex) { entry_err("int map-select", ex); }
    try { entry_ok("int map ?:", map (c ? $1 : 0), b.get()); } catch (hash<ExceptionInfo> ex) { entry_err("int map ?:", ex); }
    try { entry_ok("int select", select b.get(), c); } catch (hash<ExceptionInfo> ex) { entry_err("int select", ex); }
    try { entry_ok("int foldl", foldl $2, b.get()); } catch (hash<ExceptionInfo> ex) { entry_err("int foldl", ex); }
}

sub float_entries(FloatListBase b, bool c) {
    try { entry_ok("float map", map $1, b.get()); } catch (hash<ExceptionInfo> ex) { entry_err("float map", ex); }
    try { entry_ok("float map-select", map $1, b.get(), c); } catch (hash<ExceptionInfo> ex) { entry_err("float map-select", ex); }
    try { entry_ok("float map ?:", map (c ? $1 : 0.0), b.get()); } catch (hash<ExceptionInfo> ex) { entry_err("float map ?:", ex); }
    try { entry_ok("float select", select b.get(), c); } catch (hash<ExceptionInfo> ex) { entry_err("float select", ex); }
    try { entry_ok("float foldl", foldl $2, b.get()); } catch (hash<ExceptionInfo> ex) { entry_err("float foldl", ex); }
}

int_entries(new IntListOverride(), True);
float_entries(new FloatListOverride(), True);
int_entries(new IntListBase(), True);
float_entries(new FloatListBase(), True);
