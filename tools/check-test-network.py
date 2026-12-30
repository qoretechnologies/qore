#!/usr/bin/env python3
"""Run Qore tests with only loopback and report external DNS queries and IP connects.

Linux with unprivileged user, network and mount namespaces, util-linux unshare,
mount and setpriv, iproute2, strace, timeout and Python 3.9+. Example from a source tree:
  tools/check-test-network.py --build build-debug examples/test/qlib/Foo/*.qtest

Each test gets a fresh network namespace, HOME, temporary directory and DNS
responder (NXDOMAIN). Only connect calls are traced, never request bodies.
Reports include counts per test by default. Keep --show-targets output private.
This checks normal resolver and socket use in trusted tests. It cannot observe
names resolved internally, unconnected UDP sends or requests via Unix sockets.

Batch-gate options:
  -j, --jobs N        run up to N tests in parallel (default: 1)
  --seccomp-bpf       pass --seccomp-bpf to strace to avoid ptrace stops on non-connect syscalls
  --ci                allow RFC 5737 / RFC 3849 documentation IPs, RFC 2606 *.invalid DNS
                      lookups, and entries listed in tools/check-test-network-exceptions.txt;
                      fail on missing files, malformed lines, or stale exceptions not observed

Exit 0 for clean runs, 1 for findings, stale exceptions or test failures, 2 if checks cannot run.
"""
import argparse
from concurrent.futures import ThreadPoolExecutor
from dataclasses import dataclass
import ipaddress
import json
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]
DEFAULT_EXCEPTIONS = ROOT / "tools" / "check-test-network-exceptions.txt"

DOC_NETWORKS = (
    ipaddress.ip_network("192.0.2.0/24"),       # RFC 5737 TEST-NET-1
    ipaddress.ip_network("198.51.100.0/24"),    # RFC 5737 TEST-NET-2
    ipaddress.ip_network("203.0.113.0/24"),     # RFC 5737 TEST-NET-3
    ipaddress.ip_network("2001:db8::/32"),      # RFC 3849 documentation IPv6
)


@dataclass(frozen=True)
class NetworkException:
    path: str
    kind: str
    pattern: str
    reason: str
    line_no: int


def is_doc_ip(addr) -> bool:
    """Return True if addr (str or ip_address) is in an IETF documentation block (RFC 5737 / RFC 3849)."""
    ip = ipaddress.ip_address(addr) if isinstance(addr, str) else addr
    ip = getattr(ip, "ipv4_mapped", None) or ip
    return any(ip in net for net in DOC_NETWORKS)


def is_invalid_domain(name: str) -> bool:
    """Return True if name is in RFC 2606 .invalid."""
    low = name.rstrip(".").lower()
    return low == "invalid" or low.endswith(".invalid")


def match_exception(kind: str, target: str, pattern: str) -> bool:
    """Match an observed DNS name or IP address against an exception pattern."""
    if kind == "lookup":
        low = target.rstrip(".").lower()
        pat = pattern.rstrip(".").lower()
        if pat.startswith("*."):
            suffix = pat[1:]
            return low.endswith(suffix) and len(low) > len(suffix)
        return low == pat
    if kind == "connect":
        ip = ipaddress.ip_address(target)
        ip = getattr(ip, "ipv4_mapped", None) or ip
        if "/" in pattern:
            return ip in ipaddress.ip_network(pattern, strict=False)
        pat_ip = ipaddress.ip_address(pattern)
        pat_ip = getattr(pat_ip, "ipv4_mapped", None) or pat_ip
        return ip == pat_ip
    return False


def normalize_test_key(test_path: Path, root: Path = ROOT) -> str:
    """Normalize a test path to a repo-relative POSIX string when inside root."""
    resolved = test_path.resolve() if test_path.is_absolute() else (Path.cwd() / test_path).resolve()
    try:
        return resolved.relative_to(root.resolve()).as_posix()
    except ValueError:
        return resolved.as_posix()


def load_exceptions(exceptions_path: Path, root: Path = ROOT) -> tuple[dict[str, list[NetworkException]], list[str]]:
    """Load and validate the exceptions file. Returns (by_test_path, error_messages)."""
    by_path: dict[str, list[NetworkException]] = {}
    errors: list[str] = []
    if not exceptions_path.is_file():
        errors.append(f"exceptions file not found: {exceptions_path}")
        return by_path, errors
    root_resolved = root.resolve()
    for line_no, raw in enumerate(exceptions_path.read_text(encoding="utf-8").splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        parts = raw.rstrip("\r\n").split("\t")
        if len(parts) != 4:
            errors.append(f"{exceptions_path}:{line_no}: expected 4 tab-separated columns (path, kind, pattern, reason)")
            continue
        rel_path, kind, pattern, reason = (p.strip() for p in parts)
        if not rel_path or not pattern or not reason:
            errors.append(f"{exceptions_path}:{line_no}: path, pattern, and reason must be non-empty")
            continue
        if kind not in ("lookup", "connect"):
            errors.append(f"{exceptions_path}:{line_no}: invalid kind {kind!r} (expected 'lookup' or 'connect')")
            continue
        if kind == "connect":
            try:
                if "/" in pattern:
                    ipaddress.ip_network(pattern, strict=False)
                else:
                    ipaddress.ip_address(pattern)
            except ValueError as exc:
                errors.append(f"{exceptions_path}:{line_no}: invalid IP/CIDR pattern {pattern!r}: {exc}")
                continue
        target_file = Path(rel_path) if Path(rel_path).is_absolute() else (root_resolved / rel_path)
        if not target_file.is_file():
            errors.append(f"{exceptions_path}:{line_no}: stale exception: file not found: {rel_path}")
            continue
        key = normalize_test_key(target_file, root_resolved)
        by_path.setdefault(key, []).append(NetworkException(key, kind, pattern, reason, line_no))
    return by_path, errors


def dns(sock, show_targets, ci_mode, lookup_exceptions, matched_exc, matched_lock):
    while True:
        packet, peer = sock.recvfrom(65535)
        pos = 12
        labels = []
        while pos < len(packet) and 0 < packet[pos] <= 63:
            size = packet[pos]
            labels.append(packet[pos + 1:pos + 1 + size])
            pos += size + 1
        if pos + 5 > len(packet) or packet[pos] or not labels:
            continue
        name = b".".join(labels).decode("ascii", "backslashreplace").lower()
        if name != "localhost" and not name.endswith(".localhost"):
            allowed = False
            if ci_mode:
                if is_invalid_domain(name):
                    allowed = True
                else:
                    for idx, pattern in lookup_exceptions:
                        if match_exception("lookup", name, pattern):
                            with matched_lock:
                                matched_exc.add(idx)
                            allowed = True
            if not allowed:
                print("lookup " + ascii(name) if show_targets else "lookup", flush=True)
        sock.sendto(packet[:2] + b"\x81\x83\x00\x01" + bytes(6) + packet[12:pos + 5], peer)


def isolated(command):
    if socket.if_nameindex() != [(1, "lo")]:
        raise RuntimeError("expected loopback alone")
    subprocess.run(["ip", "link", "set", "lo", "up"], check=True)
    home = Path(os.environ["HOME"])
    if Path("/run/nscd").is_dir():
        empty = home / "nscd"
        empty.mkdir()
        subprocess.run(["mount", "--bind", empty, "/run/nscd"], check=True)
    for name, contents in {
        "resolv.conf": "nameserver 127.0.0.1\noptions attempts:1 timeout:1\n",
        "hosts": f"127.0.0.1 localhost {socket.gethostname()}\n::1 localhost\n",
        "nsswitch.conf": "hosts: files dns\npasswd: files\ngroup: files\n",
    }.items():
        path = home / name
        path.write_text(contents)
        subprocess.run(["mount", "--bind", path, "/etc/" + name], check=True)
    sock = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    sock.bind(("127.0.0.1", 53))
    show_targets = os.environ.pop("QNET_SHOW_TARGETS") == "1"
    ci_mode = os.environ.pop("QNET_CI", "0") == "1"
    seccomp_bpf = os.environ.pop("QNET_SECCOMP_BPF", "0") == "1"
    raw_exc = json.loads(os.environ.pop("QNET_EXCEPTIONS", "[]"))
    lookup_exceptions = [(idx, pat) for idx, kind, pat in raw_exc if kind == "lookup"]
    connect_exceptions = [(idx, pat) for idx, kind, pat in raw_exc if kind == "connect"]
    matched_exc: set[int] = set()
    matched_lock = threading.Lock()
    threading.Thread(
        target=dns,
        args=(sock, show_targets, ci_mode, lookup_exceptions, matched_exc, matched_lock),
        daemon=True,
    ).start()
    trace = home / "connect.log"
    strace_cmd = ["strace"]
    if seccomp_bpf:
        strace_cmd.append("--seccomp-bpf")
    strace_cmd += ["-f", "-qq", "-e", "trace=connect", "-o", trace]
    with (home / "test.log").open("w") as log:
        # Drop the privileges used to mount the resolver files before running the test.
        rc = subprocess.call(["setpriv", "--bounding-set=-all", "--inh-caps=-all", "--ambient-caps=-all",
                              "timeout", "-k", "5", "600", *strace_cmd, *command],
                             stdout=log, stderr=subprocess.STDOUT)
    if rc in (125, 126, 127):
        raise RuntimeError("could not launch test under timeout and strace")
    if seccomp_bpf and not trace.exists():
        raise RuntimeError("strace --seccomp-bpf did not produce trace output")
    with trace.open() as stream:
        for line in stream:
            for address in re.findall(r'(?:inet_addr\("|inet_pton\(AF_INET6, ")([0-9a-fA-F.:]+)"', line):
                ip = ipaddress.ip_address(address)
                ip_norm = getattr(ip, "ipv4_mapped", None) or ip
                if not ip_norm.is_loopback:
                    allowed = False
                    if ci_mode:
                        if is_doc_ip(ip_norm):
                            allowed = True
                        else:
                            for idx, pattern in connect_exceptions:
                                if match_exception("connect", address, pattern):
                                    with matched_lock:
                                        matched_exc.add(idx)
                                    allowed = True
                    if not allowed:
                        print("connect " + address if show_targets else "connect")
    with matched_lock:
        for idx in sorted(matched_exc):
            print(f"matched-exception {idx}")
    with (home / "test.log").open(errors="replace") as log:
        for line in log:
            if re.fullmatch(r"Ran [0-9a-z (),]+", line.strip()):
                print(line.strip())
    print("exit", rc)


def run(command, env, *, show_targets, ci_mode=False, seccomp_bpf=False, exceptions=()):
    with tempfile.TemporaryDirectory(prefix="qnet-") as home:
        child_env = dict(
            env,
            HOME=home,
            TMPDIR=home,
            QNET_NAMESPACE="1",
            QNET_SHOW_TARGETS="1" if show_targets else "0",
            QNET_CI="1" if ci_mode else "0",
            QNET_SECCOMP_BPF="1" if seccomp_bpf else "0",
            QNET_EXCEPTIONS=json.dumps([[idx, e.kind, e.pattern] for idx, e in enumerate(exceptions)]),
        )
        result = subprocess.run(["unshare", "--user", "--map-current-user", "--net", "--mount",
                                 "--keep-caps", sys.executable, "-I", __file__, "--inside", *command],
                                env=child_env, text=True, capture_output=True)
        if result.returncode or not result.stdout.splitlines() or result.stderr:
            raise RuntimeError(result.stderr.strip() or "namespace setup failed")
        return result.stdout.splitlines()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--build", required=True, type=Path)
    parser.add_argument("--show-targets", action="store_true",
                        help="include queried names and IP addresses for private diagnosis, never for shared logs")
    parser.add_argument("--build-modules-only", action="store_true",
                        help="exclude system module paths when the host has incompatible external modules")
    parser.add_argument("--mode", choices=["ast", "ir", "jit", "tiered"])
    parser.add_argument("-j", "--jobs", type=int, default=1,
                        help="run up to N tests in parallel (default: 1)")
    parser.add_argument("--seccomp-bpf", action="store_true",
                        help="pass --seccomp-bpf to strace to avoid ptrace stops on non-connect syscalls")
    parser.add_argument("--ci", action="store_true",
                        help="batch-gate mode: allow RFC 5737/3849 IPs, *.invalid lookups, and repo exceptions; "
                             "fail on stale exceptions")
    parser.add_argument("--exceptions", type=Path, default=DEFAULT_EXCEPTIONS,
                        help="exceptions file used with --ci (default: tools/check-test-network-exceptions.txt)")
    parser.add_argument("tests", nargs="+", type=Path)
    args = parser.parse_args()
    if args.jobs < 1:
        raise RuntimeError(f"--jobs must be >= 1, got {args.jobs}")
    build = args.build.resolve()
    if not os.access(build / "qore", os.X_OK):
        raise RuntimeError(f"no executable {build / 'qore'}")
    modules = sorted({p.parent for p in (build / "modules").rglob("*.qmod")})
    env = dict(PATH=f'{build}:/usr/bin:/bin', LC_ALL="C.UTF-8", LD_LIBRARY_PATH=str(build),
               QORE_BINARY=str(build / "qore"), QORE_LIBDIR=str(build),
               QORE_MODULE_DIR=os.pathsep.join(map(str, modules + [ROOT / "qlib", build / "qlib-qmod"])))
    if args.build_modules_only:
        env["QORE_MODULE_DIR_ONLY"] = "1"

    exceptions_by_test: dict[str, list[NetworkException]] = {}
    failed = False
    if args.ci:
        exceptions_by_test, exc_errors = load_exceptions(args.exceptions, ROOT)
        for err in exc_errors:
            print("ERROR:", err, flush=True)
            failed = True

    control = run([sys.executable, "-I", "-c", """
import socket
for host in ('probe.example.invalid', '192.0.2.1'):
    try:
        socket.create_connection((host, 443), 2)
    except OSError:
        continue
    raise SystemExit(1)
"""], env, show_targets=True, ci_mode=False, seccomp_bpf=args.seccomp_bpf)
    if not {"lookup 'probe.example.invalid'", "connect 192.0.2.1", "exit 0"} <= set(control):
        raise RuntimeError("DNS and connect control failed")

    def run_test(test: Path):
        cmd = [build / "qore", "--enable-debug"]
        if args.mode:
            cmd.append("--exec-mode=" + args.mode)
        key = normalize_test_key(test, ROOT)
        test_exceptions = exceptions_by_test.get(key, []) if args.ci else []
        lines = run([*cmd, test], env, show_targets=args.show_targets, ci_mode=args.ci,
                    seccomp_bpf=args.seccomp_bpf, exceptions=test_exceptions)
        return test, test_exceptions, lines

    if args.jobs == 1:
        results = [run_test(t) for t in args.tests]
    else:
        with ThreadPoolExecutor(max_workers=args.jobs) as pool:
            results = list(pool.map(run_test, args.tests))

    for test, test_exceptions, lines in results:
        test_failed = lines[-1] != "exit 0"
        for event in ("lookup", "connect"):
            hits = [line for line in lines if line.partition(" ")[0] == event]
            if hits:
                test_failed = True
                print(test, event, len(hits), flush=True)
                if args.show_targets:
                    for hit in hits:
                        print(test, hit, flush=True)
        if args.ci and test_exceptions:
            matched = {
                int(line.split()[1])
                for line in lines
                if line.startswith("matched-exception ")
            }
            for idx, entry in enumerate(test_exceptions):
                if idx not in matched:
                    test_failed = True
                    print(f"{test} stale-exception {entry.kind} {entry.pattern}", flush=True)
        for line in lines:
            if line.startswith(("Ran ", "exit ")):
                print(test, line, flush=True)
        failed |= test_failed
    return int(failed)


if __name__ == "__main__":
    if sys.argv[1:2] == ["--inside"] and os.environ.get("QNET_NAMESPACE") == "1":
        isolated(sys.argv[2:])
    else:
        try:
            sys.exit(main())
        except (OSError, RuntimeError) as exc:
            print("not possible here:", exc, file=sys.stderr)
            sys.exit(2)
