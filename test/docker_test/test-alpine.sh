#!/bin/bash
# Copyright (C) 2026 Qore Technologies, s.r.o.

set -e
set -x

ENV_FILE=/tmp/env.sh

. ${ENV_FILE}

# setup MODULE_SRC_DIR env var
cwd=`pwd`
if [ -z "${MODULE_SRC_DIR}" ]; then
    if [ -e "$cwd/src/python-module.cpp" ]; then
        MODULE_SRC_DIR=$cwd
    else
        MODULE_SRC_DIR=$WORKDIR/module-python
    fi
fi
echo "export MODULE_SRC_DIR=${MODULE_SRC_DIR}" >> ${ENV_FILE}

echo "export QORE_UID=1000" >> ${ENV_FILE}
echo "export QORE_GID=1000" >> ${ENV_FILE}

. ${ENV_FILE}

export MAKE_JOBS=4

# build module and install
echo && echo "-- building module --"
mkdir -p ${MODULE_SRC_DIR}/build
cd ${MODULE_SRC_DIR}/build
cmake .. -DCMAKE_BUILD_TYPE=debug -DCMAKE_INSTALL_PREFIX=${INSTALL_PREFIX}
make -j${MAKE_JOBS}
make check-python-first-use
make install

# Verify Doxygen input validation (qore#9304)
python3 -I "${MODULE_SRC_DIR}/test/test_check_dox_inputs.py" -v

ln -s python*.qmod qoreloader.so
# issue #4398: test the qoreloader.so module
python3 -c "import qoreloader;from qore.__root__.Qore.Thread import Counter;c = Counter();c.waitForZero()"
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-lifecycle.py
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-threads.py
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-exceptions.py
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-objects.py
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-signals.py
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-fork.py
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-exit.py
PYTHONPATH="$PWD" python3 -B -W error ../test/standalone-loader.py

# add Qore user and group
if ! grep -q "^qore:x:${QORE_GID}" /etc/group; then
    addgroup -g ${QORE_GID} qore
fi
if ! grep -q "^qore:x:${QORE_UID}" /etc/passwd; then
    adduser -u ${QORE_UID} -D -G qore -h /home/qore -s /bin/bash qore
fi

# own everything by the qore user
chown -R qore:qore ${MODULE_SRC_DIR}

# run the tests
export QORE_MODULE_DIR=${MODULE_SRC_DIR}/qlib:${MODULE_SRC_DIR}/build:${QORE_MODULE_DIR}
cd ${MODULE_SRC_DIR}
# the tests must load the modules that this job built, not the copies that the image already has
${MODULE_SRC_DIR}/test/docker_test/check-loaded-modules.sh ${MODULE_SRC_DIR}/build gosu qore:qore
for test in test/*.qtest; do
    gosu qore:qore qore $test -vv
done

# ... and they still do once the tests have run
${MODULE_SRC_DIR}/test/docker_test/check-loaded-modules.sh ${MODULE_SRC_DIR}/build gosu qore:qore
