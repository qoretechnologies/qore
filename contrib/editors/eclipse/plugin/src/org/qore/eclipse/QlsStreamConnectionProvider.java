/*
 * Copyright (C) 2026 Qore Technologies, s.r.o.
 * MIT License
 */
package org.qore.eclipse;

import java.io.File;
import java.util.List;
import java.util.Map;
import org.eclipse.lsp4e.server.ProcessStreamConnectionProvider;

/**
 * Launches the Qore Language Server (qls) over stdio for Eclipse LSP4E.
 */
public class QlsStreamConnectionProvider extends ProcessStreamConnectionProvider {
    private final String qlsExecutable;

    public QlsStreamConnectionProvider() {
        this(findQlsExecutable());
    }

    private QlsStreamConnectionProvider(String executable) {
        super(List.of(executable));
        this.qlsExecutable = executable;
    }

    @Override
    protected ProcessBuilder createProcessBuilder() {
        ProcessBuilder pb = super.createProcessBuilder();
        File exeFile = new File(qlsExecutable);
        File parentDir = exeFile.isAbsolute() ? exeFile.getParentFile() : null;
        if (parentDir != null && parentDir.isDirectory()) {
            String dirPath = parentDir.getAbsolutePath();
            Map<String, String> env = pb.environment();
            String currentPath = env.get("PATH");
            if (currentPath == null || currentPath.isEmpty()) {
                env.put("PATH", dirPath);
            } else if (!currentPath.equals(dirPath)
                    && !currentPath.startsWith(dirPath + File.pathSeparator)) {
                env.put("PATH", dirPath + File.pathSeparator + currentPath);
            }
        }
        return pb;
    }

    private static String findQlsExecutable() {
        String env = System.getenv("QORE_QLS_EXECUTABLE");
        if (env != null && !env.isEmpty() && new File(env).canExecute()) {
            return env;
        }
        String pathEnv = System.getenv("PATH");
        if (pathEnv != null && !pathEnv.isEmpty()) {
            for (String dir : pathEnv.split(File.pathSeparator)) {
                if (dir.isEmpty()) {
                    continue;
                }
                File cand = new File(dir, "qls");
                if (cand.isFile() && cand.canExecute()) {
                    return cand.getAbsolutePath();
                }
            }
        }
        String[] candidates = {
            "/usr/local/bin/qls",
            "/usr/bin/qls",
            "/opt/homebrew/bin/qls"
        };
        for (String path : candidates) {
            File cand = new File(path);
            if (cand.isFile() && cand.canExecute()) {
                return path;
            }
        }
        return "qls";
    }
}
