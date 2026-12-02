#!/bin/sh
# jitcost.sh <build> [<base build>]: the JIT compile cost of a build in host instructions per Qore statement, at each
# JIT optimization level, or of a build and a base build with the delta (see README.md in this directory)
#
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Prints one line per level, in the order of LEVELS:
#   L<level> <Ir per statement>                                   (one build)
#   L<level> <base Ir per statement> <Ir per statement> <delta>   (two builds)
#
# environment:
#   LEVELS            the JIT optimization levels (default: "0 1 2 3")
#   JITCOST_N0, JITCOST_N1  the numbers of statements of the two probe functions (default: 24 and 48)
#   JITCOST_VALGRIND  the valgrind command (default: valgrind)
#   JITCOST_WRAP      a command prefix for each run, ex: "qbuild --count --"
if [ $# -lt 1 ] || [ $# -gt 2 ]; then
    echo "usage: $0 <build> [<base build>]" >&2
    exit 2
fi
NEW=$1
BASE=$2
LEVELS=${LEVELS:-0 1 2 3}
N0=${JITCOST_N0:-24}
N1=${JITCOST_N1:-48}
VALGRIND=${JITCOST_VALGRIND:-valgrind}
case $N0$N1 in
    *[!0-9]*) echo "$0: JITCOST_N0 and JITCOST_N1 must be numbers" >&2; exit 2 ;;
esac
[ "$N1" -gt "$N0" ] || { echo "$0: JITCOST_N1 must be greater than JITCOST_N0" >&2; exit 2; }
for level in $LEVELS; do
    case $level in
        0|1|2|3) ;;
        *) echo "$0: LEVELS must be levels 0 to 3; got '$level'" >&2; exit 2 ;;
    esac
done
O=$(mktemp -d "${TMPDIR:-/tmp}/jitcost.XXXXXX") || exit 1
trap 'rm -rf "$O"' EXIT
trap 'exit 1' HUP INT TERM

# writes the probe: a function of n statements that cycle through a declaration, an arithmetic update, an if, a
# sprintf() call, a short for loop and a method call, called once
probe() {
    n=$1
    {
        echo '%modern'
        echo 'int sub f(int x) {'
        echo '    int t = 0;'
        i=0
        while [ $i -lt $n ]; do
            case $((i % 6)) in
                0) echo "    int a$i = x + $i;" ;;
                1) echo "    t += a$((i - 1)) * 2;" ;;
                2) echo "    if (t > $((i * 10))) { t -= $i; }" ;;
                3) echo "    string s$i = sprintf(\"%d\", t);" ;;
                4) echo "    for (int j = 0; j < 3; ++j) { t += j; }" ;;
                5) echo "    t += s$((i - 2)).size();" ;;
            esac
            i=$((i + 1))
        done
        echo '    return t;'
        echo '}'
        echo 'printf("%d\n", f(1));'
    } > "$O/probe$n.q"
}
probe $N0
probe $N1

# prints the instructions of a run of a probe of a build at a level
run() {
    b=$1; level=$2; n=$3
    QORE_JIT_OPT_LEVEL=$level QORE_JIT_SYNC_COMPILE=1 LD_LIBRARY_PATH=$b $JITCOST_WRAP $VALGRIND --tool=callgrind \
        --callgrind-out-file="$O/cg.out" "$b/qore" --exec-mode=jit "$O/probe$n.q" > /dev/null 2> "$O/cg.log"
    v=$(grep -o "Collected : [0-9]*" "$O/cg.log" | awk '{print $3}')
    rm -f "$O/cg.out"
    if [ -z "$v" ]; then
        echo "$0: the run of $b at level $level with $n statements failed:" >&2
        cat "$O/cg.log" >&2
        return 1
    fi
    echo "$v"
}

# prints the instructions per statement of a build at a level
per_stmt() {
    a=$(run "$1" "$2" $N0) || return 1
    b=$(run "$1" "$2" $N1) || return 1
    echo $(( (b - a) / (N1 - N0) ))
}

rc=0
for level in $LEVELS; do
    v=$(per_stmt "$NEW" $level) || { rc=1; v=-; }
    if [ -n "$BASE" ]; then
        bv=$(per_stmt "$BASE" $level) || { rc=1; bv=-; }
        if [ "$v" = - ] || [ "$bv" = - ]; then
            echo "L$level $bv $v -"
        else
            echo "L$level $bv $v $((v - bv))"
        fi
    else
        echo "L$level $v"
    fi
done
exit $rc
