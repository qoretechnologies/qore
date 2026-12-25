%modern

# has a proven type, so that the calls hand their temporaries over to the fast entry
const list<auto> KL = (1, "x");

class Marker {
    private { string label; }
    constructor(string label) { self.label = label; }
    destructor() { printf("release %s\n", label); }
}

int sub consume(any owner, list<auto> values, bool fail) {
    on_exit printf("exit\n");
    int count = values.size();
    if (fail) {
        throw "CONSUME-ERROR";
    }
    values = ();
    printf("cleared\n");
    return count;
}

int sub firstCaller(int i) {
    try {
        return consume((i, new Marker("first")), KL, False);
    } catch (hash<ExceptionInfo> ex) {
        rethrow;
    }
}

int sub secondCaller(int i, bool fail) {
    try {
        return consume((i, new Marker("second")), KL, fail);
    } catch (hash<ExceptionInfo> ex) {
        printf("caught %s\n", ex.err);
        return -1;
    }
}

printf("%d %d %d\n", firstCaller(1), secondCaller(2, False), secondCaller(3, True));
