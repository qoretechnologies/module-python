// Copyright (C) 2026 Qore Technologies, s.r.o.
// SPDX-License-Identifier: MIT

// Exercise the C entry point used by JNI, without a JVM. Run with the check-python-first-use target.
#include <qore/Qore.h>
#include <dlfcn.h>
#include <Python.h>
#include <atomic>
#include <cstdio>
#include <future>
#include <optional>
#include <thread>

using Import = int (*)(ExceptionSink*, QoreProgram*, const char*, const char*);

static int check(Import import_module, QoreProgram* p, bool attached) {
    std::promise<void> ready[2];
    std::atomic<int> errors{0};
    auto worker = [&](int id, const char* module) {
        QoreForeignThreadHelper thread;
        if (!thread) {
            ++errors;
            ready[id].set_value();
            return;
        }
        QoreProgramContextHelper context(p);
        ExceptionSink xsink;
        // A module command can already own parsing. The other caller can be a Python callback
        // through Java with the GIL. Neither may wait for a lock held by the other.
        std::optional<ProgramRuntimeExternalParseContextHelper> parse;
        if (attached && id == 1) {
            parse.emplace(p);
            if (!*parse) {
                ++errors;
                ready[id].set_value();
                return;
            }
        }
        PyGILState_STATE state{};
        PyThreadState* saved = nullptr;
        if (attached && id == 0) {
            state = PyGILState_Ensure();
            saved = PyThreadState_Get();
        }
        ready[id].set_value();
        ready[1 - id].get_future().wait();
        if (import_module(&xsink, p, module, nullptr) || xsink) {
            fprintf(stderr, "import of %s failed\n", module);
            ++errors;
            xsink.handleExceptions();
        }
        if (saved) {
            if (PyThreadState_Get() != saved) {
                ++errors;
            }
            PyGILState_Release(state);
        }
    };
    std::thread a(worker, 0, "math");
    std::thread b(worker, 1, "cmath");
    a.join();
    b.join();
    // each is reported on its own: a missing Program and a missing namespace have different causes (qore#9433)
    auto check_found = [&](bool found, const char* what) {
        if (!found) {
            fprintf(stderr, "missing after concurrent first use (attached=%d): %s\n", attached, what);
            ++errors;
        }
    };
    check_found(p->getExternalData("python"), "Python program");
    check_found(p->findNamespace("Python::math"), "namespace Python::math");
    check_found(p->findNamespace("Python::cmath"), "namespace Python::cmath");
    return errors.load();
}

int main(int argc, char** argv) {
    if (argc != 2) {
        return 2;
    }
    qore_init();
    int rc = 1;
    {
        ExceptionSink xsink;
        QoreProgram* parent = new QoreProgram(PO_NEW_STYLE);
        parent->parse("%requires python\n", "parent", &xsink);
        void* mod = dlopen(argv[1], RTLD_NOW | RTLD_NOLOAD);
        auto fn = mod ? reinterpret_cast<Import>(dlsym(mod, "python_module_import")) : nullptr;
        if (fn && !xsink) {
            // A standalone program starts without even the namespace.
            QoreProgram* fresh = new QoreProgram(PO_NEW_STYLE);
            if (!fresh->findNamespace("Python") && !fresh->getExternalData("python")) {
                rc = check(fn, fresh, false);
            } else {
                fprintf(stderr, "fresh Program unexpectedly contains Python\n");
            }
            fresh->waitForTerminationAndDeref(&xsink);

            QoreProgramContextHelper context(parent);
            for (bool attached : {false, true}) {
                // As with JNI's child Programs, inherit the namespace but not the interpreter.
                QoreProgram* child = new QoreProgram(PO_NEW_STYLE | PO_NO_INHERIT_PROGRAM_DATA);
                child->getRootNS()->addNamespace(parent->findNamespace("Python")->copy());
                if (!child->findNamespace("Python") || child->getExternalData("python")) {
                    fprintf(stderr, "expected the inherited namespace without Python state\n");
                    rc = 1;
                } else {
                    rc |= check(fn, child, attached);
                }
                child->waitForTerminationAndDeref(&xsink);
            }
        } else if (!fn) {
            fprintf(stderr, "cannot resolve python_module_import from %s\n", argv[1]);
        }
        parent->waitForTerminationAndDeref(&xsink);
        if (mod) {
            dlclose(mod);
        }
        if (xsink) {
            xsink.handleExceptions();
            rc = 1;
        }
    }
    qore_cleanup();
    return rc;
}
