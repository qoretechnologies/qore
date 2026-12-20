# Eclipse IDE Support for Qore (TM4E + LSP4E)

Provides a self-contained Eclipse plugin (`org.qore.eclipse`) under [plugin/](plugin/) using Eclipse's built-in **TM4E** (TextMate syntax highlighting + language configuration) and **LSP4E** (LSP code intelligence via `qls`).

## Prerequisites

- Eclipse IDE with **Generic Text Editor**, **TM4E**, and **LSP4E** (included in modern Eclipse packages; on Ubuntu install via `sudo snap install eclipse --classic` or https://www.eclipse.org/downloads/)
- JDK 17+ (`javac`, `jar`) for building the plugin JAR
- [qore-vscode](https://github.com/qoretechnologies/qore-vscode) checked out locally (provides `syntaxes/qore.tmLanguage.json` and `qore.configuration.json`)
- `qls` installed on `PATH` (included with Qore 3.0+)

## Automatic Build & Install

```bash
QORE_VSCODE_DIR=/path/to/qore-vscode ./build-and-install.sh
```

With the Eclipse snap, the script reads dependencies from `/snap/eclipse/current/plugins` and builds a local p2 repository in `${XDG_DATA_HOME:-$HOME/.local/share}/qore/eclipse-plugin/p2-repo`. The p2 director installs `org.qore.eclipse` into the user's Eclipse installation area under `~/.eclipse/`. To locate the active profile, check `eclipse.p2.data.area` in **Help → About Eclipse IDE → Installation Details → Configuration**.

Then restart Eclipse. All Qore file extensions (`*.q`, `*.qm`, `*.qr`, `*.qtest`, `*.qc`, `*.ql`, `*.qsd`, `*.qfd`, `*.qwf`, `*.qjob`, `*.qclass`, `*.qconst`, `*.qconn`, `*.qsm`, `*.qstep`, `*.qmc`) will open automatically in **Generic Text Editor** with Qore syntax highlighting and `qls` LSP (hover, `Ctrl+Space` completion, `Ctrl+click` to go to a definition, diagnostics, and Outline).

## Opening Qore Repositories in Eclipse

For full cross-file symbol resolution, open your Qore repository as an Eclipse **General Project** (**File → Open Projects from File System...** and ensure *Configure as Java project* is **not** selected—otherwise Eclipse JDT will treat `bin/` as a Java build output directory).

## Manual TM4E Setup (Highlighting Only)

If you only want syntax highlighting without installing the plugin:
1. **Window → Preferences → General → Content Types → Text → Add Child...** → `Qore Source File` with the Qore file extensions above.
2. **Window → Preferences → TextMate → Grammar → Add...** → select `qore-vscode/syntaxes/qore.tmLanguage.json` and bind it to `Qore Source File`.
3. **Window → Preferences → TextMate → Language Configuration → Add...** → select `qore-vscode/qore.configuration.json` and bind it to `Qore Source File`.

## QLS diagnostics

QLS checks types when you open or save a file. After an edit, it reports only syntax errors until the next save.
