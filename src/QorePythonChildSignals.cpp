/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
    QorePythonChildSignals.cpp
    Qore Programming Language python Module

    Copyright (C) 2026 Qore Technologies, s.r.o.

    Permission is hereby granted, free of charge, to any person obtaining a
    copy of this software and associated documentation files (the "Software"),
    to deal in the Software without restriction, including without limitation
    the rights to use, copy, modify, merge, publish, distribute, sublicense,
    and/or sell copies of the Software, and to permit persons to whom the
    Software is furnished to do so, subject to the following conditions:

    The above copyright notice and this permission notice shall be included in
    all copies or substantial portions of the Software.

    THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
    IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
    FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
    AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
    LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
    FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
    DEALINGS IN THE SOFTWARE.

    Note that the Qore library is released under a choice of three open-source
    licenses: MIT (as above), LGPL 2+, or GPL 2+; see README-LICENSE for more
    information.
*/

#include "QorePythonChildSignals.h"

#ifndef _Q_WINDOWS
#include <pthread.h>
#include <signal.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif
#ifdef __linux__
#include <sys/syscall.h>
#endif
#ifdef __APPLE__
#include <crt_externs.h>
#endif

#include <cerrno>
#include <cstring>

#ifndef _Q_WINDOWS
#ifndef __APPLE__
extern char** environ;
#endif

namespace {
//! the way in which the child of a fork() made by this thread gets its signals
enum child_signals_e : unsigned char {
    //! not a fork() of the module's functions: nothing is changed
    CS_KEEP = 0,
    //! no signal is blocked in the child
    CS_NONE_BLOCKED,
    //! only the signals that end multiprocessing's resource tracker stay blocked: it ignores them when it runs
    CS_TRACKER,
};

//! set while the thread runs _posixsubprocess.fork_exec()
thread_local child_signals_e child_signals = CS_KEEP;

//! sets the variable for the time of a call
class ChildSignalsHelper {
public:
    DLLLOCAL explicit ChildSignalsHelper(child_signals_e mode) : old(child_signals) {
        child_signals = mode;
    }

    DLLLOCAL ~ChildSignalsHelper() {
        child_signals = old;
    }

    ChildSignalsHelper(const ChildSignalsHelper&) = delete;
    ChildSignalsHelper& operator=(const ChildSignalsHelper&) = delete;

private:
    const child_signals_e old;
};

//! the handler for the child of fork(); makes only async-signal-safe calls
/** Handled signals get their default action before any signal is unblocked: a handler of the parent would run in the
    child otherwise, and Python's handler would write to the wakeup pipe that the child shares with the parent.  The
    program that is started gets the default actions anyway.
*/
void child_signals_fork_child() {
    child_signals_e mode = child_signals;
    if (mode == CS_KEEP) {
        return;
    }
    child_signals = CS_KEEP;

    struct sigaction dfl;
    memset(&dfl, 0, sizeof dfl);
    dfl.sa_handler = SIG_DFL;
    sigemptyset(&dfl.sa_mask);
    for (int sig = 1; sig < NSIG; ++sig) {
        struct sigaction sa;
        if (!sigaction(sig, nullptr, &sa)
            && ((sa.sa_flags & SA_SIGINFO) || (sa.sa_handler != SIG_DFL && sa.sa_handler != SIG_IGN))) {
            sigaction(sig, &dfl, nullptr);
        }
    }

    sigset_t mask;
    sigemptyset(&mask);
    if (mode == CS_TRACKER) {
        sigaddset(&mask, SIGINT);
        sigaddset(&mask, SIGTERM);
    }
    pthread_sigmask(SIG_SETMASK, &mask, nullptr);
}

//! returns true if Qore handles the signals of the process and blocks them in its threads
bool qore_handles_signals() {
    return q_get_option_value(QORE_OPT_SIGNAL_HANDLING);
}

// the arguments of _posixsubprocess.fork_exec() that decide in CPython whether it can use vfork()
constexpr Py_ssize_t FE_ARGS = 0;
constexpr Py_ssize_t FE_GID = 17;
constexpr Py_ssize_t FE_GROUPS = 18;
constexpr Py_ssize_t FE_UID = 19;
constexpr Py_ssize_t FE_PREEXEC = 21;
// the number of arguments: Python 3.11 to 3.13 have "allow_vfork" at the end
#if PY_VERSION_HEX >= 0x030E0000
constexpr Py_ssize_t FE_COUNT = 22;
#else
constexpr Py_ssize_t FE_COUNT = 23;
#endif

#ifdef __linux__
//! returns the group ID to give to fork_exec() so that it does not use vfork(), or -1
/** The child of vfork() runs no fork handlers, and it shares the memory of the parent.  CPython uses fork() if a group
    is given; the group that the process has already changes nothing in the child.
*/
gid_t get_own_group() {
    gid_t rgid, egid, sgid;
    if (getresgid(&rgid, &egid, &sgid) || rgid != egid || egid != sgid) {
        return static_cast<gid_t>(-1);
    }
    // the call that the child will make is tried in this thread, where it changes nothing: it fails in a user namespace
    // without this group, for example, and the program would not be started then
#ifdef SYS_setregid32
    long rc = syscall(SYS_setregid32, rgid, rgid);
#else
    long rc = syscall(SYS_setregid, rgid, rgid);
#endif
    return rc ? static_cast<gid_t>(-1) : rgid;
}

//! returns the arguments for fork_exec() with the group of the process if CPython would use vfork() without it
/** @return a new reference, or nullptr if a Python exception was raised
*/
PyObject* get_fork_args(PyObject* args) {
    if (PyTuple_GET_SIZE(args) == FE_COUNT && PyTuple_GET_ITEM(args, FE_GID) == Py_None
        && PyTuple_GET_ITEM(args, FE_GROUPS) == Py_None && PyTuple_GET_ITEM(args, FE_UID) == Py_None
        && PyTuple_GET_ITEM(args, FE_PREEXEC) == Py_None) {
        gid_t gid = get_own_group();
        if (gid != static_cast<gid_t>(-1)) {
            QorePythonReferenceHolder rv(PyTuple_New(FE_COUNT));
            if (!rv) {
                return nullptr;
            }
            for (Py_ssize_t i = 0; i < FE_COUNT; ++i) {
                PyObject* arg;
                if (i == FE_GID) {
                    arg = PyLong_FromUnsignedLong(gid);
                    if (!arg) {
                        return nullptr;
                    }
                } else {
                    arg = PyTuple_GET_ITEM(args, i);
                    Py_INCREF(arg);
                }
                PyTuple_SET_ITEM(*rv, i, arg);
            }
            return rv.release();
        }
    }
    Py_INCREF(args);
    return args;
}
#else
PyObject* get_fork_args(PyObject* args) {
    // vfork() is used on Linux only
    Py_INCREF(args);
    return args;
}
#endif

//! returns 1 if multiprocessing's resource tracker is started, 0 if not, -1 if a Python exception was raised
int is_resource_tracker(PyObject* args) {
    if (PyTuple_GET_SIZE(args) <= FE_ARGS) {
        return 0;
    }
    // a list or a tuple of str or bytes objects; the function itself checks it
    PyObject* argv = PyTuple_GET_ITEM(args, FE_ARGS);
    if (!PyList_CheckExact(argv) && !PyTuple_CheckExact(argv)) {
        return 0;
    }
    static constexpr char code[] = "from multiprocessing.resource_tracker import main;";
    for (Py_ssize_t i = 0; i < PySequence_Size(argv); ++i) {
        QorePythonReferenceHolder arg(PySequence_GetItem(argv, i));
        if (!arg) {
            return -1;
        }
        const char* str = nullptr;
        if (PyBytes_Check(*arg)) {
            str = PyBytes_AS_STRING(*arg);
        } else if (PyUnicode_Check(*arg)) {
            str = PyUnicode_AsUTF8(*arg);
            if (!str) {
                // not a string that can be encoded, so not the one of the tracker
                PyErr_Clear();
            }
        }
        if (str && !strncmp(str, code, sizeof code - 1)) {
            return 1;
        }
    }
    return 0;
}

//! keeps the resource tracker from unblocking signals in the calling thread
/** Some versions of Python block SIGINT and SIGTERM while they start the tracker and then unblock them, also if they
    were blocked before; other ones restore the state before.  Qore has them blocked in all of its threads: a signal
    would then end the process instead of being handled by Qore.

    @return 0 for OK, -1 if a Python exception was raised
*/
int keep_tracker_signals_blocked() {
    QorePythonReferenceHolder name(PyUnicode_FromString("multiprocessing.resource_tracker"));
    if (!name) {
        return -1;
    }
    QorePythonReferenceHolder mod(PyImport_GetModule(*name));
    if (!mod) {
        return PyErr_Occurred() ? -1 : 0;
    }
    if (!PyObject_HasAttrString(*mod, "_IGNORED_SIGNALS")) {
        return 0;
    }
    QorePythonReferenceHolder none(PyTuple_New(0));
    return none ? PyObject_SetAttrString(*mod, "_IGNORED_SIGNALS", *none) : -1;
}

//! Replaces _posixsubprocess.fork_exec(), which subprocess and multiprocessing use; @p self is the original function
PyObject* child_signals_fork_exec(PyObject* self, PyObject* args) {
    int tracker = is_resource_tracker(args);
    if (tracker < 0 || (tracker && keep_tracker_signals_blocked())) {
        return nullptr;
    }
    QorePythonReferenceHolder fork_args(get_fork_args(args));
    if (!fork_args) {
        return nullptr;
    }
    ChildSignalsHelper csh(tracker ? CS_TRACKER : CS_NONE_BLOCKED);
    return PyObject_Call(self, *fork_args, nullptr);
}

//! Replaces os.posix_spawn() and os.posix_spawnp(); @p self is the original function
/** The signals to block can be given with "setsigmask"; if they are not, none are blocked
*/
PyObject* child_signals_posix_spawn(PyObject* self, PyObject* args, PyObject* kwargs) {
    QorePythonReferenceHolder kw(kwargs ? PyDict_Copy(kwargs) : PyDict_New());
    if (!kw) {
        return nullptr;
    }
    QorePythonReferenceHolder key(PyUnicode_FromString("setsigmask"));
    if (!key) {
        return nullptr;
    }
    int has_mask = PyDict_Contains(*kw, *key);
    if (has_mask < 0) {
        return nullptr;
    }
    if (!has_mask) {
        QorePythonReferenceHolder none(PyTuple_New(0));
        if (!none || PyDict_SetItem(*kw, *key, *none)) {
            return nullptr;
        }
    }
    return PyObject_Call(self, args, *kw);
}

//! runs a command with the shell as system() does, with no signals blocked in it
/** @return the wait status, or -1 with errno set
*/
int run_system(const char* command) {
    posix_spawnattr_t attr;
    int rc = posix_spawnattr_init(&attr);
    if (rc) {
        errno = rc;
        return -1;
    }
    sigset_t none;
    sigemptyset(&none);
    pid_t pid = -1;
    rc = posix_spawnattr_setsigmask(&attr, &none);
    if (!rc) {
        rc = posix_spawnattr_setflags(&attr, POSIX_SPAWN_SETSIGMASK);
    }
    if (!rc) {
        const char* argv[] = {"sh", "-c", "--", command, nullptr};
#ifdef __APPLE__
        char** env = *_NSGetEnviron();
#else
        char** env = environ;
#endif
        // the command gets a copy of the environment, which must not change while it is copied
        QoreEnvironmentReadLock env_lock;
        rc = posix_spawn(&pid, "/bin/sh", nullptr, &attr, const_cast<char* const*>(argv), env);
    }
    posix_spawnattr_destroy(&attr);
    if (rc) {
        errno = rc;
        return -1;
    }
    int status;
    while (waitpid(pid, &status, 0) == -1) {
        if (errno != EINTR) {
            return -1;
        }
    }
    return status;
}

//! Replaces os.system(): the function of the C library gives the command the blocked signals of the calling thread
PyObject* child_signals_system(PyObject*, PyObject* args, PyObject* kwargs) {
    static const char* keywords[] = {"command", nullptr};
    PyObject* command = nullptr;
    if (!PyArg_ParseTupleAndKeywords(args, kwargs, "O&:system", const_cast<char**>(keywords), PyUnicode_FSConverter,
            &command)) {
        return nullptr;
    }
    QorePythonReferenceHolder command_holder(command);
    if (PySys_Audit("os.system", "(O)", command) < 0) {
        return nullptr;
    }
    int status;
    {
        QorePythonReleaseGilHelper prgh;
        status = run_system(PyBytes_AS_STRING(command));
    }
    return PyLong_FromLong(status);
}

PyMethodDef fork_exec_def = {
    "fork_exec", child_signals_fork_exec, METH_VARARGS,
    "Execute a program in a new process, in which the signals that Qore blocks are not blocked."
};

PyMethodDef posix_spawn_def = {
    "posix_spawn", reinterpret_cast<PyCFunction>(reinterpret_cast<void (*)()>(child_signals_posix_spawn)),
    METH_VARARGS | METH_KEYWORDS,
    "Execute a program in a new process; no signals are blocked in it if \"setsigmask\" is not given."
};

PyMethodDef posix_spawnp_def = {
    "posix_spawnp", reinterpret_cast<PyCFunction>(reinterpret_cast<void (*)()>(child_signals_posix_spawn)),
    METH_VARARGS | METH_KEYWORDS,
    "Execute a program found in PATH in a new process; no signals are blocked in it if \"setsigmask\" is not given."
};

PyMethodDef system_def = {
    "system", reinterpret_cast<PyCFunction>(reinterpret_cast<void (*)()>(child_signals_system)),
    METH_VARARGS | METH_KEYWORDS,
    "Execute the command in a subshell, in which the signals that Qore blocks are not blocked."
};

//! replaces a function of a module if it exists and is not replaced yet
/** @param mod the module
    @param name the name of the function in the module
    @param def the new function, which gets the original one as "self"

    @return 0 for OK, -1 if a Python exception was raised
*/
int replace_function(PyObject* mod, const char* name, PyMethodDef& def) {
    if (!PyObject_HasAttrString(mod, name)) {
        return 0;
    }
    QorePythonReferenceHolder orig(PyObject_GetAttrString(mod, name));
    if (!orig) {
        return -1;
    }
    if (PyCFunction_Check(*orig) && PyCFunction_GetFunction(*orig) == def.ml_meth) {
        return 0;
    }
    QorePythonReferenceHolder func(PyCFunction_New(&def, *orig));
    return func ? PyObject_SetAttrString(mod, name, *func) : -1;
}
}
#endif

int QorePythonChildSignals::registerForkHandler() {
#ifndef _Q_WINDOWS
    return pthread_atfork(nullptr, nullptr, child_signals_fork_child);
#else
    return 0;
#endif
}

int QorePythonChildSignals::install() {
#ifndef _Q_WINDOWS
    if (!qore_handles_signals()) {
        return 0;
    }
    // the functions of the os module are the ones of posix
    for (const char* name : {"posix", "os"}) {
        QorePythonReferenceHolder mod(PyImport_ImportModule(name));
        if (!mod || replace_function(*mod, "posix_spawn", posix_spawn_def)
            || replace_function(*mod, "posix_spawnp", posix_spawnp_def)
            || replace_function(*mod, "system", system_def)) {
            return -1;
        }
    }
    {
        QorePythonReferenceHolder mod(PyImport_ImportModule("_posixsubprocess"));
        if (!mod) {
            if (!PyErr_ExceptionMatches(PyExc_ImportError)) {
                return -1;
            }
            // Python was built without it: subprocess cannot be used
            PyErr_Clear();
            return 0;
        }
        if (replace_function(*mod, "fork_exec", fork_exec_def)) {
            return -1;
        }
    }
    // subprocess has a reference to the function if it was imported before (ex: by sitecustomize)
    QorePythonReferenceHolder name(PyUnicode_FromString("subprocess"));
    if (!name) {
        return -1;
    }
    QorePythonReferenceHolder subprocess(PyImport_GetModule(*name));
    if (!subprocess) {
        return PyErr_Occurred() ? -1 : 0;
    }
    return replace_function(*subprocess, "_fork_exec", fork_exec_def);
#else
    return 0;
#endif
}
