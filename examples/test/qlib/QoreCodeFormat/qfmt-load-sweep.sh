#!/usr/bin/env bash
# -*- mode: sh; indent-tabs-mode: nil -*-
#
# qfmt-load-sweep.sh Copyright 2026 Qore Technologies, s.r.o.
#
# Checks qfmt (the QoreCodeFormat module) against Qore's own parser: formats a copy of qlib in place with the
# formatter of the tree (or of a revision of it), then loads every top-level user module from the original copy and
# from the formatted copy and reports the modules that load from the original but not after formatting.  It also
# compares the code tokens of every formatted file with its original (qfmt-token-diff.py) and reports the files whose
# code changed beyond the allowed normalisations.
#
# usage: qfmt-load-sweep.sh [options]
#   --tree <dir>       the qore source tree with the formatter (default: the tree of this script)
#   --rev <rev>        take qlib and bin/qfmt from this git revision of the tree instead of its working files
#   --qore <binary>    the qore binary (default: <tree>/build-debug/qore); its directory is put in LD_LIBRARY_PATH
#                      and its modules/astparser directory in the module path
#   --astparser <dir>  the directory of the astparser module (default: the qore binary's modules/astparser)
#   --work-root <dir>  the directory to make the work directory in (default: ~/tmp)
#   --jobs <n>         parallel jobs (default: 8)
#   --modules <list>   load only these modules (space-separated names); all files are still formatted
#   --timeout <secs>   time limit for each module load (default: 180)
#   --keep             keep the work directory
#   --reuse <dir>      only compare tokens and report again for the work directory of an earlier run with --keep
#                      (ex: after a change to qfmt-token-diff.py)
#
# Token diff classes: see qfmt-token-diff.py; TRAILING-COMMA-DROPPED, TRAILING-COMMA-ADDED, BRACES-ADDED and
# BRACES-REMOVED are normalisations that do not change the code and are only counted, the others are listed per file.
#
# The exit status is 0 if every module that loads before formatting loads after it, the formatter reports no error
# and no file has a token diff other than the normalisations, 1 otherwise, and 2 on a usage or setup error.
#
# ex: examples/test/qlib/QoreCodeFormat/qfmt-load-sweep.sh --rev HEAD --work-root ~/tmp

set -u -o pipefail

script_dir=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
tree=$(cd "$script_dir/../../../.." && pwd)
rev=""
qore=""
astparser_dir=""
work_root="$HOME/tmp"
jobs=8
modules_only=""
load_timeout=180
keep=0
reuse=""

die() {
    echo "qfmt-load-sweep: $*" >&2
    exit 2
}

while [ $# -gt 0 ]; do
    case "$1" in
        --tree) tree=$(cd "$2" && pwd) || die "no tree $2"; shift 2 ;;
        --rev) rev="$2"; shift 2 ;;
        --qore) qore="$2"; shift 2 ;;
        --astparser) astparser_dir=$(cd "$2" && pwd) || die "no astparser directory $2"; shift 2 ;;
        --work-root) work_root="$2"; shift 2 ;;
        --jobs) jobs="$2"; shift 2 ;;
        --modules) modules_only="$2"; shift 2 ;;
        --timeout) load_timeout="$2"; shift 2 ;;
        --keep) keep=1; shift ;;
        --reuse) reuse=$(cd "$2" && pwd) || die "no work directory $2"; keep=1; shift 2 ;;
        -h|--help) sed -n '4,36p' "$0"; exit 0 ;;
        *) die "unknown argument: $1" ;;
    esac
done

[ -n "$qore" ] || qore="$tree/build-debug/qore"
[ -x "$qore" ] || die "no qore binary at $qore"
qore=$(cd "$(dirname "$qore")" && pwd)/$(basename "$qore")
qore_dir=$(dirname "$qore")
[ -n "$astparser_dir" ] || astparser_dir="$qore_dir/modules/astparser"
[ -d "$astparser_dir" ] || die "no astparser module directory at $astparser_dir"
case "$jobs" in ''|*[!0-9]*) die "--jobs needs a number" ;; esac

# never pass database credentials to the modules loaded here
for v in $(env | grep -o '^QORE_DB_CONNSTR[A-Z_0-9]*'); do
    unset "$v"
done
unset QORE_INCLUDE_DIR
export LD_LIBRARY_PATH="$qore_dir${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"

kill_tree() {
    # ends the processes below a process, children first
    local child
    for child in $(pgrep -P "$1"); do
        kill_tree "$child"
    done
    [ "$1" = $$ ] || kill -TERM "$1" 2>/dev/null
}

if [ -n "$reuse" ]; then
    work="$reuse"
    [ -f "$work/files.txt" ] && [ -f "$work/modules-report.txt" ] || die "$work is not a complete work directory"
else
    mkdir -p "$work_root" || die "cannot make $work_root"
    work=$(mktemp -d "$work_root/qfmt-load-sweep.XXXXXX") || die "cannot make a work directory in $work_root"
fi

cleanup() {
    local rc=$?
    # end any process still running from this script (xargs, timeout, qore, python)
    kill_tree $$
    if [ "$keep" = 1 ]; then
        echo "work directory kept: $work"
    else
        rm -rf -- "$work"
    fi
    exit $rc
}
trap cleanup EXIT
trap 'exit 130' INT TERM

orig="$work/orig"
fmt="$work/fmt"

first_error() {
    # the first error line of a load, without the work directory
    grep -m 1 -E 'error:|EXCEPTION|exception|loaded from' "$1" | sed "s#$work/##g" | cut -c 1-300
}

if [ -z "$reuse" ]; then
    # 1. the sources: a snapshot, so that edits made to the tree during the run do not change it
    src="$work/src"
    mkdir -p "$src/bin"
    if [ -n "$rev" ]; then
        git -C "$tree" archive "$rev" qlib bin/qfmt | tar -x -C "$src" || die "cannot export $rev from $tree"
        label="$(git -C "$tree" rev-parse --short "$rev")"
    else
        rsync -a --exclude='*.qmod' "$tree/qlib/" "$src/qlib/" || die "cannot copy $tree/qlib"
        cp "$tree/bin/qfmt" "$src/bin/qfmt" || die "cannot copy $tree/bin/qfmt"
        label="working tree of $(git -C "$tree" rev-parse --short HEAD 2>/dev/null || echo '?')"
        [ -z "$(git -C "$tree" status --porcelain -- qlib bin/qfmt 2>/dev/null)" ] || label="$label (with local changes)"
    fi
    rsync -a --exclude='*.qmod' "$src/qlib/" "$orig/" || die "cannot copy qlib to $orig"
    rsync -a --exclude='*.qmod' "$src/qlib/" "$fmt/" || die "cannot copy qlib to $fmt"

    echo "qfmt-load-sweep: sources: $label; qore: $qore; work: $work"

    # 2. format every source file of the fmt copy in place with the formatter of the orig copy (never modified)
cf_path=$(QORE_MODULE_DIR="$orig:$astparser_dir" "$qore" -e '%requires QoreCodeFormat
printf("%s\n", get_module_hash().QoreCodeFormat.filename);' 2>&1)
    case "$cf_path" in
        "$orig/"*) echo "qfmt-load-sweep: QoreCodeFormat loaded from $cf_path" ;;
        *) die "QoreCodeFormat is not loaded from $orig: $cf_path" ;;
    esac

    (cd "$fmt" && find . -type f \( -name '*.qm' -o -name '*.qc' -o -name '*.ql' \) | sed 's#^\./##' | sort) \
        > "$work/files.txt"
    nfiles=$(wc -l < "$work/files.txt")
    echo "qfmt-load-sweep: formatting $nfiles files"
    (cd "$fmt" && QORE_MODULE_DIR="$orig:$astparser_dir" xargs -P "$jobs" -n 20 -d '\n' \
        timeout -k 10 900 "$qore" "$src/bin/qfmt" -i < "$work/files.txt" > "$work/format.log" 2>&1)
    fmt_rc=$?
    # a qfmt run that fails (or is ended by its time limit) may have left files unformatted, which would then load
    # and compare as the original: it is a formatter error even when it printed no diagnostic
    if [ "$fmt_rc" -ne 0 ]; then
        echo "qfmt: a formatter run failed (xargs exit status $fmt_rc); files may be left unformatted" \
            >> "$work/format.log"
    fi
    nfmt_err=$(grep -c '^qfmt: ' "$work/format.log")
    [ "$nfmt_err" -eq 0 ] || echo "qfmt-load-sweep: $nfmt_err formatter errors (see below)"

    # 3. load every top-level module from both copies
    if [ -n "$modules_only" ]; then
        printf '%s\n' $modules_only > "$work/modules.txt"
    else
        {
            for f in "$orig"/*.qm; do
                basename "$f" .qm
            done
            for d in "$orig"/*/; do
                n=$(basename "$d")
                [ -f "$d/$n.qm" ] && echo "$n"
            done
        } | sort -u > "$work/modules.txt"
    fi
    nmods=$(wc -l < "$work/modules.txt")
    echo "qfmt-load-sweep: loading $nmods modules from $orig and $fmt"
    mkdir -p "$work/load/orig" "$work/load/fmt"

    export qore astparser_dir load_timeout work
    load_one() {
        # $1: orig|fmt, $2: module name
        local mode=$1 name=$2 dir="$work/$1" out="$work/load/$1/$2"
        local code
        code=$(printf '%%requires %s\nprintf("%%s\\n", get_module_hash(){"%s"}.filename);' "$name" "$name")
        QORE_MODULE_DIR="$dir:$astparser_dir" timeout -k 10 "$load_timeout" "$qore" --enable-debug -e "$code" \
            > "$out.out" 2>&1 < /dev/null
        local rc=$?
        # a load counts only if the module came from the copy under test
        local loaded_from
        loaded_from=$(tail -n 1 "$out.out")
        if [ $rc -eq 0 ] && [[ "$loaded_from" != "$dir/"* ]]; then
            echo "qfmt-load-sweep: $name loaded from $loaded_from, not $dir" >> "$out.out"
            rc=99
        fi
        echo "$rc" > "$out.rc"
    }
    export -f load_one
    sed 's/^/orig /; p; s/^orig /fmt /' "$work/modules.txt" \
        | xargs -P "$jobs" -L 1 bash -c 'load_one "$0" "$1"' \
        || die "a module load worker failed (xargs exit status $?)"

    : > "$work/modules-report.txt"
    n_ok=0; n_diff=0; n_both=0; n_fixed=0
    while read -r name; do
        # every load has a result, or the run is not complete
        [ -s "$work/load/orig/$name.rc" ] && [ -s "$work/load/fmt/$name.rc" ] \
            || die "no load result for module $name"
        rc_o=$(cat "$work/load/orig/$name.rc")
        rc_f=$(cat "$work/load/fmt/$name.rc")
        if [ "$rc_o" = 0 ] && [ "$rc_f" = 0 ]; then
            n_ok=$((n_ok + 1))
            echo "OK        $name" >> "$work/modules-report.txt"
        elif [ "$rc_o" = 0 ]; then
            n_diff=$((n_diff + 1))
            echo "DIFF      $name: $(first_error "$work/load/fmt/$name.out")" >> "$work/modules-report.txt"
        elif [ "$rc_f" = 0 ]; then
            n_fixed=$((n_fixed + 1))
            echo "FMT-ONLY  $name: orig: $(first_error "$work/load/orig/$name.out")" >> "$work/modules-report.txt"
        else
            n_both=$((n_both + 1))
            echo "BOTH-FAIL $name: $(first_error "$work/load/orig/$name.out")" >> "$work/modules-report.txt"
        fi
    done < "$work/modules.txt"
    printf '%s\n' "$nfmt_err" "$nmods" "$n_ok" "$n_diff" "$n_both" "$n_fixed" > "$work/counts.txt"
fi

{ read -r nfmt_err; read -r nmods; read -r n_ok; read -r n_diff; read -r n_both; read -r n_fixed; } < "$work/counts.txt"
nfiles=$(wc -l < "$work/files.txt")

# 4. token comparison
python3 -I -B "$script_dir/qfmt-token-diff.py" "$orig" "$fmt" "$work/files.txt" "$jobs" | sort -t "$(printf '\t')" -k 2 \
    > "$work/token-diffs.txt" || die "the token comparison failed"
# the normalisations that do not change the code
harmless='^(TRAILING-COMMA-DROPPED|TRAILING-COMMA-ADDED|BRACES-ADDED|BRACES-REMOVED)	'
n_tok=$(grep -vcE "$harmless" "$work/token-diffs.txt")
n_tok_files=$(grep -vE "$harmless" "$work/token-diffs.txt" | cut -f 2 | sort -u | wc -l)

# report
echo
echo "=== formatter errors ($nfmt_err) ==="
grep '^qfmt: ' "$work/format.log" | sed "s#$work/##g" | cut -c 1-300
echo
echo "=== modules ($nmods): OK $n_ok  DIFF $n_diff  BOTH-FAIL $n_both  FMT-ONLY $n_fixed ==="
grep -v '^OK ' "$work/modules-report.txt" | sort
echo
echo "=== DIFF modules by the source of their first error (a module whose dependency fails is counted there) ==="
grep '^DIFF ' "$work/modules-report.txt" | sed -E 's/^DIFF +[^:]+: //; s#^fmt/([^/:]+)[^ ]*:[0-9]+(:[0-9]+)?: .*#\1#; s#\.qm$##' \
    | sort | uniq -c | sort -rn
echo
echo "=== DIFF modules by first error (file, position and names in quotes removed) ==="
grep '^DIFF ' "$work/modules-report.txt" | sed -E 's/^DIFF +[^:]+: //; s#^[^ ]*:[0-9]+(:[0-9]+)?: ##; s/ \(while loading.*//' \
    | sed -E "s/'[^']*'/'...'/g; s/\"[^\"]*\"/\"...\"/g" | cut -c 1-160 | sort | uniq -c | sort -rn
echo
echo "=== token diffs: files per class ($(cut -f 2 "$work/token-diffs.txt" | sort -u | wc -l) of $nfiles files differ) ==="
cut -f 1 "$work/token-diffs.txt" | sort | uniq -c | sort -rn
echo
echo "=== token diffs other than normalisations: $n_tok in $n_tok_files files (class, file, changes, first change) ==="
grep -vE "$harmless" "$work/token-diffs.txt" | sort -s -t "$(printf '\t')" -k 1,1 | cut -c 1-400

[ "$n_diff" -eq 0 ] && [ "$n_tok" -eq 0 ] && [ "$nfmt_err" -eq 0 ]
