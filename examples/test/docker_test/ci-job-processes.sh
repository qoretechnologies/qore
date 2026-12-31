# -*- mode: sh -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# Sourced by the Linux and macOS CI scripts: no process a CI job starts may outlive the job's script.  The runner ends
# a job when its output is closed, so a process that still holds the output, such as a server a test started and never
# stopped, makes the job wait for it until the job's time limit: job 213206 waited 9 minutes after its last test and
# then failed on its time limit.  run_tests.sh fails a test that leaves processes running; this also ends the
# processes the script started otherwise, and fails the job loudly when there are any.  run_tests.sh sources it as
# well, for qore_ci_running_processes().
#
# Never scans /proc/[0-9]*/environ, never runs ps -E, and never prints full command lines or foreign processes.

# Prints the state of each owned process ID given that is still running, one line per process (Linux only):
# - "watcher <pid>": the watcher that BusyBox timeout leaves while it runs its command, which checks once a second
#   whether the command is still running, so it can still be there for up to a second after the command ended; the
#   caller ends it without counting it (the command, if it is still running, is listed itself)
# - "running <pid> <comm>": any other process (prints comm only, plus "(<script basename>)" only when comm is "qore")
# Nothing is printed for a process that has ended: one that was listed but ended before it was examined here, such
# as a watcher whose command had ended, is not running, whether it is gone, exiting (PF_EXITING) or a zombie that its
# parent has not reaped yet.  /proc is ${QORE_CI_PROC} if set.
qore_ci_running_processes() {
    _qore_ci_proc=${QORE_CI_PROC:-/proc}
    for _qore_ci_rp in "$@"; do
        # the executable of a process of another user cannot be read
        _qore_ci_rp_exe=$(readlink "${_qore_ci_proc}/${_qore_ci_rp}/exe" 2>/dev/null) || _qore_ci_rp_exe=""
        # the state follows the command name, which is in parentheses and can contain spaces and parentheses itself;
        # a zombie (Z) or dead (X) process has ended
        if ! _qore_ci_rp_stat=$(cat 2>/dev/null < "${_qore_ci_proc}/${_qore_ci_rp}/stat"); then
            continue
        fi
        _qore_ci_rp_comm=${_qore_ci_rp_stat#*(}
        _qore_ci_rp_comm=${_qore_ci_rp_comm%)*}
        _qore_ci_rp_state=${_qore_ci_rp_stat##*) }
        case "${_qore_ci_rp_state%% *}" in
            Z|X|x) continue ;;
        esac
        # a process that is exiting, but is not a zombie yet, has ended too: the kernel sets PF_EXITING (0x4) in its
        # flags, the 7th field after the command name, before it releases the process's memory
        read -r _qore_ci_rp_s _qore_ci_rp_ppid _qore_ci_rp_pgrp _qore_ci_rp_sid _qore_ci_rp_tty _qore_ci_rp_tpgid \
            _qore_ci_rp_flags _qore_ci_rp_f8 _qore_ci_rp_f9 _qore_ci_rp_f10 _qore_ci_rp_f11 _qore_ci_rp_f12 \
            _qore_ci_rp_f13 _qore_ci_rp_f14 _qore_ci_rp_f15 _qore_ci_rp_f16 _qore_ci_rp_f17 _qore_ci_rp_f18 \
            _qore_ci_rp_f19 _qore_ci_rp_start _qore_ci_rp_rest <<EOF
${_qore_ci_rp_state}
EOF
        case "${_qore_ci_rp_flags}" in
            ''|*[!0-9]*) ;;
            *)
                if [ $((_qore_ci_rp_flags & 4)) -ne 0 ]; then
                    continue
                fi
                ;;
        esac
        # a process named timeout whose executable link could not be read is looked at once more before it counts:
        # a BusyBox timeout watcher that is just ending or racing with exec can expose an unreadable exe briefly
        if [ -z "${_qore_ci_rp_exe}" ] && [ "${_qore_ci_rp_comm}" = timeout ]; then
            _qore_ci_rp_exe=$(readlink "${_qore_ci_proc}/${_qore_ci_rp}/exe" 2>/dev/null) || _qore_ci_rp_exe=""
            if ! _qore_ci_rp_stat=$(cat 2>/dev/null < "${_qore_ci_proc}/${_qore_ci_rp}/stat"); then
                continue
            fi
            _qore_ci_rp_comm=${_qore_ci_rp_stat#*(}
            _qore_ci_rp_comm=${_qore_ci_rp_comm%)*}
            _qore_ci_rp_state=${_qore_ci_rp_stat##*) }
            case "${_qore_ci_rp_state%% *}" in
                Z|X|x) continue ;;
            esac
            read -r _qore_ci_rp_s _qore_ci_rp_ppid _qore_ci_rp_pgrp _qore_ci_rp_sid _qore_ci_rp_tty _qore_ci_rp_tpgid \
                _qore_ci_rp_flags _qore_ci_rp_f8 _qore_ci_rp_f9 _qore_ci_rp_f10 _qore_ci_rp_f11 _qore_ci_rp_f12 \
                _qore_ci_rp_f13 _qore_ci_rp_f14 _qore_ci_rp_f15 _qore_ci_rp_f16 _qore_ci_rp_f17 _qore_ci_rp_f18 \
                _qore_ci_rp_f19 _qore_ci_rp_start2 _qore_ci_rp_rest <<EOF
${_qore_ci_rp_state}
EOF
            if [ -n "${_qore_ci_rp_start}" ] && [ "${_qore_ci_rp_start2}" != "${_qore_ci_rp_start}" ]; then
                continue
            fi
            case "${_qore_ci_rp_flags}" in
                ''|*[!0-9]*) ;;
                *)
                    if [ $((_qore_ci_rp_flags & 4)) -ne 0 ]; then
                        continue
                    fi
                    ;;
            esac
        fi
        case "${_qore_ci_rp_exe}" in
            */busybox)
                if [ "${_qore_ci_rp_comm}" = timeout ]; then
                    echo "watcher ${_qore_ci_rp}"
                    continue
                fi
                if _qore_ci_rp_arg0=$(awk 'BEGIN { RS = "\0"; if ((getline a < ARGV[1]) > 0) print a; exit }' \
                        "${_qore_ci_proc}/${_qore_ci_rp}/cmdline" 2>/dev/null) \
                        && [ "${_qore_ci_rp_arg0##*/}" = timeout ]; then
                    echo "watcher ${_qore_ci_rp}"
                    continue
                fi
                ;;
        esac
        _qore_ci_rp_label=${_qore_ci_rp_comm}
        if [ "${_qore_ci_rp_comm}" = qore ] && [ -r "${_qore_ci_proc}/${_qore_ci_rp}/cmdline" ]; then
            _qore_ci_rp_script=$(tr '\0' '\n' < "${_qore_ci_proc}/${_qore_ci_rp}/cmdline" 2>/dev/null | awk '
                NR == 1 { next }
                /^-/ { next }
                /\.(qtest|q|qr)$/ { n = split($0, a, "/"); print a[n]; exit }
                first == "" { n = split($0, a, "/"); first = a[n] }
                END { if (first != "") print first }')
            if [ -n "${_qore_ci_rp_script}" ]; then
                _qore_ci_rp_label="qore (${_qore_ci_rp_script})"
            fi
        fi
        echo "running ${_qore_ci_rp} ${_qore_ci_rp_label}"
    done
}

# Retained for compatibility with CI scripts that call it at job start; also snapshots pre-existing processes
# (pid:starttime on Linux, pid on macOS) into QORE_CI_JOB_PREEXISTING so qore_ci_end_job_processes() spares anything
# that already existed before the job started without reading /proc/*/environ, and records any outer QORE_CI_JOB_MARK
# so a job script run inside another job never sweeps sibling processes in a shared PID namespace.
qore_ci_mark_job_processes() {
    _qore_ci_proc=${QORE_CI_PROC:-/proc}
    _qore_ci_self=${QORE_CI_SELF_PID:-$$}
    _qore_ci_outer_mark=${QORE_CI_JOB_MARK:-}
    QORE_CI_JOB_MARK="qore-ci-job.${_qore_ci_self}"
    export QORE_CI_JOB_MARK
    if [ -r "${_qore_ci_proc}/self/stat" ]; then
        QORE_CI_JOB_PREEXISTING=$(awk -v proc="${_qore_ci_proc}" 'BEGIN {
            for (i = 1; i < ARGC; ++i) {
                f = ARGV[i]
                if ((getline line < f) > 0) {
                    last = 0
                    while ((j = index(substr(line, last + 1), ")")) > 0) {
                        last += j
                    }
                    n = split(substr(line, last + 2), field, " ")
                    if (n >= 20) {
                        pid = substr(f, length(proc) + 2)
                        sub(/\/stat$/, "", pid)
                        printf "%s:%s ", pid, field[20]
                    }
                }
                close(f)
            }
            exit
        }' "${_qore_ci_proc}"/[0-9]*/stat 2>/dev/null)
    else
        QORE_CI_JOB_PREEXISTING=$(ps -A -o pid= 2>/dev/null | tr '\n' ' ')
    fi
}

# Pure helper: returns 0 only if the given /proc/<pid>/ns/pid symlink target ($1) is a valid PID namespace distinct
# from the Linux initial PID namespace inode (PROC_PID_INIT_INO = 4026531836, or $2 if overridden for testing).
qore_ci_pid_ns_is_private() {
    _qore_ci_ns_link=${1:-}
    _qore_ci_init_ino=${2:-4026531836}
    case "${_qore_ci_ns_link}" in
        pid:\[[0-9]*\])
            _qore_ci_ns_ino=${_qore_ci_ns_link#pid:\[}
            _qore_ci_ns_ino=${_qore_ci_ns_ino%\]}
            case "${_qore_ci_ns_ino}" in
                ''|*[!0-9]*) return 1 ;;
            esac
            [ "${_qore_ci_ns_ino}" != "${_qore_ci_init_ino}" ]
            return $?
            ;;
    esac
    return 1
}

# Returns 0 only when verifiable system facts prove this job runs inside a private PID namespace of its own (never by
# a CI environment variable alone; when in doubt, returns 1 so foreign processes are never touched).
qore_ci_in_own_pid_namespace() {
    _qore_ci_proc=${QORE_CI_PROC:-/proc}
    _qore_ci_self=${QORE_CI_SELF_PID:-$$}
    if [ ! -r "${_qore_ci_proc}/1/stat" ]; then
        return 1
    fi
    # Primary kernel proof: /proc/<self>/ns/pid must exist and differ from the initial PID namespace (4026531836).
    _qore_ci_ns_link=""
    if [ -L "${_qore_ci_proc}/${_qore_ci_self}/ns/pid" ]; then
        _qore_ci_ns_link=$(readlink "${_qore_ci_proc}/${_qore_ci_self}/ns/pid" 2>/dev/null) || _qore_ci_ns_link=""
    elif [ -L "${_qore_ci_proc}/self/ns/pid" ]; then
        _qore_ci_ns_link=$(readlink "${_qore_ci_proc}/self/ns/pid" 2>/dev/null) || _qore_ci_ns_link=""
    fi
    if ! qore_ci_pid_ns_is_private "${_qore_ci_ns_link}"; then
        return 1
    fi
    _qore_ci_pid1_stat=$(cat "${_qore_ci_proc}/1/stat" 2>/dev/null) || return 1
    _qore_ci_pid1_comm=${_qore_ci_pid1_stat#*(}
    _qore_ci_pid1_comm=${_qore_ci_pid1_comm%)*}
    case "${_qore_ci_pid1_comm}" in
        systemd|init|upstart|openrc-init|s6-svscan|runit|launchd)
            return 1
            ;;
    esac
    if [ "${_qore_ci_self}" -eq 1 ]; then
        return 0
    fi
    # PID 1 must be an ancestor of this job shell (passed in $1 as space-separated ancestor PIDs).
    case " $1 " in
        *" 1 "*) return 0 ;;
    esac
    return 1
}

# Lists and kills the processes the job started that are still running.
# - Inside a verifiable private PID namespace (Linux CI container or unshare -p) owned by this job: every process in
#   the namespace other than PID 1, this shell, its ancestors, pre-existing processes, and known helpers belongs to the
#   job and is listed by PID and comm, killed, and fails the job (catching setsid() double-fork orphans without reading
#   /proc/*/environ).
# - When scoped to the job's own tree and session (QORE_CI_JOB_TREE_ONLY=1, or nested under an ancestor job that already
#   set QORE_CI_JOB_MARK): inspects ONLY descendants of this job shell and processes in its own session, so a job script
#   invoked by a test never touches sibling suites running in the same PID namespace.
# - Outside a private PID namespace (Linux host or macOS): inspects ONLY descendants of this job shell and processes
#   in its own session, never touches or prints foreign processes, and logs one fixed "CI-LEFTOVER:" notice line that
#   escaped processes outside the job's tree and session cannot be detected here.
qore_ci_end_job_processes() {
    _qore_ci_mark_at_end=${QORE_CI_JOB_MARK:-}
    unset QORE_CI_JOB_MARK
    _qore_ci_preexisting=${QORE_CI_JOB_PREEXISTING:-}
    unset QORE_CI_JOB_PREEXISTING
    _qore_ci_saved_outer_mark=${_qore_ci_outer_mark:-}
    unset _qore_ci_outer_mark
    _qore_ci_proc=${QORE_CI_PROC:-/proc}
    _qore_ci_self=${QORE_CI_SELF_PID:-$$}
    if [ ! -r "${_qore_ci_proc}/${_qore_ci_self}/stat" ]; then
        # macOS / non-/proc host: inspect only descendants of this shell and its process group; never ps -E or command=.
        if [ "${QORE_CI_JOB_TREE_ONLY:-0}" != 1 ]; then
            echo "CI-LEFTOVER: outside a private PID namespace; checking only job tree and group (escaped processes that left both tree and group cannot be detected here${QORE_CI_ESCAPED_TESTS:+; tests: ${QORE_CI_ESCAPED_TESTS}})"
        fi
        _qore_ci_job_left=$(ps -A -o pid= -o ppid= -o pgid= -o stat= -o comm= 2>/dev/null | awk -v root="${_qore_ci_self}" \
                -v pre="${_qore_ci_preexisting}" '
            BEGIN {
                np = split(pre, plist, " ")
                for (i = 1; i <= np; ++i) {
                    if (plist[i] != "") pre_pid[plist[i]] = 1
                }
            }
            {
                pid = $1; ppid = $2; pgid = $3; st = $4
                $1 = $2 = $3 = $4 = ""
                sub(/^ +/, "")
                parent[pid] = ppid
                group[pid] = pgid
                state[pid] = st
                comm[pid] = $0
            }
            END {
                root_pgid = group[root]
                found[root] = 1
                do {
                    added = 0
                    for (p in parent) {
                        if (!(p in found) && (parent[p] in found)) {
                            found[p] = 1
                            added = 1
                        }
                    }
                } while (added)
                # Exclude self and its ancestors
                cur = root
                for (n = 0; n < 1000 && cur > 1; ++n) {
                    anc[cur] = 1
                    cur = parent[cur]
                }
                anc[1] = 1
                for (p in parent) {
                    if ((p in found) || (root_pgid != "" && group[p] == root_pgid)) {
                        if (!(p in anc) && !(p in pre_pid) && state[p] !~ /^[ZXx]/) {
                            c = comm[p]
                            sub(/^.*\//, "", c)
                            printf "%s %s\n", p, c
                        }
                    }
                }
            }')
        if [ -z "${_qore_ci_job_left}" ]; then
            echo "-- no process the job started is still running --"
            return 0
        fi
        _qore_ci_kill_pids=""
        _qore_ci_lines=""
        while read -r _qore_ci_pid _qore_ci_comm; do
            [ -z "${_qore_ci_pid}" ] && continue
            # Skip the command-substitution subshell, ps, and awk that have already exited
            kill -0 "${_qore_ci_pid}" 2>/dev/null || continue
            _qore_ci_lines="${_qore_ci_lines}  pid ${_qore_ci_pid}: ${_qore_ci_comm}
"
            _qore_ci_kill_pids="${_qore_ci_kill_pids} ${_qore_ci_pid}"
        done <<EOF
${_qore_ci_job_left}
EOF
        if [ -z "${_qore_ci_kill_pids}" ]; then
            echo "-- no process the job started is still running --"
            return 0
        fi
        echo "*** ERROR: processes the job started are still running; they are killed: ***"
        printf '%s' "${_qore_ci_lines}"
        kill -KILL ${_qore_ci_kill_pids} 2>/dev/null || true
        return 1
    fi

    # Linux with /proc: build ancestor chain from _qore_ci_self up to PID 1.
    _qore_ci_job_own="${_qore_ci_self}"
    _qore_ci_pid="${_qore_ci_self}"
    _qore_ci_steps=0
    while [ "${_qore_ci_pid}" -gt 1 ] && [ "${_qore_ci_steps}" -lt 1000 ]; do
        _qore_ci_stat=$(cat "${_qore_ci_proc}/${_qore_ci_pid}/stat" 2>/dev/null) || break
        _qore_ci_rest=${_qore_ci_stat##*) }
        read -r _qore_ci_s _qore_ci_pid _qore_ci_rest <<EOF
${_qore_ci_rest}
EOF
        if [ -z "${_qore_ci_pid}" ]; then
            break
        fi
        _qore_ci_job_own="${_qore_ci_job_own} ${_qore_ci_pid}"
        _qore_ci_steps=$((_qore_ci_steps + 1))
    done

    _qore_ci_tree_only=0
    if [ "${QORE_CI_JOB_TREE_ONLY:-0}" = 1 ]; then
        _qore_ci_tree_only=1
    elif [ "${_qore_ci_self}" -ne 1 ]; then
        _qore_ci_check_mark=${_qore_ci_saved_outer_mark:-${_qore_ci_mark_at_end}}
        case "${_qore_ci_check_mark}" in
            qore-ci-job.[0-9]*)
                _qore_ci_outer_pid=${_qore_ci_check_mark#qore-ci-job.}
                case "${_qore_ci_outer_pid}" in
                    ''|*[!0-9]*) ;;
                    *)
                        if [ "${_qore_ci_outer_pid}" != "${_qore_ci_self}" ]; then
                            case " ${_qore_ci_job_own} " in
                                *" ${_qore_ci_outer_pid} "*) _qore_ci_tree_only=1 ;;
                            esac
                        fi
                        ;;
                esac
                ;;
        esac
    fi

    _qore_ci_own_ns=0
    if qore_ci_in_own_pid_namespace "${_qore_ci_job_own}"; then
        if [ "${_qore_ci_tree_only}" != 1 ]; then
            _qore_ci_own_ns=1
        fi
    elif [ "${QORE_CI_JOB_TREE_ONLY:-0}" != 1 ]; then
        echo "CI-LEFTOVER: outside a private PID namespace; checking only job tree and session (escaped processes that left both tree and session cannot be detected here${QORE_CI_ESCAPED_TESTS:+; tests: ${QORE_CI_ESCAPED_TESTS}})"
    fi

    # Scan /proc/[0-9]*/stat only (never /proc/*/environ, never foreign /proc/*/cmdline).
    _qore_ci_job_left=$(awk -v root="${_qore_ci_self}" -v own="${_qore_ci_job_own}" -v own_ns="${_qore_ci_own_ns}" \
            -v helper_sid="${QORE_CI_STACK_CAPTURE_PID:-}" -v proc="${_qore_ci_proc}" \
            -v pre="${_qore_ci_preexisting}" 'BEGIN {
        n = split(own, list, " ")
        for (i = 1; i <= n; ++i) {
            skip[list[i]] = 1
        }
        skip["1"] = 1
        np = split(pre, plist, " ")
        for (i = 1; i <= np; ++i) {
            if (plist[i] != "") pre_tok[plist[i]] = 1
        }
        for (i = 1; i < ARGC; ++i) {
            f = ARGV[i]
            if ((getline line < f) > 0) {
                last = 0
                while ((j = index(substr(line, last + 1), ")")) > 0) {
                    last += j
                }
                nf = split(substr(line, last + 2), field, " ")
                pid = substr(f, length(proc) + 2)
                sub(/\/stat$/, "", pid)
                state[pid] = field[1]
                parent[pid] = field[2]
                sid[pid] = field[4]
                start[pid] = (nf >= 20 ? field[20] : "")
                if (pid == root) {
                    root_sid = field[4]
                }
            }
            close(f)
        }
        if (own_ns == 1) {
            for (p in parent) {
                if ((p in skip) || (helper_sid != "" && sid[p] == helper_sid)) {
                    continue
                }
                if (start[p] != "" && ((p ":" start[p]) in pre_tok)) {
                    continue
                }
                if (state[p] == "Z" || state[p] == "X" || state[p] == "x") {
                    continue
                }
                printf "%s ", p
            }
        } else {
            found[root] = 1
            do {
                added = 0
                for (p in parent) {
                    if (!(p in found) && (parent[p] in found)) {
                        found[p] = 1
                        added = 1
                    }
                }
            } while (added)
            for (p in parent) {
                if ((p in skip) || (helper_sid != "" && sid[p] == helper_sid)) {
                    continue
                }
                if (start[p] != "" && ((p ":" start[p]) in pre_tok)) {
                    continue
                }
                if (state[p] == "Z" || state[p] == "X" || state[p] == "x") {
                    continue
                }
                if ((p in found) || (root_sid != "" && sid[p] == root_sid)) {
                    printf "%s ", p
                }
            }
        }
        exit
    }' "${_qore_ci_proc}"/[0-9]*/stat 2>/dev/null)

    if [ -n "${_qore_ci_job_left}" ]; then
        _qore_ci_job_left=$(printf '%s\n' ${_qore_ci_job_left} | sort -un | tr '\n' ' ')
    fi
    # a BusyBox timeout watcher is ended without failing the job, and a process that has ended meanwhile is not
    # running (see qore_ci_running_processes())
    _qore_ci_job_rest=""
    _qore_ci_job_lines=""
    _qore_ci_job_states=""
    if [ -n "${_qore_ci_job_left}" ]; then
        _qore_ci_job_states=$(qore_ci_running_processes ${_qore_ci_job_left})
    fi
    while read -r _qore_ci_kind _qore_ci_pid _qore_ci_cmd; do
        case "${_qore_ci_kind}" in
            watcher)
                kill -KILL ${_qore_ci_pid} 2>/dev/null || true
                ;;
            running)
                _qore_ci_job_rest="${_qore_ci_job_rest} ${_qore_ci_pid}"
                _qore_ci_job_lines="${_qore_ci_job_lines}  pid ${_qore_ci_pid}: ${_qore_ci_cmd}
"
                ;;
        esac
    done <<EOF
${_qore_ci_job_states}
EOF
    _qore_ci_job_left=${_qore_ci_job_rest}
    if [ -z "${_qore_ci_job_left}" ]; then
        echo "-- no process the job started is still running --"
        return 0
    fi
    echo "*** ERROR: processes the job started are still running; they are killed: ***"
    printf '%s' "${_qore_ci_job_lines}"
    kill -KILL ${_qore_ci_job_left} 2>/dev/null || true
    return 1
}
