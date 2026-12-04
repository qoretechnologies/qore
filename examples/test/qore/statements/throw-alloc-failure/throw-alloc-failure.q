%modern

# the code of throw-alloc-failure.qtest, run in every execution mode and compiled with qcc: the exception of a throw
# or rethrow statement is created with the n-th creation of a hash member armed to fail (dbg_fail_allocation(n, -1),
# debug builds of the library only), which fails the creation of its call stack; each line shows the exception that
# was caught and where: "same" is a try block of the function of the statement, "caller" the try block of its caller

enum TestEnum {
    A = 1,
    B = 2,
}

sub arm(int n) {
    dbg_fail_allocation(n, -1);
}

sub disarm() {
    dbg_fail_allocation(0, -1);
}

# a throw in one try block
string sub throwOneTry(int n) {
    try {
        arm(n);
        throw "TEST-ERROR", "one try block";
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        return "same " + ex.err;
    }
}

# a throw in two try blocks with arguments of an enum type, rethrown by the inner catch block with the hook armed again
string sub throwTwoTries(int n) {
    string inner;
    try {
        try {
            arm(n);
            throw "TEST-ERROR", TestEnum::A, TestEnum::B;
        } catch (hash<ExceptionInfo> ex) {
            disarm();
            inner = ex.err;
            arm(n);
            rethrow;
        }
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        return sprintf("same %s %s", inner, ex.err);
    }
}

# a rethrow with arguments, which replace the error and description of the exception
string sub rethrowArgs(int n) {
    try {
        try {
            throw "TEST-ERROR", "rethrown with arguments";
        } catch (hash<ExceptionInfo> ex) {
            arm(n);
            rethrow "NEW-ERROR", "the new description";
        }
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        return "same " + ex.err;
    }
}

# a throw in a function without a try block: the exception leaves it for its caller
string sub throwNoTry(int n) {
    arm(n);
    throw "TEST-ERROR", "no try block";
}

string sub callNoTry(int n) {
    try {
        return throwNoTry(n);
    } catch (hash<ExceptionInfo> ex) {
        disarm();
        return "caller " + ex.err;
    }
}

const Cases = {
    "throwOneTry": \throwOneTry(),
    "throwTwoTries": \throwTwoTries(),
    "rethrowArgs": \rethrowArgs(),
    "callNoTry": \callNoTry(),
};

# each function twice: the second run is native code once the jit and tiered modes have compiled it
for (int i = 0; i < 2; ++i) {
    foreach hash<auto> c in (Cases.pairIterator()) {
        foreach int n in ((1, 2, 3, 1000000)) {
            string res;
            try {
                res = c.value(n);
            } catch (hash<ExceptionInfo> ex) {
                disarm();
                res = "escaped " + ex.err;
            }
            printf("%s n=%d: %s\n", c.key, n, res);
        }
    }
}
