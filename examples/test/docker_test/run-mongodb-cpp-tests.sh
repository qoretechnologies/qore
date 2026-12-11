#!/bin/sh
# -*- mode: sh -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.
#
# The C++ tests of the mongodb module in a build tree, as the RPM specs' %check runs them:
# qore-mongodb-error-mask-test (the masks of the driver's texts, with the URI corpus, against the libmongoc of the
# build; qoretechnologies/qore#8944), qore-mongodb-bson-array-test and qore-mongodb-bson-encoding-test.
#
#   run-mongodb-cpp-tests.sh --build BUILD_DIR [JOBS]
#       builds the tests, in the job that builds the tree (build.sh, and the CI scripts that build a tree of their
#       own), while its objects are there: build.sh removes the objects from its artifact, so that a build of a target
#       in a test job, on the artifact, would compile libqore again
#   run-mongodb-cpp-tests.sh BUILD_DIR
#       runs the tests that were built, and builds nothing: a suite of test-alpine.sh, test-ubuntu.sh and
#       test-macos.sh; a test that fails, or that the build did not make, is reported on a "FAIL: <test>" line, which
#       ci-suites.sh lists in its summary
#
# Nothing is built or run for a build that did not make the mongodb module (it is built only when libmongoc is
# found).  Nothing is run for a job that runs a subset of the tests (QORE_TEST_DIRS), nor for a shard of a job other
# than the first (CI_NODE_INDEX), so that a job's shards run the tests once.

set -u

tests="qore-mongodb-error-mask-test qore-mongodb-bson-array-test qore-mongodb-bson-encoding-test"

build=0
if [ "${1:-}" = "--build" ]; then
    build=1
    shift
fi
build_dir=$1

if ! ls "${build_dir}"/modules/mongodb/*.qmod > /dev/null 2>&1; then
    echo "-- no mongodb module was built in ${build_dir}: its C++ tests are not built or run --"
    exit 0
fi

if [ "${build}" = "1" ]; then
    jobs=${2:-4}
    # shellcheck disable=SC2086
    if ! cmake --build "${build_dir}" --parallel "${jobs}" --target ${tests}; then
        echo "FAIL: the mongodb module's C++ tests could not be built"
        exit 1
    fi
    exit 0
fi

if [ -n "${QORE_TEST_DIRS:-}" ]; then
    echo "-- a subset of the tests (QORE_TEST_DIRS) is run: the mongodb module's C++ tests are not run --"
    exit 0
fi
if [ -n "${CI_NODE_INDEX:-}" ] && [ "${CI_NODE_INDEX}" != "1" ]; then
    echo "-- shard ${CI_NODE_INDEX}: the mongodb module's C++ tests run in shard 1 --"
    exit 0
fi

rc=0
for t in ${tests}; do
    echo "-- ${t} --"
    if [ ! -x "${build_dir}/modules/mongodb/${t}" ]; then
        echo "FAIL: ${t} was not built (run-mongodb-cpp-tests.sh --build, in the job that builds the tree)"
        rc=1
    elif ! "${build_dir}/modules/mongodb/${t}"; then
        echo "FAIL: ${t}"
        rc=1
    fi
done
exit ${rc}
