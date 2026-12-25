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
Exit 0 for clean runs, 1 for findings or test failures, 2 if checks cannot run.
"""
import argparse
import ipaddress
import os
from pathlib import Path
import re
import socket
import subprocess
import sys
import tempfile
import threading

ROOT = Path(__file__).resolve().parents[1]


def dns(sock, show_targets):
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
    threading.Thread(target=dns, args=(sock, show_targets), daemon=True).start()
    trace = home / "connect.log"
    with (home / "test.log").open("w") as log:
        # Drop the privileges used to mount the resolver files before running the test.
        rc = subprocess.call(["setpriv", "--bounding-set=-all", "--inh-caps=-all", "--ambient-caps=-all",
                              "timeout", "-k", "5", "600", "strace", "-f", "-qq",
                              "-e", "trace=connect", "-o", trace, *command],
                             stdout=log, stderr=subprocess.STDOUT)
    if rc in (125, 126, 127):
        raise RuntimeError("could not launch test under timeout and strace")
    with trace.open() as stream:
        for line in stream:
            for address in re.findall(r'(?:inet_addr\("|inet_pton\(AF_INET6, ")([0-9a-fA-F.:]+)"', line):
                ip = ipaddress.ip_address(address)
                if not (getattr(ip, "ipv4_mapped", None) or ip).is_loopback:
                    print("connect " + address if show_targets else "connect")
    with (home / "test.log").open(errors="replace") as log:
        for line in log:
            if re.fullmatch(r"Ran [0-9a-z (),]+", line.strip()):
                print(line.strip())
    print("exit", rc)


def run(command, env, *, show_targets):
    with tempfile.TemporaryDirectory(prefix="qnet-") as home:
        result = subprocess.run(["unshare", "--user", "--map-current-user", "--net", "--mount",
                                 "--keep-caps", sys.executable, "-I", __file__, "--inside", *command],
                                env=dict(env, HOME=home, TMPDIR=home, QNET_NAMESPACE="1",
                                         QNET_SHOW_TARGETS="1" if show_targets else "0"),
                                text=True, capture_output=True)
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
    parser.add_argument("tests", nargs="+", type=Path)
    args = parser.parse_args()
    build = args.build.resolve()
    if not os.access(build / "qore", os.X_OK):
        raise RuntimeError(f"no executable {build / 'qore'}")
    modules = sorted({p.parent for p in (build / "modules").rglob("*.qmod")})
    env = dict(PATH=f'{build}:/usr/bin:/bin', LC_ALL="C.UTF-8", LD_LIBRARY_PATH=str(build),
               QORE_BINARY=str(build / "qore"), QORE_LIBDIR=str(build),
               QORE_MODULE_DIR=os.pathsep.join(map(str, modules + [ROOT / "qlib", build / "qlib-qmod"])))
    if args.build_modules_only:
        env["QORE_MODULE_DIR_ONLY"] = "1"
    control = run([sys.executable, "-I", "-c", """
import socket
for host in ('probe.example.invalid', '192.0.2.1'):
    try:
        socket.create_connection((host, 443), 2)
    except OSError:
        continue
    raise SystemExit(1)
"""], env, show_targets=True)
    if not {"lookup 'probe.example.invalid'", "connect 192.0.2.1", "exit 0"} <= set(control):
        raise RuntimeError("DNS and connect control failed")
    failed = False
    for test in args.tests:
        cmd = [build / "qore", "--enable-debug"]
        if args.mode:
            cmd.append("--exec-mode=" + args.mode)
        lines = run([*cmd, test], env, show_targets=args.show_targets)
        failed |= lines[-1] != "exit 0"
        for event in ("lookup", "connect"):
            hits = [line for line in lines if line.partition(" ")[0] == event]
            if hits:
                failed = True
                print(test, event, len(hits), flush=True)
                if args.show_targets:
                    for hit in hits:
                        print(test, hit, flush=True)
        for line in lines:
            if line.startswith(("Ran ", "exit ")):
                print(test, line, flush=True)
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
