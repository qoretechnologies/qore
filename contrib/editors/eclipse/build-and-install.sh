#!/bin/bash
# Build and install org.qore.eclipse (TM4E + LSP4E) into a local Eclipse installation.
# Copyright (C) 2026 Qore Technologies, s.r.o.

set -euo pipefail

SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
PLUGIN_SRC="${SCRIPT_DIR}/plugin"
ECLIPSE_BIN="${ECLIPSE_BIN:-$(command -v eclipse || true)}"
VSCODE_DIR="${QORE_VSCODE_DIR:-}"

if [ -z "$ECLIPSE_BIN" ]; then
    echo "build-and-install.sh: 'eclipse' not found on PATH (set ECLIPSE_BIN)" >&2
    exit 1
fi
if ! command -v javac >/dev/null 2>&1; then
    echo "build-and-install.sh: 'javac' (JDK 17+) not found on PATH" >&2
    exit 1
fi

# Locate Eclipse plugins directory
ECLIPSE_PLUGINS="${ECLIPSE_PLUGINS:-}"
if [ -z "$ECLIPSE_PLUGINS" ]; then
    for cand in \
        "/snap/eclipse/current/plugins" \
        "$(dirname "$(readlink -f "$ECLIPSE_BIN")")/plugins"; do
        if [ -d "$cand" ]; then
            ECLIPSE_PLUGINS="$cand"
            break
        fi
    done
fi
if [ -z "$ECLIPSE_PLUGINS" ] || [ ! -d "$ECLIPSE_PLUGINS" ]; then
    echo "build-and-install.sh: could not locate Eclipse plugins/ directory (set ECLIPSE_PLUGINS)" >&2
    exit 1
fi

# Locate qore.tmLanguage.json & qore.configuration.json
if [ -z "$VSCODE_DIR" ]; then
    for cand in \
        "${SCRIPT_DIR}/../../../../qore-vscode" \
        "${HOME}/src/qore/git/qore-vscode"; do
        if [ -f "${cand}/syntaxes/qore.tmLanguage.json" ]; then
            VSCODE_DIR="$cand"
            break
        fi
    done
fi
if [ -z "$VSCODE_DIR" ] || [ ! -f "${VSCODE_DIR}/syntaxes/qore.tmLanguage.json" ]; then
    echo "build-and-install.sh: could not find qore-vscode (set QORE_VSCODE_DIR)" >&2
    exit 1
fi

VERSION="$(awk -F': ' '/^Bundle-Version:/ {print $2}' "${PLUGIN_SRC}/META-INF/MANIFEST.MF" | tr -d '\r')"
OUT_DIR="${XDG_DATA_HOME:-${HOME}/.local/share}/qore/eclipse-plugin"
rm -rf "$OUT_DIR"
mkdir -p "$OUT_DIR/classes" "$OUT_DIR/stage/syntaxes" "$OUT_DIR/p2-src/plugins" "$OUT_DIR/p2-repo"

shopt -s nullglob
LSP4E_JARS=("${ECLIPSE_PLUGINS}"/org.eclipse.lsp4e_*.jar)
CORE_JARS=("${ECLIPSE_PLUGINS}"/org.eclipse.core.runtime_*.jar)
EQUINOX_JARS=("${ECLIPSE_PLUGINS}"/org.eclipse.equinox.common_*.jar)
LSP4E_JAR="${LSP4E_JARS[0]:-}"
CORE_JAR="${CORE_JARS[0]:-}"
EQUINOX_JAR="${EQUINOX_JARS[0]:-}"
if [ -z "$LSP4E_JAR" ] || [ -z "$CORE_JAR" ] || [ -z "$EQUINOX_JAR" ]; then
    echo "build-and-install.sh: required Eclipse JARs (lsp4e, core.runtime, equinox.common) not found in ${ECLIPSE_PLUGINS}" >&2
    exit 1
fi

echo "Compiling org.qore.eclipse ${VERSION}..."
javac --release 17 \
    -cp "${LSP4E_JAR}:${CORE_JAR}:${EQUINOX_JAR}" \
    -d "$OUT_DIR/classes" \
    "${PLUGIN_SRC}/src/org/qore/eclipse/QlsStreamConnectionProvider.java"

cp -R "$OUT_DIR/classes/"* "$OUT_DIR/stage/"
cp "${PLUGIN_SRC}/plugin.xml" "$OUT_DIR/stage/"
cp "${VSCODE_DIR}/syntaxes/qore.tmLanguage.json" "$OUT_DIR/stage/syntaxes/"
cp "${VSCODE_DIR}/qore.configuration.json" "$OUT_DIR/stage/"

jar cfm "${OUT_DIR}/p2-src/plugins/org.qore.eclipse_${VERSION}.jar" \
    "${PLUGIN_SRC}/META-INF/MANIFEST.MF" \
    -C "$OUT_DIR/stage" .

echo "Publishing local p2 repository and installing into Eclipse..."
"$ECLIPSE_BIN" -nosplash \
    -application org.eclipse.equinox.p2.publisher.FeaturesAndBundlesPublisher \
    -metadataRepository "file://${OUT_DIR}/p2-repo" \
    -artifactRepository "file://${OUT_DIR}/p2-repo" \
    -source "${OUT_DIR}/p2-src" \
    -publishArtifacts

# Uninstall any previously installed singleton version before installing the new one
roots="$("$ECLIPSE_BIN" -nosplash \
    -application org.eclipse.equinox.p2.director \
    -listInstalledRoots)"
if grep -q '^org\.qore\.eclipse[=/]' <<<"$roots"; then
    "$ECLIPSE_BIN" -nosplash \
        -application org.eclipse.equinox.p2.director \
        -uninstallIU org.qore.eclipse
fi

"$ECLIPSE_BIN" -nosplash \
    -application org.eclipse.equinox.p2.director \
    -repository "file://${OUT_DIR}/p2-repo" \
    -installIU "org.qore.eclipse/${VERSION}"

"$ECLIPSE_BIN" -nosplash -clean -initialize
echo "Installed org.qore.eclipse ${VERSION}. Restart Eclipse to activate."
