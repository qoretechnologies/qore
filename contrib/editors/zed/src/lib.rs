// Zed extension for Qore (launches QLS from PATH)
// Copyright (C) 2026 Qore Technologies, s.r.o.

use zed_extension_api as zed;

struct QoreExtension;

impl zed::Extension for QoreExtension {
    fn new() -> Self {
        Self
    }

    fn language_server_command(
        &mut self,
        _language_server_id: &zed::LanguageServerId,
        worktree: &zed::Worktree,
    ) -> zed::Result<zed::Command> {
        let path = worktree
            .which("qls")
            .ok_or_else(|| "qls not found in PATH; install Qore 3.0+".to_string())?;
        Ok(zed::Command {
            command: path,
            args: vec![],
            env: worktree.shell_env(),
        })
    }
}

zed::register_extension!(QoreExtension);
