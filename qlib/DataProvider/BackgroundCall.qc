# -*- mode: qore; indent-tabs-mode: nil -*-
#! Qore BackgroundCall definition

/** BackgroundCall.qc Copyright 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.
*/

#! Contains all public definitions in the DataProvider module
public namespace DataProvider {
#! Runs a call in the current thread and reports its end when nothing of the call is held any more
/** A thread that runs a method of an object holds the object until the method has returned, also while the method's
    \c on_exit statements run.  If the method itself reports its end there, the code that waits for the report can
    release the object, and delete the @ref Qore::Program "Program" of its class, while the thread still holds the
    object; the object then ends in that thread.  The methods of this class give up the call, and with it the object,
    before they report (<a href="https://github.com/qoretechnologies/qore/issues/10454">issue 10454</a>).

    The class starts no thread: the calling code does.

    @par Example
    @code{.py}
# in the class MyClass with the members "WaitGroup cnt()" and the method "eventLoop()"
private start() {
    cnt.add();
    on_error cnt.done();
    Queue job();
    # the variable keeps the object: a closure alone does not keep the object that it was made in
    MyClass obj = self;
    job.push(sub () { obj.eventLoop(); });
    background BackgroundCall::run(job, cnt);
}

private stop() {
    # returns at once in the thread that runs eventLoop()
    BackgroundCall::wait(cnt);
}
    @endcode

    @since DataProvider 3.75
*/
public class BackgroundCall {
    #! Runs a call and calls @ref Qore::Thread::WaitGroup::done() "WaitGroup::done()" when it holds nothing of it
    /** @param job has the call, a closure without arguments; only the queue may hold it, not a variable of the caller.
        The closure must keep its object with a variable of its own, as in the example above
        @param wg the group that counts the thread
    */
    static run(Queue job, WaitGroup wg) {
        on_exit wg.done();
        # the object can end in this thread, which must not wait for its own report then
        *list<WaitGroup> outer = BackgroundCallPriv::current_groups;
        list<WaitGroup> groups = outer ?? new list<WaitGroup>();
        groups += wg;
        BackgroundCallPriv::current_groups = groups;
        on_exit BackgroundCallPriv::current_groups = outer;
        # the call is still there if the thread was cancelled before it took it
        on_exit job.clear();
        BackgroundCall::call(job);
    }

    #! Runs a call and gives its result or its error to a promise when it holds nothing of it
    /** @param job has the call, a closure without arguments; only the queue may hold it, not a variable of the caller.
        The closure must keep its object with a variable of its own, as in the example above
        @param p gets the result
    */
    static set(Queue job, Promise p) {
        auto rv;
        try {
            on_exit job.clear();
            rv = BackgroundCall::call(job);
        } catch (hash<ExceptionInfo> ex) {
            p.setError(ex.err, ex.desc, ex.arg);
            return;
        }
        # the thread does not hold the result any more when it is given
        p.set(remove rv);
    }

    #! Waits for the threads of a group, but not in a thread that @ref run() counts in this very group
    /** Such a thread reports its end only after the calling code has returned; this is also so if the calling code
        runs in a call of @ref run() that was made in another one, for the groups of both
    */
    static wait(WaitGroup wg) {
        foreach WaitGroup current in (BackgroundCallPriv::current_groups) {
            if (current === wg) {
                return;
            }
        }
        wg.wait();
    }

    #! Takes the call and runs it; the code of a frame can keep the call until the frame ends, so it has its own
    private:internal static auto call(Queue job) {
        code func = job.get();
        return func();
    }
}
}

#! private namespace
namespace BackgroundCallPriv {
#! the groups that count the current thread (see DataProvider::BackgroundCall::run())
thread_local *list<WaitGroup> current_groups;
}
