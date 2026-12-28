#!/bin/bash
# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

# Tests the module with several Python versions, one after the other: runs test-ubuntu.sh for each version in a copy of
# the source tree, and so with a build directory of its own, with a Python installation prefix and an environment file
# of its own.  All versions are tested also if one fails; the results are printed at the end, and the script fails if
# any version failed.
#
# usage: test-ubuntu-python-versions.sh <version>:<sha256>...
#   version: the CPython release, ex: 3.12.16
#   sha256: the SHA-256 checksum of Python-<version>.tar.xz
#
# environment:
#   PYTHON_VERSION_TIME_LIMIT: the time limit for each version as for timeout(1) (default: 15m); a version that exceeds
#     it fails, and the next one is tested
#   ENV_FILE: the environment file of the image (default: /tmp/env.sh)

if [ $# -eq 0 ]; then
    echo "usage: $0 <version>:<sha256>..." >&2
    exit 2
fi
for arg in "$@"; do
    if ! [[ "$arg" =~ ^[0-9]+\.[0-9]+\.[0-9]+[a-z0-9]*:[0-9a-f]{64}$ ]]; then
        echo "$0: invalid argument '$arg': expected <version>:<sha256>" >&2
        exit 2
    fi
done

SRC_DIR=$(readlink -f "$(dirname "$0")/../..")
IMAGE_ENV_FILE=${ENV_FILE:-/tmp/env.sh}
WORK_DIR=$(mktemp -d) || exit 1
# the tests run as another user
chmod 755 "${WORK_DIR}" || exit 1
trap 'rm -rf "${WORK_DIR}"' EXIT

# prepares the files of a version and tests it; runs in a subshell
test_version() {
    local version=$1 sha256=$2 dir=${WORK_DIR}/python-$1
    cp "${IMAGE_ENV_FILE}" "${dir}-env.sh" && cp -a "${SRC_DIR}" "${dir}" && rm -rf "${dir}/build" && cd "${dir}" \
        || return 1
    unset MODULE_SRC_DIR
    export ENV_FILE=${dir}-env.sh PYTHON_PREFIX=/opt/cpython-${version}
    export PYTHON_SRC_VERSION=${version} PYTHON_SRC_SHA256=${sha256}
    timeout -k 30 "${PYTHON_VERSION_TIME_LIMIT:-15m}" test/docker_test/test-ubuntu.sh
}

RESULTS=()
FAILED=0
for arg in "$@"; do
    version=${arg%%:*}
    echo && echo "== Python ${version}: start =="
    start=${SECONDS}
    (test_version "${version}" "${arg#*:}")
    rc=$?
    case ${rc} in
        0) result=passed ;;
        124|137) result="FAILED (time limit or killed, exit code ${rc})" ;;
        *) result="FAILED (exit code ${rc})" ;;
    esac
    if [ ${rc} -ne 0 ]; then
        FAILED=1
    fi
    RESULTS+=("== Python ${version}: ${result}, $((SECONDS - start)) s ==")
    echo && echo "${RESULTS[-1]}"
    # not needed any more
    rm -rf "${WORK_DIR}/python-${version}"
done

echo && echo "Results:"
printf '%s\n' "${RESULTS[@]}"
exit ${FAILED}
