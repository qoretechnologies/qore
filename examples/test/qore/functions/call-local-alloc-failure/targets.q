# the code of the child Programs of call-local-alloc-failure.qtest (qore#8470): functions whose calls instantiate
# parameters, argv and the locals of their bodies, synchronized ones among them, constructors, methods and a closure,
# the frames that call them through functions that call them directly, and the driver that calls them with an
# instantiation armed to fail (dbg_fail_local_var_instantiation())
#
# Copyright (C) 2026 Qore Technologies, s.r.o.

%modern

#! the Program whose functions drive() calls: this one, unless set (the jit mode: a Program whose code is native)
our *Program target;

int sub locals3() {
    int a = 1;
    int b = 2;
    int c = 3;
    return a + b + c;
}

synchronized int sub sync_locals3() {
    int a = 1;
    int b = 2;
    int c = 3;
    return a + b + c;
}

int sub params3(int a, int b, int c) {
    int x = a;
    int y = b;
    return x + y + c;
}

synchronized int sub sync_params3(int a, int b, int c) {
    int x = a;
    int y = b;
    return x + y + c;
}

# parameters whose arguments the IR interpreter's inline call binds on the runtime stack, as their type is not one that
# takes the argument exactly (qore#8300)
int sub soft3(softint a, softint b, softint c) {
    int x = a;
    int y = b;
    return x + y + c;
}

# a function that reads argv, which the compiled tiers then instantiate for it
int sub va(int a, ...) {
    int x = a;
    return x + argv.size();
}

int sub gen<T>(T v) {
    int a = 1;
    int b = 2;
    return a + b;
}

synchronized int sub sync_gen<T>(T v) {
    int a = 1;
    int b = 2;
    return a + b;
}

class Base3 {
    constructor(int a) {
    }
}

# a constructor with parameters and locals whose base class constructor takes an argument (argv for the arguments of
# the base class constructors), and methods with parameters and locals
class Ctor3 inherits Base3 {
    public {
        int v;
    }

    constructor(int a, int b, int c) : Base3(a) {
        int x = a;
        int y = b;
        v = x + y + c;
    }

    int m(int a, int b) {
        int x = a;
        int y = b;
        return x + y;
    }

    synchronized int sm(int a, int b) {
        int x = a;
        int y = b;
        return x + y;
    }

    static int st(int a, int b) {
        int x = a;
        int y = b;
        return x + y;
    }

    synchronized static int ssm(int a, int b) {
        int x = a;
        int y = b;
        return x + y;
    }

    # a method whose closure reads a member: the closure's call instantiates self as well
    int cm(int a) {
        code c = int sub (int b) {
            int x = b;
            return x + self.v;
        };
        return c(a);
    }

    # a method that takes a reference to self: self is a closure-bound variable of the call
    /** LocalVar::instantiateClosureSelf(): a reference to a variable needs its storage to outlive the frame (as a
        closure's capture of it does); a closure that uses self reaches its object through its object context, so it
        does not make self closure-bound
    */
    int rm() {
        reference<Ctor3> r = \self;
        int x = r.v;
        return x;
    }

    # a method whose closure takes a member as the default value of its parameter: self is bound for the evaluation
    # of the default value
    int dm() {
        code c = int sub (int b = self.v) {
            int x = b;
            return x;
        };
        return c();
    }
}

#! the value of the first member of Init2
int sub one() {
    return 1;
}

# a class whose members are initialized by expressions, which are evaluated with self instantiated
class Init2 {
    public {
        int w = one();
        int u = w + 1;
    }
}

# a constructor without a base class, which a call with arguments that need no conversion runs directly
class Direct2 {
    public {
        int v;
    }

    constructor(int a, int b) {
        int x = a;
        v = x + b;
    }
}

int sub new_ctor3() {
    return (new Ctor3(1, 2, 3)).v;
}

int sub new_direct2() {
    return (new Direct2(1, 2)).v;
}

int sub new_init2() {
    return (new Init2()).u;
}

#! the object whose methods method2() and sync_method2() call
our *Ctor3 the_obj;

#! returns the object whose methods method2() and sync_method2() call, created on the first call
Ctor3 sub get_obj() {
    if (!the_obj) {
        the_obj = new Ctor3(1, 2, 3);
    }
    return the_obj;
}

int sub method2(Ctor3 o) {
    return o.m(1, 2);
}

int sub sync_method2(Ctor3 o) {
    return o.sm(1, 2);
}

int sub sync_static2() {
    return Ctor3::ssm(1, 2);
}

int sub closure_method2(Ctor3 o) {
    return o.cm(1);
}

int sub ref_method(Ctor3 o) {
    return o.rm();
}

int sub default_method(Ctor3 o) {
    return o.dm();
}

int sub closure2() {
    code c = int sub (int a, int b) {
        int x = a;
        return x + b;
    };
    return c(1, 2);
}

# the functions that call a function directly, outside of a try block (a call in a try block is not inlined by the IR
# interpreter): the IR interpreter's inline call, the fast call path of native code, the call of a specialization
int sub via_locals3() {
    return locals3();
}

int sub via_sync_locals3() {
    return sync_locals3();
}

int sub via_params3() {
    return params3(1, 2, 3);
}

int sub via_sync_params3() {
    return sync_params3(1, 2, 3);
}

int sub via_soft3() {
    return soft3(1, 2, 3);
}

int sub via_va() {
    return va(1, 2, 3);
}

int sub via_gen() {
    return gen<int>(1);
}

int sub via_sync_gen() {
    return sync_gen<int>(1);
}

# the functions that native code runs (make_native()) and that call a method, a static method and a closure: the
# fast call paths of native callers (JITRuntime.cpp)
int sub nat_method2() {
    return get_obj().m(1, 2);
}

int sub nat_sync_method2() {
    return get_obj().sm(1, 2);
}

int sub nat_static2() {
    return Ctor3::st(1, 2);
}

int sub nat_sync_static2() {
    return Ctor3::ssm(1, 2);
}

int sub nat_closure2() {
    code c = int sub (int a, int b) {
        int x = a;
        return x + b;
    };
    return c(1, 2);
}

# native code that calls native code: the fast call path of a native caller and callee, whose AST retry (deopt) of
# the callee's body returns to native code
int sub nat_locals3() {
    return locals3();
}

# an on_exit block with locals in native code (qore_rt_exec_on_block_exit())
int sub nat_on_exit() {
    int r = 1;
    {
        on_exit {
            int a = 1;
            int b = 2;
            r += a + b;
        }
    }
    return r;
}

#! calls a function that calls a function directly with the n-th instantiation of a local variable from now on armed
#! to fail, and catches the exception of the call; returns the growth of the stacks in the frame
hash<auto> sub frame(code call, int n) {
    int local_before = qore_test_local_var_stack_size();
    int closure_before = qore_test_closure_var_stack_size();
    *string err;
    int rv;
    try {
        dbg_fail_local_var_instantiation(n);
        rv = call();
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_local_var_instantiation(0);
    return {
        "rv": rv,
        "err": err,
        "local": qore_test_local_var_stack_size() - local_before,
        "closure": qore_test_closure_var_stack_size() - closure_before,
    };
}

hash<auto> sub frame_locals3(int n) {
    return frame(\via_locals3(), n);
}

hash<auto> sub frame_sync_locals3(int n) {
    return frame(\via_sync_locals3(), n);
}

hash<auto> sub frame_params3(int n) {
    return frame(\via_params3(), n);
}

hash<auto> sub frame_sync_params3(int n) {
    return frame(\via_sync_params3(), n);
}

hash<auto> sub frame_soft3(int n) {
    return frame(\via_soft3(), n);
}

hash<auto> sub frame_va(int n) {
    return frame(\via_va(), n);
}

hash<auto> sub frame_gen(int n) {
    return frame(\via_gen(), n);
}

hash<auto> sub frame_sync_gen(int n) {
    return frame(\via_sync_gen(), n);
}

hash<auto> sub frame_nat_method2(int n) {
    return frame(\nat_method2(), n);
}

hash<auto> sub frame_nat_sync_method2(int n) {
    return frame(\nat_sync_method2(), n);
}

hash<auto> sub frame_nat_static2(int n) {
    return frame(\nat_static2(), n);
}

hash<auto> sub frame_nat_sync_static2(int n) {
    return frame(\nat_sync_static2(), n);
}

hash<auto> sub frame_nat_closure2(int n) {
    return frame(\nat_closure2(), n);
}

hash<auto> sub frame_nat_locals3(int n) {
    return frame(\nat_locals3(), n);
}

hash<auto> sub frame_nat_on_exit(int n) {
    return frame(\nat_on_exit(), n);
}

#! the sizes of the stacks of the thread in this Program
hash<auto> sub sizes() {
    return {
        "local": qore_test_local_var_stack_size(),
        "closure": qore_test_closure_var_stack_size(),
    };
}

#! the recursion counts of the gates of the synchronized functions: 0 when no thread holds them
/** the gates of synchronized methods are the object's and the class's, which a lock helper holds
    (UserMethodVariant::evalSynchronizedMethod()); a gate that the thread still held would end the process at the
    end of the thread in a debug build (VLock::~VLock())
*/
hash<auto> sub gates() {
    return {
        "sync_locals3": dbg_synchronized_gate_count(\sync_locals3()),
        "sync_params3": dbg_synchronized_gate_count(\sync_params3()),
        "sync_gen": dbg_synchronized_gate_count(\sync_gen()),
    };
}

#! compiles the functions that the frames call to native code, once the native compilations queued are done
bool sub make_native() {
    dbg_wait_bg_compile_idle();
    bool rv = True;
    foreach code c in ((\locals3(), \sync_locals3(), \params3(), \sync_params3(), \soft3(), \va(), \nat_method2(),
            \nat_sync_method2(), \nat_static2(), \nat_sync_static2(), \nat_closure2(), \nat_locals3(),
            \nat_on_exit())) {
        if (!dbg_jit_recompile_native_code(c)) {
            rv = False;
        }
    }
    return rv;
}

#! calls a function of the target Program with the n-th instantiation of a local variable from now on armed to fail
/** @param func the function: a function that a frame calls (\a frame False), or a frame (\a frame True), which arms
    the failure itself
    @param n the instantiation that fails, 0 for none
    @param args the arguments of the function (\a frame False)
    @param frame True if the function is a frame
    @param deopt True if the bodies of the fast calls of native code are run again by the AST interpreter
    (dbg_jit_force_deopt()), as when native code is invalidated
*/
hash<auto> sub drive(string func, int n, *list<auto> args, bool frame, bool deopt) {
    # the native compilations that earlier calls queued are done, so that each call runs on a known tier
    dbg_wait_bg_compile_idle();
    hash<auto> outside = target ? target.callFunction("sizes") : sizes();
    dbg_local_var_instantiation_failures();
    dbg_frame_boundary_leftovers();
    *string err;
    auto rv;
    dbg_jit_force_deopt(deopt);
    try {
        if (frame) {
            rv = target ? target.callFunction(func, n) : call_function(func, n);
        } else {
            dbg_fail_local_var_instantiation(n);
            rv = target ? target.callFunctionArgs(func, args) : call_function_args(func, args);
        }
    } catch (hash<ExceptionInfo> ex) {
        err = ex.err;
    }
    dbg_fail_local_var_instantiation(0);
    dbg_jit_force_deopt(False);
    return {
        "rv": rv,
        "err": err,
        "failures": dbg_local_var_instantiation_failures(),
        "leftovers": dbg_frame_boundary_leftovers(),
        "outside": outside,
        "after": target ? target.callFunction("sizes") : sizes(),
        "gates": target ? target.callFunction("gates") : gates(),
    };
}
