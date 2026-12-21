# -*- mode: sh -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Sourced by the CI test scripts (test-ubuntu.sh, test-alpine.sh, test-macos.sh): the native modules of the image
# that the tests may load.
#
# The tests need the image's native modules (for example yaml, xml and the DBI drivers) and companion
# user-module sources. The farm selects native modules by the API in their name (<name>-api-<major>.<minor>.qmod)
# and excludes user modules compiled by the image's older Qore.
#
# A module built for a module API that this qore does not load is left out, as the loader would refuse it.  A module of
# the image that is left out without a build for a module API that this qore loads fails the job, naming the module
# APIs and the modules: the tests that need such a module would be skipped, and the job would pass without them (as
# in pipeline 64250, whose qore loaded module API 2.1 while all of the image's 34 native modules were built for 2.0).
#
# QORE_CI_NATIVE_MODULE_API_TRANSITION=1 lets such a job run: only for a batch that changes the module API, whose
# images cannot have the modules of the new API yet.  The job then names the modules whose tests are skipped, at the
# start and again after the tests (qore_ci_native_module_notice); the pipelines after the images are rebuilt must not
# set it.  In that mode the QORE_DB_CONNSTR* variables whose DBI driver is one of the modules left out are unset (and
# named in the notice), as the database tests would fail on a database that they cannot connect to (qore#6885).

# Restores the pathname expansion setting of the caller of qore_ci_native_module_farm
qore_ci_nmf_restore_glob() {
    if [ -n "${qore_ci_nmf_noglob}" ]; then
        set -f
    else
        set +f
    fi
}

# The image's AOT user modules can be stale even when the native API matches. Expose the source
# form of installed modules through the same farm, after the checkout's qlib (qore#9087).
# Infer paths only for installations that contributed a compatible binary. Also honor explicit source paths.
qore_ci_companion_sources() {
    python3 -I - "$@" <<'PY'
import os
from pathlib import Path
import shutil
import sys

farm = Path(sys.argv[1])
binary, user = sys.argv[2:4]
selected = {Path(os.readlink(link)).parent for link in farm.glob("*-api-*.qmod") if link.is_symlink()}


def source_dir(native):
    # The build knows its own layout, including a custom CMAKE_INSTALL_DATADIR. Other
    # prefixes (notably the macOS package manager) use lib[64]/[triplet/]qore-modules.
    if binary and user and native == Path(binary):
        return Path(user)
    if binary and user and native.parent == Path(binary):
        return Path(user) / native.name
    base = native if native.name == "qore-modules" else native.parent
    if base.name != "qore-modules":
        return None
    lib = base.parent
    if lib.name not in ("lib", "lib64"):
        lib = lib.parent
    if lib.name not in ("lib", "lib64"):
        return None
    return lib.parent / "share" / "qore-modules" / native.relative_to(base)


# A gate path may also list a separate user-module directory with a nonstandard layout.
# Process it in place. A native directory rejected by the API filter cannot contribute sources.
paths = [Path(arg) for arg in sys.argv[4:] if arg]
roots = []
for path in paths:
    if path in selected:
        companion = source_dir(path)
        if companion and companion not in paths:
            roots.append(companion)
    elif any(path.glob("*-api-*.qmod")):
        continue
    roots.append(path)

for root in dict.fromkeys(roots):
    if not root.is_dir():
        continue
    # Match the loader's preference for Foo.qm over Foo/Foo.qm in the same directory.
    for entry in sorted(root.iterdir(), key=lambda p: p.is_dir()):
        # A split module needs its .qc files and resources, but a sibling .qmod
        # would take precedence over the .qm. Never link the whole directory.
        split = entry.is_dir() and (entry / (entry.name + ".qm")).is_file()
        if not split and not (entry.suffix == ".qm" and entry.is_file()):
            continue
        name = entry.name if split else entry.stem
        if (farm / name).exists() or (farm / (name + ".qm")).exists():
            continue
        target = farm / entry.name
        if split:
            shutil.copytree(entry, target, copy_function=os.symlink, ignore=shutil.ignore_patterns("*.qmod"))
        else:
            target.symlink_to(entry)
PY
}

# Links the native modules of the given directories that the given qore loads into the given directory
# usage: qore_ci_native_module_farm QORE FARM DIR...
#   QORE: the qore under test, whose --module-apis option gives the module APIs that it loads
#   FARM: the directory to link the modules into
#   DIR...: the directories of the native modules; a module in more than one is linked from the first
# Keeps the caller's IFS and pathname expansion setting.  Prints the modules that are not linked and why, then a
# summary; returns non-zero if the qore does not give a valid list of module APIs, or if a module of the directories
# has no build for a module API that the qore loads, unless QORE_CI_NATIVE_MODULE_API_TRANSITION is 1, which then
# sets the notice of qore_ci_native_module_notice and prints it; the notice also says when that variable is set but not
# needed.
qore_ci_native_module_farm() {
    qore_ci_nmf_qore=$1
    qore_ci_nmf_farm=$2
    shift 2
    # the caller's pathname expansion setting, restored before returning: the modules are found with pathname
    # expansion, and the list of module APIs is split without it
    case $- in
        *f*) qore_ci_nmf_noglob=1 ;;
        *) qore_ci_nmf_noglob= ;;
    esac
    # ex: "2.1" or "2.1, 2.0"
    qore_ci_nmf_apis=$("${qore_ci_nmf_qore}" --module-apis) || {
        echo "qore_ci_native_module_farm: ${qore_ci_nmf_qore} --module-apis failed" >&2
        return 1
    }
    # every comma-separated item is <major>.<minor>; anything else (an empty output, a warning or a banner before or
    # instead of the list) is an error, as the modules could not be selected reliably
    qore_ci_nmf_bad=
    case "${qore_ci_nmf_apis}" in
        ""|*"
"*|,*|*,|*", ")
            qore_ci_nmf_bad=1
            ;;
    esac
    if [ -z "${qore_ci_nmf_bad}" ]; then
        # the list is split at the commas, without pathname expansion; the caller's IFS (also when it is unset) and
        # pathname expansion setting are restored
        qore_ci_nmf_ifs_set=${IFS+set}
        qore_ci_nmf_ifs=$IFS
        set -f
        IFS=,
        # the list with the items separated by ", ", as it is matched below
        qore_ci_nmf_norm=
        for qore_ci_nmf_item in ${qore_ci_nmf_apis}; do
            # without the space that may follow each comma
            qore_ci_nmf_item=${qore_ci_nmf_item# }
            case "${qore_ci_nmf_item}" in
                *[!0-9.]*|.*|*.|*.*.*|*..*)
                    qore_ci_nmf_bad=1
                    ;;
                *.*)
                    qore_ci_nmf_norm="${qore_ci_nmf_norm:+${qore_ci_nmf_norm}, }${qore_ci_nmf_item}"
                    ;;
                *)
                    qore_ci_nmf_bad=1
                    ;;
            esac
        done
        if [ -n "${qore_ci_nmf_ifs_set}" ]; then
            IFS=$qore_ci_nmf_ifs
        else
            unset IFS
        fi
        qore_ci_nmf_restore_glob
    fi
    if [ -n "${qore_ci_nmf_bad}" ]; then
        echo "qore_ci_native_module_farm: ${qore_ci_nmf_qore} --module-apis did not give a list of module APIs" \
            "(<major>.<minor>, ...): '${qore_ci_nmf_apis}'" >&2
        return 1
    fi
    qore_ci_nmf_apis=${qore_ci_nmf_norm}
    echo "-- native modules: this qore loads module API ${qore_ci_nmf_apis} --"
    qore_ci_nmf_linked=0
    set +f
    qore_ci_nmf_skipped=0
    qore_ci_nmf_skipped_names=
    for qore_ci_nmf_dir in "$@"; do
        # "|| continue" and not "&& continue": under "set -e" a trailing test that fails would end the script rather
        # than the iteration
        [ -n "${qore_ci_nmf_dir}" ] || continue
        for qore_ci_nmf_qmod in "${qore_ci_nmf_dir}"/*-api-*.qmod; do
            [ -e "${qore_ci_nmf_qmod}" ] || continue
            qore_ci_nmf_base=$(basename "${qore_ci_nmf_qmod}")
            # the module API: what follows the last "-api-", without ".qmod"
            qore_ci_nmf_api=${qore_ci_nmf_base##*-api-}
            qore_ci_nmf_api=${qore_ci_nmf_api%.qmod}
            case ", ${qore_ci_nmf_apis}, " in
                *", ${qore_ci_nmf_api}, "*)
                    ;;
                *)
                    echo "-- ${qore_ci_nmf_qmod} is not used: it was built for module API ${qore_ci_nmf_api} --"
                    qore_ci_nmf_skipped=$((qore_ci_nmf_skipped + 1))
                    qore_ci_nmf_skipped_names="${qore_ci_nmf_skipped_names} ${qore_ci_nmf_base%.qmod}"
                    continue
                    ;;
            esac
            # the first directory wins, matching the search order of the directories
            if [ -e "${qore_ci_nmf_farm}/${qore_ci_nmf_base}" ] || [ -L "${qore_ci_nmf_farm}/${qore_ci_nmf_base}" ]; then
                continue
            fi
            ln -s "${qore_ci_nmf_qmod}" "${qore_ci_nmf_farm}/"
            qore_ci_nmf_linked=$((qore_ci_nmf_linked + 1))
        done
    done
    # the modules left out that have no build for a module API that this qore loads, by name (ex: "xml" for
    # xml-api-2.0); a module of another API whose build for this one is exposed is not missing
    qore_ci_nmf_missing=
    # with their files left out (ex: "xml-api-2.0")
    qore_ci_nmf_missing_files=
    # the names are split at the spaces whatever the caller's IFS is, which is restored after the loop
    qore_ci_nmf_ifs_set=${IFS+set}
    qore_ci_nmf_ifs=$IFS
    IFS=' '
    for qore_ci_nmf_base in ${qore_ci_nmf_skipped_names}; do
        qore_ci_nmf_name=${qore_ci_nmf_base%-api-*}
        qore_ci_nmf_exposed=
        for qore_ci_nmf_qmod in "${qore_ci_nmf_farm}/${qore_ci_nmf_name}"-api-*.qmod; do
            # the name of a match is checked, as the pattern also matches the modules of a name with "-api-" in it
            # (ex: my-api-tool-api-2.1 for "my")
            qore_ci_nmf_qmod=$(basename "${qore_ci_nmf_qmod}")
            if [ "${qore_ci_nmf_qmod%-api-*}" = "${qore_ci_nmf_name}" ] \
                && { [ -e "${qore_ci_nmf_farm}/${qore_ci_nmf_qmod}" ] || [ -L "${qore_ci_nmf_farm}/${qore_ci_nmf_qmod}" ]; }; then
                qore_ci_nmf_exposed=1
            fi
        done
        if [ -z "${qore_ci_nmf_exposed}" ]; then
            # a file of the same name in more than one directory is named once
            case " ${qore_ci_nmf_missing_files} " in
                *" ${qore_ci_nmf_base} "*)
                    ;;
                *)
                    qore_ci_nmf_missing_files="${qore_ci_nmf_missing_files:+${qore_ci_nmf_missing_files} }${qore_ci_nmf_base}"
                    ;;
            esac
            case " ${qore_ci_nmf_missing} " in
                *" ${qore_ci_nmf_name} "*)
                    ;;
                *)
                    qore_ci_nmf_missing="${qore_ci_nmf_missing:+${qore_ci_nmf_missing} }${qore_ci_nmf_name}"
                    ;;
            esac
        fi
    done
    if [ -n "${qore_ci_nmf_ifs_set}" ]; then
        IFS=$qore_ci_nmf_ifs
    else
        unset IFS
    fi
    qore_ci_nmf_restore_glob
    if [ "$qore_ci_nmf_linked" -gt 0 ]; then
        qore_ci_companion_sources "$qore_ci_nmf_farm" \
            "$("$qore_ci_nmf_qore" --module-dir 2>/dev/null || :)" \
            "$("$qore_ci_nmf_qore" --user-module-dir 2>/dev/null || :)" "$@" || return 1
    fi
    # the coverage of the run: the tests of the modules left out are skipped
    echo "-- native modules: ${qore_ci_nmf_linked} exposed, ${qore_ci_nmf_skipped} left out (built for another" \
        "module API)${qore_ci_nmf_skipped_names:+:${qore_ci_nmf_skipped_names}} --"
    qore_ci_native_module_notice_text=
    if [ -n "${qore_ci_nmf_missing}" ]; then
        qore_ci_nmf_msg="native modules of the image built only for module APIs other than ${qore_ci_nmf_apis}, which"
        qore_ci_nmf_msg="${qore_ci_nmf_msg} this qore loads, so their tests would be skipped:"
        qore_ci_nmf_msg="${qore_ci_nmf_msg} ${qore_ci_nmf_missing} (${qore_ci_nmf_missing_files})"
        if [ "${QORE_CI_NATIVE_MODULE_API_TRANSITION:-}" = "1" ]; then
            qore_ci_native_module_notice_text="QORE_CI_NATIVE_MODULE_API_TRANSITION=1: ${qore_ci_nmf_msg}; this job"
            qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} does not test them"
            # the database tests whose DBI driver is one of those modules cannot connect, and a QORE_DB_CONNSTR*
            # variable that is set but cannot be connected to fails them (qore#6885): the variables of the drivers
            # left out are unset, and named in the notice, so that those tests are skipped visibly
            qore_ci_nmf_unset_db
            if [ -n "${qore_ci_nmf_db}" ]; then
                qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text}; database tests not run, as"
                qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} their DBI driver is left out"
                qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} (variable unset):"
                qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} ${qore_ci_nmf_db}"
            fi
            qore_ci_native_module_notice
            return 0
        fi
        echo "qore_ci_native_module_farm: ${qore_ci_nmf_msg}; rebuild the image's native modules for module API" \
            "${qore_ci_nmf_apis}, or set QORE_CI_NATIVE_MODULE_API_TRANSITION=1 in a batch that changes the module" \
            "API (see ci-native-modules.sh)" >&2
        return 1
    fi
    # an override that is left set would let the next stale image pass: it is reported as loudly as one that is used
    if [ -n "${QORE_CI_NATIVE_MODULE_API_TRANSITION:-}" ]; then
        qore_ci_native_module_notice_text="QORE_CI_NATIVE_MODULE_API_TRANSITION is set but not needed, as every"
        qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} native module of the image has a build"
        qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} for module API ${qore_ci_nmf_apis}:"
        qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} remove it (.gitlab-ci.yml or the"
        qore_ci_native_module_notice_text="${qore_ci_native_module_notice_text} pipeline's variables)"
        qore_ci_native_module_notice
    fi
    return 0
}

# Unsets the QORE_DB_CONNSTR* variables whose DBI driver (the datasource string's type, before the first ':') is served
# only by modules left out (qore_ci_nmf_missing), for qore_ci_native_module_farm in QORE_CI_NATIVE_MODULE_API_TRANSITION
# mode; sets qore_ci_nmf_db to "<variable> (<driver>) ..." for those unset.  Keeps the caller's IFS and pathname
# expansion setting.  The unset reaches the tests only because the scripts call qore_ci_native_module_farm in the shell
# that runs them (sourced, not in a $(...) subshell or a pipeline).
qore_ci_nmf_unset_db() {
    qore_ci_nmf_db=
    qore_ci_nmf_ifs_set=${IFS+set}
    qore_ci_nmf_ifs=$IFS
    set -f
    IFS='
'
    for qore_ci_nmf_var in $(env | sed -n 's/^\(QORE_DB_CONNSTR[A-Za-z0-9_]*\)=.*/\1/p' | sort -u); do
        eval "qore_ci_nmf_val=\${${qore_ci_nmf_var}:-}"
        qore_ci_nmf_drv=${qore_ci_nmf_val%%:*}
        [ -n "${qore_ci_nmf_drv}" ] && [ "${qore_ci_nmf_drv}" != "${qore_ci_nmf_val}" ] || continue
        # the native modules that can serve the driver (the type is matched as it is: DBI driver names are
        # case-sensitive): the jdbc driver is the jni module's, the sybase driver is also served by the freetds module
        # (of the same source), every other driver by the module of its name
        case "${qore_ci_nmf_drv}" in
            jdbc) qore_ci_nmf_mods=jni ;;
            sybase) qore_ci_nmf_mods="sybase freetds" ;;
            *) qore_ci_nmf_mods=${qore_ci_nmf_drv} ;;
        esac
        # left out: a module that serves it is left out, and none that serves it is exposed in the farm
        qore_ci_nmf_left=
        qore_ci_nmf_served=
        # split at the spaces (the variable loop splits at newlines)
        IFS=' '
        set -- ${qore_ci_nmf_mods}
        IFS='
'
        for qore_ci_nmf_mod in "$@"; do
            case " ${qore_ci_nmf_missing} " in
                *" ${qore_ci_nmf_mod} "*) qore_ci_nmf_left=1 ;;
            esac
            set +f
            for qore_ci_nmf_qmod in "${qore_ci_nmf_farm}/${qore_ci_nmf_mod}"-api-*.qmod; do
                if [ "$(basename "${qore_ci_nmf_qmod}" | sed 's/-api-[^-]*\.qmod$//')" = "${qore_ci_nmf_mod}" ] \
                    && { [ -e "${qore_ci_nmf_qmod}" ] || [ -L "${qore_ci_nmf_qmod}" ]; }; then
                    qore_ci_nmf_served=1
                fi
            done
            set -f
        done
        if [ -n "${qore_ci_nmf_left}" ] && [ -z "${qore_ci_nmf_served}" ]; then
            unset "${qore_ci_nmf_var}"
            qore_ci_nmf_db="${qore_ci_nmf_db:+${qore_ci_nmf_db} }${qore_ci_nmf_var} (${qore_ci_nmf_drv})"
        fi
    done
    if [ -n "${qore_ci_nmf_ifs_set}" ]; then
        IFS=$qore_ci_nmf_ifs
    else
        unset IFS
    fi
    qore_ci_nmf_restore_glob
    return 0
}

# Prints the notice of qore_ci_native_module_farm about QORE_CI_NATIVE_MODULE_API_TRANSITION, if any: the native
# modules that the job does not test, or that the variable is set but not needed; the test scripts call it at the end
# of the job, so that the job's summary has it
qore_ci_native_module_notice() {
    if [ -n "${qore_ci_native_module_notice_text:-}" ]; then
        echo "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!"
        echo "!!! native modules: ${qore_ci_native_module_notice_text}"
        echo "!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!"
    fi
    return 0
}
