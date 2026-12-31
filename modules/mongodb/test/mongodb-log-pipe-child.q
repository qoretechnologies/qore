#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# child of mongodb-log-pipe.qtest: a client whose driver logs to MONGODB_LOG_PATH and that finds no server
%modern
%requires mongodb

try {
    MongoClient client("mongodb://127.0.0.1:1/test?serverSelectionTimeoutMS=200&connectTimeoutMS=200");
    client.ping();
    print("ended: no error\n");
} catch (hash<ExceptionInfo> ex) {
    printf("ended: %s: %s\n", ex.err, ex.desc);
}
