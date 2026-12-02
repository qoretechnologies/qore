#!/bin/sh
# cgmin.sh <build> <script> <row> <mode>: callgrind instructions per iteration of one loop ("row") of a bench script,
# the minimum over allocation layouts (qore#7193; see README.md in this directory)
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# <build>   a build directory with qore (and qcc for the aot modes) and libqore
# <script>  a bench script (bench/*.q): its first line is %modern, its loops start with "int t = 0;", it defines
#           "int sub f(int a)", and it runs the loop that L names N times
# <row>     the loop to run (the script's L value)
# <mode>    ast, ir, jit or tiered (qore --exec-mode), or aot0..aot3 (an executable built by the build's qcc -O<n>)
#
# For each layout k (0 .. CGROW_LAYOUTS - 1) the runs get an environment pad, and the script is rewritten:
# - the environment pad: the variable CGROW_ENV_PAD of k * CGROW_ENV_PAD_STEP characters (empty in layout 0) is added
#   to the environment of the runs, which moves the heap allocations made before the script is parsed (the process's
#   environment is copied to the heap at startup); the rest of the environment is the caller's;
# - a pad: after the first line, before anything else of the script is parsed, a constant string of k * CGROW_PAD_STEP
#   characters (the pad string itself has CGROW_PAD_STEP characters more in each layout, so every later heap
#   allocation, the member names of the classes declared first among them, moves);
# - k dead statements ("if (False) { f(<i>); }") after each "int t = 0;", which change what the parse allocates
#   between the objects of the loop's function, and (with the pads, k > 0) the loop pad: one more dead statement with
#   a string of k * CGROW_LOOP_PAD_STEP characters, which moves the strings of the loop relative to those of the
#   classes declared before it (glibc's strcmp() takes its slow page-cross path by the two strings' addresses together,
#   so both their common and their relative position must change between layouts);
# and the instructions of a run with N=CGROW_N1 less those of a run with N=CGROW_N0, over CGROW_N1 - CGROW_N0, give its
# value; the minimum over the layouts is printed.
#
# environment:
#   CGROW_LAYOUTS    the number of layouts (default 5)
#   CGROW_PAD        1 (default): the pads move with the layout; 0: no pads (the layouts of the old cgmin2.sh)
#   CGROW_PAD_STEP   the script pad's growth per layout in characters (default 816)
#   CGROW_ENV_PAD_STEP
#                    the environment pad's growth per layout in characters (default 816)
#   CGROW_LOOP_PAD_STEP
#                    the loop pad's growth per layout in characters (default 1232; 0: no loop pad)
#   CGROW_N0         the iterations of the first run (default 2000; given to the runs zero-padded to the width of
#                    CGROW_N1: N=02000, so that both runs have environments of the same size)
#   CGROW_N1         the iterations of the second run (default 22000)
#   CGROW_DECIMALS   0 (default): the value rounded to an integer (cgmin2.sh truncated it, which printed a value
#                    of the jit mode such as 825.99 as 825 and 826.00 as 826); n > 0: n decimals
#   CGROW_VERBOSE    1: also print "layout <k> <value>" for each layout on stderr
#   CGROW_VALGRIND   the valgrind command (default: valgrind)
#   CGROW_KEEP       a directory to copy each layout's script to (layout-<k>.q), to inspect them
#
# A script that requires modules of the "modules" directory beside it ("%requires <name>" for a modules/<name>.qm, ex:
# bench-module.q) runs with QORE_MODULE_DIR set to that directory alone, so that the modules load from their sources in
# the ast, ir, jit and tiered modes; in the aot modes the build's qcc compiles each of them with the mode's -O<n> into
# the temporary directory, once for all layouts (the layouts change only the script), and the executable and its runs
# get that directory instead.  QORE_MODULE_DIR is left as the caller's for the other scripts, whose environment, and so
# layouts, are unchanged.
B=$1
S=$2
L=$3
M=$4
if [ $# -ne 4 ]; then
    echo "usage: $0 <build> <script> <row> <mode>" >&2
    exit 2
fi
LAYOUTS=${CGROW_LAYOUTS:-5}
PAD=${CGROW_PAD:-1}
STEP=${CGROW_PAD_STEP:-816}
ESTEP=${CGROW_ENV_PAD_STEP:-816}
LSTEP=${CGROW_LOOP_PAD_STEP:-1232}
N0=${CGROW_N0:-2000}
N1=${CGROW_N1:-22000}
DEC=${CGROW_DECIMALS:-0}
VG=${CGROW_VALGRIND:-valgrind}
case $M in
    ast|ir|jit|tiered) ;;
    aot[0-3]) ;;
    *) echo "$0: unknown mode '$M' (ast, ir, jit, tiered, aot0..aot3)" >&2; exit 2 ;;
esac
for v in "$LAYOUTS" "$STEP" "$ESTEP" "$LSTEP" "$N0" "$N1" "$DEC"; do
    case $v in
        ''|*[!0-9]*) echo "$0: CGROW_LAYOUTS, CGROW_PAD_STEP, CGROW_ENV_PAD_STEP, CGROW_LOOP_PAD_STEP," \
            "CGROW_N0, CGROW_N1 and CGROW_DECIMALS must be non-negative integers" >&2; exit 2 ;;
        # the shell's arithmetic and printf read a number with a leading zero as octal (08 is invalid, 010 is 8)
        0?*) echo "$0: '$v': CGROW_LAYOUTS, CGROW_PAD_STEP, CGROW_ENV_PAD_STEP, CGROW_LOOP_PAD_STEP, CGROW_N0," \
            "CGROW_N1 and CGROW_DECIMALS must be decimal numbers without a leading zero" >&2; exit 2 ;;
    esac
done
if [ "$LAYOUTS" -lt 1 ] || [ "$N1" -le "$N0" ]; then
    echo "$0: CGROW_LAYOUTS must be at least 1 and CGROW_N1 greater than CGROW_N0" >&2
    exit 2
fi
if [ ! -f "$S" ]; then
    echo "$0: no script '$S'" >&2
    exit 2
fi
if [ "$(sed -n 1p "$S")" != "%modern" ]; then
    echo "$0: the first line of '$S' is not %modern" >&2
    exit 2
fi
case $M in
    aot*) if [ ! -x "$B/qcc" ]; then
              echo "$0: the build '$B' has no qcc (build its qcc target) for the mode $M" >&2
              exit 2
          fi ;;
esac
# the scripts run nothing for an unknown row (most have no default case), which would measure a value of about 0
if ! grep -F "case \"$L\":" "$S" > /dev/null; then
    echo "$0: '$S' has no row '$L' (no 'case \"$L\":')" >&2
    exit 2
fi
# N0 and N1 as decimal numbers of the same width (zero-padded: ENV.N.toInt() reads "02000" as 2000), so that the two
# runs of a layout have environments of the same size
W=$(( ${#N0} > ${#N1} ? ${#N0} : ${#N1} ))
N0P=$(printf "%0${W}d" "$N0")
N1P=$(printf "%0${W}d" "$N1")
O=$(mktemp -d "${TMPDIR:-/tmp}/cgmin.XXXXXX") || exit 1
trap 'rm -rf "$O"' EXIT
trap 'exit 1' HUP INT TERM

# the modules of the modules directory that the script requires (see above)
MD=$(cd "$(dirname "$S")" && pwd)/modules
MODS=
for m in $(sed -n 's/^%requires[[:space:]]\{1,\}\([A-Za-z0-9_]\{1,\}\)[[:space:]]*$/\1/p' "$S"); do
    if [ -f "$MD/$m.qm" ]; then
        MODS="$MODS $m"
    fi
done
MDIR=
if [ -n "$MODS" ]; then
    case $M in
        aot*) MDIR=$O/modules
              mkdir "$MDIR" || exit 1
              for m in $MODS; do
                  if ! QORE_MODULE_DIR=$MDIR LD_LIBRARY_PATH=$B "$B/qcc" -O"${M#aot}" -m -o "$MDIR/$m.qmod" \
                          "$MD/$m.qm" > "$O/qcc.log" 2>&1; then
                      cat "$O/qcc.log" >&2
                      exit 1
                  fi
              done ;;
        *) MDIR=$MD ;;
    esac
fi

# run <n>: the instructions of a run of the layout's script (or executable) with N=<n>
run() {
    if [ "$PAD" = 1 ]; then
        # the environment pad (in a subshell: command substitution); the rest of the environment is the caller's
        CGROW_ENV_PAD=$envpad
        export CGROW_ENV_PAD
    fi
    if [ -n "$MDIR" ]; then
        # the modules of the script (in the subshell as well)
        QORE_MODULE_DIR=$MDIR
        export QORE_MODULE_DIR
    fi
    case $M in
        aot*) L=$L N=$1 LD_LIBRARY_PATH=$B $VG --tool=callgrind --fair-sched=yes \
                --callgrind-out-file="$O/cg.out" "$O/exe" -b > /dev/null 2> "$O/cg.log" ;;
        *) L=$L N=$1 QORE_JIT_SYNC_COMPILE=1 LD_LIBRARY_PATH=$B $VG --tool=callgrind --fair-sched=yes \
                --callgrind-out-file="$O/cg.out" "$B/qore" -b --exec-mode=$M "$O/bench.q" > /dev/null 2> "$O/cg.log" ;;
    esac
    rc=$?
    c=$(sed -n 's/.*Collected : \([0-9][0-9]*\).*/\1/p' "$O/cg.log")
    if [ $rc -ne 0 ] || [ -z "$c" ]; then
        echo "$0: the run with N=$1 of layout $k failed (exit code $rc):" >&2
        cat "$O/cg.log" >&2
        return 1
    fi
    rm -f "$O/cg.out" "$O/cg.log"
    echo "$c"
}

min=
k=0
while [ $k -lt "$LAYOUTS" ]; do
    dead=""
    i=0
    while [ $i -lt $k ]; do
        dead="$dead if (False) { f($i); }"
        i=$((i + 1))
    done
    if [ "$PAD" = 1 ] && [ $k -gt 0 ] && [ "$LSTEP" -gt 0 ]; then
        # the loop pad: a dead statement with a string of k * LSTEP characters
        dead="$dead if (False) { f(\"$(awk -v n=$((k * LSTEP)) 'BEGIN { while (n-- > 0) printf "l" }')\".size()); }"
    fi
    {
        sed -n 1p "$S"
        if [ "$PAD" = 1 ]; then
            # the pad: a string of k * STEP characters, parsed before anything else of the script
            printf 'const CGROW_PAD = "%s";\n' "$(awk -v n=$((k * STEP)) 'BEGIN { while (n-- > 0) printf "p" }')"
        fi
        sed "1d;s/int t = 0;/int t = 0;$dead/" "$S"
    } > "$O/bench.q"
    envpad=$(awk -v n=$((k * ESTEP)) 'BEGIN { while (n-- > 0) printf "e" }')
    if [ -n "$CGROW_KEEP" ]; then
        mkdir -p "$CGROW_KEEP" && cp "$O/bench.q" "$CGROW_KEEP/layout-$k.q" || exit 1
    fi
    case $M in
        # the script's modules, if any, in a subshell
        aot*) # shellcheck disable=SC2086
              if ! (if [ -n "$MDIR" ]; then QORE_MODULE_DIR=$MDIR; export QORE_MODULE_DIR; fi
                    LD_LIBRARY_PATH=$B exec "$B/qcc" $CGROW_QCC_FLAGS -O"${M#aot}" -o "$O/exe" "$O/bench.q") > "$O/qcc.log" 2>&1; then
                  cat "$O/qcc.log" >&2
                  exit 1
              fi ;;
    esac
    a=$(run "$N0P") || exit 1
    b=$(run "$N1P") || exit 1
    v=$(awk -v a="$a" -v b="$b" -v d="$((N1 - N0))" -v p="$DEC" 'BEGIN {
        printf "%." p "f", (b - a) / d }')
    if [ "$CGROW_VERBOSE" = 1 ]; then
        echo "layout $k $v" >&2
    fi
    if [ -z "$min" ] || awk -v v="$v" -v m="$min" 'BEGIN { exit !(v + 0 < m + 0) }'; then
        min=$v
    fi
    k=$((k + 1))
done
echo "$min"
