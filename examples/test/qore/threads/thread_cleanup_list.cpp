/* Copyright (C) 2026 Qore Technologies, s.r.o.
 * SPDX-License-Identifier: LGPL-2.1-or-later
 */
#include <qore/Qore.h>

#include <atomic>
#include <condition_variable>
#include <cstdio>
#include <mutex>
#include <stdexcept>
#include <string>
#include <thread>

// The thread cleanup list (tclist) is walked by every thread that ends, also by a foreign thread that
// q_deregister_foreign_thread() detaches, which can end at any time, while binary modules add and remove their
// functions (qore#8090).  A cleanup function here stops the walk of a foreign thread while the main thread changes the
// list: the entry that the walk is on is removed, and entries are added and removed around it.  The walk must go on
// with the entries after it, and must never read a freed entry, which valgrind reports (the list freed the entry in
// pop() before qore#8090).

// counted on the main thread and the foreign threads
static std::atomic<unsigned> checks{0};

static void require(bool valid, const std::string& message) {
    ++checks;
    if (!valid) {
        throw std::runtime_error(message);
    }
}

// set on the foreign thread whose walk a case checks; the functions do nothing on other threads
static thread_local bool walking = false;

// the calls of each function on the walking thread, in the order of the calls
static std::mutex calls_lock;
static std::string calls;

static void record(const char* name) {
    std::lock_guard<std::mutex> guard(calls_lock);
    calls += name;
}

static std::string take_calls() {
    std::lock_guard<std::mutex> guard(calls_lock);
    std::string rv;
    rv.swap(calls);
    return rv;
}

// the function that stops the walk: it tells the main thread that the walk is on its entry and waits until the main
// thread has changed the list
static std::mutex stop_lock;
static std::condition_variable stop_cond;
static bool stopped = false;
static bool resume = false;
// set when the walking thread has ended, also when it failed before it reached cleanup_b(), so that the main thread
// does not wait for a stop that cannot come
static bool finished = false;

static void stop_walk() {
    std::unique_lock<std::mutex> guard(stop_lock);
    stopped = true;
    stop_cond.notify_all();
    stop_cond.wait(guard, [] { return resume; });
}

static void cleanup_a(void*) {
    if (walking) {
        record("a");
    }
}

static void cleanup_b(void*) {
    if (walking) {
        record("b");
        stop_walk();
    }
}

static void cleanup_c(void*) {
    if (walking) {
        record("c");
    }
}

// a function given with different arguments; the argument names the call
static void cleanup_named(void* arg) {
    if (walking) {
        record(static_cast<const char*>(arg));
    }
}

// runs the walk of a foreign thread to its end; \a change runs on the main thread while the walk is stopped in
// cleanup_b(), if given
template <typename F>
static void walk(F change, bool stops) {
    {
        std::lock_guard<std::mutex> guard(stop_lock);
        stopped = false;
        resume = false;
        finished = false;
    }
    std::exception_ptr error;
    std::thread t([&error] {
        try {
            require(q_register_foreign_thread() == QFT_OK, "the foreign thread could not be registered");
            walking = true;
            // the thread's resources are released and the thread cleanup list is run
            q_deregister_foreign_thread();
            walking = false;
        } catch (...) {
            error = std::current_exception();
        }
        {
            std::lock_guard<std::mutex> guard(stop_lock);
            finished = true;
        }
        stop_cond.notify_all();
    });
    if (stops) {
        bool did_stop;
        {
            std::unique_lock<std::mutex> guard(stop_lock);
            stop_cond.wait(guard, [] { return stopped || finished; });
            did_stop = stopped;
        }
        if (!did_stop) {
            // the walk ended without reaching cleanup_b(): the change is not made, and the thread's error, if any, is
            // the error of the case
            t.join();
            if (error) {
                std::rethrow_exception(error);
            }
            require(false, "the walk ended without reaching the entry that stops it");
        }
    }
    // the list is changed while the walk is on the entry of cleanup_b(); the walk always resumes, also when the
    // change fails a check
    try {
        change();
    } catch (...) {
        {
            std::lock_guard<std::mutex> guard(stop_lock);
            resume = true;
        }
        stop_cond.notify_all();
        t.join();
        throw;
    }
    {
        std::lock_guard<std::mutex> guard(stop_lock);
        resume = true;
    }
    stop_cond.notify_all();
    t.join();
    if (error) {
        std::rethrow_exception(error);
    }
}

static char arg1[] = "1";
static char arg2[] = "2";

int main() {
    qore_init(QL_MIT, "UTF-8", false, QLO_DISABLE_SIGNAL_HANDLING);
    int rc = 0;
    try {
        // the entry that a walk is on is popped (the list is b, a); the walk goes on with a, and an entry added
        // meanwhile is not walked: it is before the entry that the walk is on
        tclist.push(cleanup_a, nullptr);
        tclist.push(cleanup_b, nullptr);
        walk([] {
            tclist.pop(false);
            tclist.push(cleanup_c, nullptr);
        }, true);
        require(take_calls() == "ba", "the walk did not go on after the entry that pop() removed");
        // the list is now c, a
        walk([] {}, false);
        require(take_calls() == "ca", "the list after pop() and push() is not c, a");
        tclist.pop(false);
        tclist.pop(false);
        walk([] {}, false);
        require(take_calls().empty(), "the list is not empty after the entries were popped");

        // a walk that ends without reaching the entry that stops it (here: there is none) fails the case instead of
        // waiting for the stop forever
        {
            bool failed = false;
            try {
                walk([] {}, true);
            } catch (std::runtime_error& e) {
                failed = std::string(e.what()) == "the walk ended without reaching the entry that stops it";
            }
            require(failed, "a walk that did not stop was not reported");
        }

        // pop(true) runs the function of the entry after it has removed it, on the thread that pops
        walking = true;
        tclist.push(cleanup_a, nullptr);
        tclist.pop(true);
        walking = false;
        require(take_calls() == "a", "pop(true) did not run the function of the entry");
        // pop() of an empty list does nothing
        tclist.pop(true);
        tclist.pop(false);
        walk([] {}, false);
        require(take_calls().empty(), "the list is not empty after pop() of an empty list");

#ifdef QORE_HAS_THREAD_CLEANUP_REMOVE
        // the entry that a walk is on, in the middle of the list, is removed by its owner; the walk goes on with the
        // entry after it
        tclist.push(cleanup_a, nullptr);
        tclist.push(cleanup_b, nullptr);
        tclist.push(cleanup_c, nullptr);
        walk([] {
            require(tclist.remove(cleanup_b, nullptr), "remove() did not find the entry that the walk is on");
            require(!tclist.remove(cleanup_b, nullptr), "remove() found an entry that was removed");
            // the entry before it, which the walk has passed, and the entry after it, which the walk has not reached
            require(tclist.remove(cleanup_c, nullptr), "remove() did not find the first entry");
            require(tclist.remove(cleanup_a, nullptr), "remove() did not find the last entry");
        }, true);
        // the walk had run c and b, and goes on from b, which keeps its link to a: a function removed while a
        // thread ends can still run on that thread, at most once, after it was removed (see ThreadCleanupList)
        require(take_calls() == "cba", "the walk did not go on from the entry that it was on");
        walk([] {}, false);
        require(take_calls().empty(), "the list is not empty after its entries were removed");

        // an entry removed before the walk reaches it, while the entry that the walk is on is still in the list, is
        // skipped: the walk follows the link of its entry when it goes on
        tclist.push(cleanup_a, nullptr);
        tclist.push(cleanup_b, nullptr);
        walk([] {
            require(tclist.remove(cleanup_a, nullptr), "remove() did not find the entry after the walk's");
        }, true);
        require(take_calls() == "b", "the walk ran an entry removed before it reached it");
        require(tclist.remove(cleanup_b, nullptr), "remove() did not find the entry that stopped the walk");
        walk([] {}, false);
        require(take_calls().empty(), "the list is not empty after the skip case");

        // remove() removes the caller's own entry, not the most recently added one, and does not run its function
        walking = true;
        tclist.push(cleanup_a, nullptr);
        tclist.push(cleanup_c, nullptr);
        require(tclist.remove(cleanup_a, nullptr), "remove() did not find an entry that is not the first");
        walking = false;
        require(take_calls().empty(), "remove() ran the function of the entry");
        walk([] {}, false);
        require(take_calls() == "c", "remove() removed another entry than the caller's");
        require(tclist.remove(cleanup_c, nullptr), "remove() did not find the remaining entry");

        // the same function with different arguments: only the entry with the argument given is removed
        tclist.push(cleanup_named, arg1);
        tclist.push(cleanup_named, arg2);
        require(!tclist.remove(cleanup_named, nullptr), "remove() found an entry with another argument");
        require(tclist.remove(cleanup_named, arg1), "remove() did not find the entry with its argument");
        walk([] {}, false);
        require(take_calls() == "2", "remove() removed the entry with another argument");
        // an entry added twice is removed once per call, the most recently added first
        tclist.push(cleanup_named, arg2);
        require(tclist.remove(cleanup_named, arg2), "remove() did not find an entry added twice");
        walk([] {}, false);
        require(take_calls() == "2", "remove() removed both entries added twice");
        require(tclist.remove(cleanup_named, arg2), "remove() did not find the second entry added twice");
        require(!tclist.remove(cleanup_named, arg2), "remove() found an entry that was removed");
        walk([] {}, false);
        require(take_calls().empty(), "the list is not empty at the end");
        // remove() of an empty list finds nothing
        require(!tclist.remove(cleanup_a, nullptr), "remove() found an entry in an empty list");
#endif
    } catch (std::exception& e) {
        fprintf(stderr, "FAIL: %s\n", e.what());
        rc = 1;
    }
    qore_cleanup();
    if (!rc) {
        printf("PASS: %u thread cleanup list checks\n", checks.load());
    }
    return rc;
}
