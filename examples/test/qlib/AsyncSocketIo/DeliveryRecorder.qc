# -*- mode: qore; indent-tabs-mode: nil -*-

# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Records what the clients of all applications get, and holds their callbacks
class Recorder {
    private {
        Mutex m();
        Condition cond();
        timeout guard;
        #! the applications and clients whose callbacks are held
        hash<string, bool> held = {};
        #! the messages by client; "<closed>" for the end of a connection
        hash<string, list<string>> events = {};
        #! the number of calls of scheduleDelivery() by client
        hash<string, int> scheduled = {};
        #! the callbacks that run, and the most that ran at a time, by application
        hash<string, int> running = {};
        hash<string, int> most = {};
    }

    constructor(timeout guard) {
        self.guard = guard;
    }

    #! Called by the callback of a client
    message(string app, string name, *data msg) {
        AutoLock al(m);
        events{name} = (events{name} ?? ()) + (exists msg ? msg.toString() : "<closed>");
        cond.broadcast();
        if (!exists msg) {
            # also reported by the thread that closes the connection
            return;
        }
        most{app} = max(most{app} ?? 0, ++running{app});
        # a client that is held from now on is held in its next callback
        bool hold_client = held{name} ?? False;
        on_exit {
            --running{app};
            cond.broadcast();
        }
        while (held{app} || (hold_client && held{name})) {
            if (cond.wait(m, guard)) {
                events{name} += "<hang guard>";
                break;
            }
        }
    }

    #! Called when a delivery has been scheduled
    schedule(string name) {
        AutoLock al(m);
        ++scheduled{name};
        cond.broadcast();
    }

    hold(string what) {
        AutoLock al(m);
        held{what} = True;
    }

    release(string what) {
        AutoLock al(m);
        remove held{what};
        cond.broadcast();
    }

    #! Waits for an event of a client
    bool waitLast(string name, string msg) {
        return wait(bool sub () { return events{name} && events{name}.last() == msg; });
    }

    #! Waits until the condition is true; returns False if this takes too long
    private bool wait(code<bool()> check) {
        int end = clock_getmicros_monotonic() + guard * 1000;
        AutoLock al(m);
        while (!check()) {
            int left = (end - clock_getmicros_monotonic()) / 1000;
            if (left <= 0) {
                return False;
            }
            cond.wait(m, left);
        }
        return True;
    }

    bool waitRunning(string app, int n) {
        return wait(bool sub () { return running{app} == n; });
    }

    bool waitEvents(string name, int n) {
        return wait(bool sub () { return events{name}.lsize() >= n; });
    }

    bool waitScheduled(string name, int n = 1) {
        return wait(bool sub () { return scheduled{name} >= n; });
    }

    list<string> getEvents(string name) {
        AutoLock al(m);
        return events{name} ?? ();
    }

    int getMost(string app) {
        AutoLock al(m);
        return most{app} ?? 0;
    }
}
