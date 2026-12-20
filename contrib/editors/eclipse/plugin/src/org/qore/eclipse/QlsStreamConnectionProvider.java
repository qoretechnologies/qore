/*
 * Copyright (C) 2026 Qore Technologies, s.r.o.
 * MIT License
 */
package org.qore.eclipse;

import java.io.File;
import java.util.List;
import org.eclipse.lsp4e.server.ProcessStreamConnectionProvider;

/**
 * Launches the Qore Language Server (qls) over stdio for Eclipse LSP4E.
 */
public class QlsStreamConnectionProvider extends ProcessStreamConnectionProvider {
    public QlsStreamConnectionProvider() {
        super(List.of(findQlsExecutable()));
    }

    private static String findQlsExecutable() {
        String env = System.getenv("QORE_QLS_EXECUTABLE");
        if (env != null && !env.isEmpty() && new File(env).canExecute()) {
            return env;
        }
        String[] candidates = {
            "/usr/local/bin/qls",
            "/usr/bin/qls",
            "/opt/homebrew/bin/qls"
        };
        for (String path : candidates) {
            if (new File(path).canExecute()) {
                return path;
            }
        }
        return "qls";
    }
}
