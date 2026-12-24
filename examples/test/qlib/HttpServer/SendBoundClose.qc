# Copyright (C) 2026 Qore Technologies, s.r.o.

#! Wait for the server to end the stalled HTTP/2 connection without reading any of the client's buffered data.
/** This server has just one request. The async target reports the send bound error when it closes the
    connection, one window after the stream reset got stuck. An unrelated socket error cannot release the reader.
*/
class SendBoundClose inherits LoggerAppenderWithLayout {
    private {
        Queue ended();
    }

    constructor() : LoggerAppenderWithLayout("send-bound", new LoggerLayoutPattern("%m")) {
        open();
    }

    Logger getLogger() {
        Logger logger("send-bound", LoggerLevel::getLevelError());
        logger.addAppender(self);
        return logger;
    }

    processEventImpl(int type, auto params) {
        if (type == EVENT_LOG && params =~ /HTTP2-SEND-BOUND-ERROR/) {
            ended.push(True);
        }
    }

    bool waitForClose(timeout limit) {
        return ended.get(limit) == True;
    }
}
