# Build three cooperating modules

Use Qore 3.0 with QUnit. For the native and mixed steps, install the matching development
headers, qpp and Qore CMake package, a C++20 compiler, CMake and Ninja. Run the commands
in order from this directory in a POSIX shell. Use a fresh shell with no custom module path.

## 1. Parse a time in Qore

[ClockMinutes.qm](user/ClockMinutes.qm) accepts exactly two digits each for hours and minutes.
The end of the day has one special spelling, `24:00`. The [test](user/clock.qtest) puts its own
directory on the module path before requiring ClockMinutes. A consumer needs only the directory
containing the module on its search path.

```sh
qore --enable-debug --exec-mode=ast user/clock.qtest
```

Expect nine assertions. Try allowing `24:01` and check that the invalid-input test catches it.

## 2. Build and install a binary module in a temporary directory

[overlap.qpp](native/overlap.qpp) defines the typed function. [CMake](native/CMakeLists.txt)
runs qpp and compiles the generated wrapper with [module.cpp](native/module.cpp). The descriptor
symbol starts with the exact module name used in `%requires minuteoverlap`. The public namespace
is `MinuteOverlap`. If CMake cannot locate Qore, set `CMAKE_PREFIX_PATH` to the SDK prefix.

```sh
work=$(mktemp -d)
cmake -S native -B "$work/build" -G Ninja -DQORE_MODULE_DIR=lib/qore-modules
cmake --build "$work/build"
DESTDIR="$work/stage" cmake --install "$work/build" --prefix /example
export QORE_MODULE_DIR="$work/stage/example/lib/qore-modules"
qore --enable-debug --exec-mode=ast native/overlap.qtest
```

The relative module directory and staging root keep installation under `$work`. The SDK may
warn about a missing uninstall script. This example has no uninstall target. After the last
step, unset `QORE_MODULE_DIR` and discard the temporary directory.

The [seven assertions](native/overlap.qtest) include adjacent intervals. The end of an interval
is excluded, so sessions ending and starting at the same minute share zero minutes.

## 3. Combine the two APIs

[OfficeOverlap.qm](mixed/OfficeOverlap.qm) limits a visit to 09:00 through 17:00.
Its [test](mixed/office.qtest) supplies the two Qore source directories. The native module
still comes from the staged installation. A visit from 08:45 to 09:15 counts for 15 minutes.
Check all three modules in both execution modes with the same installation.

```sh
for mode in ast ir; do
    for test in user/clock.qtest native/overlap.qtest mixed/office.qtest; do
        qore --enable-debug --exec-mode="$mode" "$test" || break 2
    done
done
```

Expect three successful cases and 21 assertions per mode. If an import fails, check the module
path, the versions in the two dependency declarations and whether qpp and qore come from
the same installation. See the [contributor guide](https://github.com/qoretechnologies/qore/blob/develop/DEVELOPING.md) for production checks.

## Continuous checks

The regular test suite runs these examples in AST and IR with the interpreter under test.
Run `qore --enable-debug ../test/ir/ContributorModules.qtest` from this directory to repeat
the check in a source checkout. The Qore example always runs. The native and mixed case
reports a skip when CMake, the matching SDK or a C++ compiler is unavailable.
