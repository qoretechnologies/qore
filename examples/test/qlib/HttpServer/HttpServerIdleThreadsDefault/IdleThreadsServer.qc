# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

#! A server that reports the idle thread count of its connection thread pool, and its CPU list and quota parsers
class IdleThreadsServer inherits HttpServer {
    constructor(hash<HttpServerOptionInfo> opts) : HttpServer(opts) {
    }

    #! Returns the minimum number of idle threads of the server's thread pool
    int minIdle() {
        *string idle = (threadPool.toString() =~ x/ minidle: ([0-9]+) /)[0];
        if (!idle) {
            throw "TEST-ERROR", sprintf("no idle thread count in %y", threadPool.toString());
        }
        return idle.toInt();
    }

    static *int cpuList(*string list) {
        return HttpServer::parseCpuList(list);
    }

    static *int cpuQuota(*string value) {
        return HttpServer::parseCpuQuota(value);
    }
}

#! Returns the idle thread count of a server created with the given option, after stopping the server
int sub idle_threads(*int idle_threads) {
    hash<HttpServerOptionInfo> opts();
    if (exists idle_threads) {
        opts.idle_threads = idle_threads;
    }
    IdleThreadsServer server(opts);
    on_exit {
        server.stop();
    }
    return server.minIdle();
}
