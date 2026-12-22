/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QorePythonProgram.cpp defines the QorePythonProgram class */
/*
    QorePythonStackLocationHelper.cpp

    Qore Programming Language

    Copyright 2020 - 2026 Qore Technologies, s.r.o.

    This library is free software; you can redistribute it and/or
    modify it under the terms of the GNU Lesser General Public
    License as published by the Free Software Foundation; either
    version 2.1 of the License, or (at your option) any later version.

    This library is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
    Lesser General Public License for more details.

    You should have received a copy of the GNU Lesser General Public
    License along with this library; if not, write to the Free Software
    Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA  02110-1301  USA
*/

#include "QorePythonStackLocationHelper.h"

#include <string>
#include <vector>
#include "QorePythonProgram.h"

#include <frameobject.h>

std::string QorePythonStackLocationHelper::python_no_call_name = "<python_module_no_runtime_stack_info>";
QoreExternalProgramLocationWrapper QorePythonStackLocationHelper::python_loc_builtin("<python_module_unknown>", -1,
    -1);

thread_local std::vector<QorePythonEntryFrame::Entry> QorePythonEntryFrame::entries;

QorePythonEntryFrame::QorePythonEntryFrame() {
    // returns a borrowed reference; nullptr if no Python code runs on the thread in the interpreter
    PyObject* frame = reinterpret_cast<PyObject*>(PyEval_GetFrame());
    // a memory error leaves the call unrecorded: the Python frames of the calls are then not separated
    try {
        entries.push_back({frame, PyInterpreterState_Get()});
        recorded = true;
    } catch (...) {
    }
}

QorePythonEntryFrame::~QorePythonEntryFrame() {
    if (recorded) {
        assert(!entries.empty());
        entries.pop_back();
    }
}

QorePythonStackLocationHelper::QorePythonStackLocationHelper(QorePythonProgram* py_pgm) : py_pgm(py_pgm) {
}

const std::string& QorePythonStackLocationHelper::getCallName() const {
    if (tid != q_gettid()) {
        return python_no_call_name;
    }
    checkInit();
    return frames.empty() ? python_no_call_name : frames.front()->getCallName();
}

qore_call_t QorePythonStackLocationHelper::getCallType() const {
    if (tid != q_gettid()) {
        return CT_BUILTIN;
    }
    checkInit();
    return CT_USER;
}

const QoreProgramLocation& QorePythonStackLocationHelper::getLocation() const {
    if (tid != q_gettid()) {
        return python_loc_builtin.get();
    }
    checkInit();
    return frames.empty() ? python_loc_builtin.get() : frames.front()->getLocation();
}

const QoreStackLocation* QorePythonStackLocationHelper::getNext() const {
    if (tid != q_gettid()) {
        return stack_next;
    }
    checkInit();
    return frames.empty() ? stack_next : frames.front()->getNext();
}

void QorePythonStackLocationHelper::checkInit() const {
    assert(tid == q_gettid());
    if (init) {
        return;
    }
    // Reading the stack can itself call Python. A reentrant walk sees the fallback, as does a later
    // walk if allocation throws before the complete chain has been published.
    init = true;
    if (python_shutdown) {
        return;
    }
    Frames pending;
    readPythonStack(pending);
    const QoreStackLocation* next = stack_next;
    for (auto i = pending.rbegin(); i != pending.rend(); ++i) {
        (*i)->setNext(next);
        next = i->get();
    }
    frames.swap(pending);
}

namespace {
// A walk may start while reporting an exception. Save the raised exception of the active interpreter
// before calling Python, and discard only errors of the walk when leaving that interpreter.
struct StackWalkExceptionGuard {
#if PY_VERSION_HEX >= 0x030C0000
    PyObject* error = PyErr_GetRaisedException();

    ~StackWalkExceptionGuard() {
        PyErr_SetRaisedException(error);
    }
#else
    PyObject* type;
    PyObject* value;
    PyObject* traceback;

    StackWalkExceptionGuard() {
        PyErr_Fetch(&type, &value, &traceback);
    }

    ~StackWalkExceptionGuard() {
        PyErr_Restore(type, value, traceback);
    }
#endif
};

// A filesystem path decoded with surrogateescape or a synthetic qualified name may contain a
// lone surrogate. Keep the frame and its callers. Other errors still fail the complete walk.
const char* stackFrameText(PyObject* text) {
    const char* value = PyUnicode_Check(text) ? PyUnicode_AsUTF8(text) : nullptr;
    if (!value && PyErr_ExceptionMatches(PyExc_UnicodeEncodeError)) {
        PyErr_Clear();
        return "<unknown>";
    }
    return value;
}
}

void QorePythonStackLocationHelper::readPythonStack(Frames& pending) const {
    QorePythonHelper qph(py_pgm);
    // the context cannot be acquired if the program is deleted by another thread (ex: an exception raised in this
    // thread when the deletion cancels its Qore call): the Python stack cannot be read without it
    if (!qph.isValid() || !qore_python_attached_thread_state()) {
        return;
    }

    StackWalkExceptionGuard saved_error;
    // Resolve callables in the current interpreter. A cached main-interpreter
    // function carries its module dictionary and code objects into other interpreters.
    QorePythonReferenceHolder sys(PyImport_ImportModule("sys"));
    QorePythonReferenceHolder getframe(sys ? PyObject_GetAttrString(*sys, "_getframe") : nullptr);
    if (!getframe) {
        PyErr_Clear();
    }
    // the frames of this call from Qore end at the frame that was current when the call started (exclusive), and begin
    // at the frame that was current when the next call from Qore into this interpreter started, if any (inclusive):
    // the frame that called Qore; the calls are the ones of this interpreter on this thread, whose Python stack is
    // continuous across the calls
    PyInterpreterState* interp = PyInterpreterState_Get();
    const std::vector<QorePythonEntryFrame::Entry>& entries = QorePythonEntryFrame::getEntries();
    PyObject* end_frame = nullptr;
    PyObject* begin_frame = nullptr;
    if (entry_count <= entries.size()) {
        if (entry_count && entries[entry_count - 1].interp == interp) {
            end_frame = entries[entry_count - 1].frame;
        }
        for (size_t i = entry_count; i < entries.size(); ++i) {
            if (entries[i].interp == interp) {
                begin_frame = entries[i].frame;
                break;
            }
        }
    }
    // all frames are read if the frame where the call begins is not found
    bool begin_found = !begin_frame;

    // start with the innermost frame (depth 0)
    int depth = 0;
    while (getframe) {
        QorePythonReferenceHolder frame_obj(PyObject_CallFunction(*getframe, "i", depth));
        if (!frame_obj) {
            // ValueError is the normal end of sys._getframe(). Do not publish a partial stack on failure.
            if (!PyErr_ExceptionMatches(PyExc_ValueError)) {
                pending.clear();
            }
            PyErr_Clear();
            break;
        }

        if (end_frame && *frame_obj == end_frame) {
            break;
        }
        if (!begin_found && *frame_obj == begin_frame) {
            // the frames read so far are the frames of the calls from Qore that started later
            pending.clear();
            begin_found = true;
        }

        if (!PyFrame_Check(*frame_obj)) {
            break;
        }
        PyFrameObject* frame = reinterpret_cast<PyFrameObject*>(*frame_obj);

        // a frame that runs no code object has no location: with Python 3.15, the code of a frame can be None
        // (issue #84: a Python thread that called Qore while its interpreter was interrupted); it is skipped
        QorePythonReferenceHolder code((PyObject*)PyFrame_GetCode(frame));
        if (!code && PyErr_ExceptionMatches(PyExc_MemoryError)) {
            pending.clear();
            PyErr_Clear();
            return;
        }
        if (!code || !PyCode_Check(*code)) {
            PyErr_Clear();
            ++depth;
            continue;
        }
        PyCodeObject* code_obj = reinterpret_cast<PyCodeObject*>(*code);
        int line = PyCode_Addr2Line(code_obj, PyFrame_GetLasti(frame));
        // read from the code object's fields: an attribute lookup can fail, and a failed lookup returned NULL to
        // PyUnicode_AsUTF8()
        const char* filename = stackFrameText(code_obj->co_filename);
        const char* funcname = filename ? stackFrameText(code_obj->co_qualname) : nullptr;
        if (!filename || !funcname) {
            pending.clear();
            PyErr_Clear();
            break;
        }
        // get normalized path
        QorePythonReferenceHolder np_obj(normalizePath(filename));
        filename = np_obj ? QorePythonProgram::getCString(*np_obj) : nullptr;
        if (!filename) {
            pending.clear();
            PyErr_Clear();
            break;
        }

        pending.emplace_back(std::make_unique<Frame>(*this, funcname, filename, line));
        ++depth;
    }
}

PyObject* QorePythonStackLocationHelper::normalizePath(const char* path) {
    // normalize path
    QorePythonReferenceHolder path_obj(PyUnicode_FromString(path));
    return normalizePath(path_obj.release());
}

//! normalizes a POSIX path as posixpath.normpath() does: removes redundant separators and "." components, and
//! resolves ".." components where possible
static std::string qore_python_normpath(const std::string& path) {
    if (path.empty()) {
        return ".";
    }
    // POSIX keeps two initial slashes, and one for one or more than two
    size_t initial = 0;
    while (initial < path.size() && path[initial] == '/') {
        ++initial;
    }
    if (initial > 2) {
        initial = 1;
    }
    std::vector<std::string> comps;
    size_t start = 0;
    while (start <= path.size()) {
        size_t end = path.find('/', start);
        if (end == std::string::npos) {
            end = path.size();
        }
        std::string comp = path.substr(start, end - start);
        if (comp.empty() || comp == ".") {
            // skipped
        } else if (comp != "..") {
            comps.push_back(comp);
        } else if (!comps.empty() && comps.back() != "..") {
            comps.pop_back();
        } else if (!initial) {
            // ".." above the start of a relative path is kept; above the root, it is dropped
            comps.push_back(comp);
        }
        start = end + 1;
    }
    std::string rv(initial, '/');
    for (size_t i = 0; i < comps.size(); ++i) {
        if (i) {
            rv += '/';
        }
        rv += comps[i];
    }
    return rv.empty() ? "." : rv;
}

PyObject* QorePythonStackLocationHelper::normalizePath(PyObject* path_obj) {
    QorePythonReferenceHolder argument(path_obj);
    if (!argument) {
        return nullptr;
    }
    // normalized in C++: calling os.path.normpath(), which is Python code with Python 3.11, would run pending signal
    // handlers, whose exceptions would be lost (ex: KeyboardInterrupt while the stack of a Qore exception is read)
    Py_ssize_t size;
    const char* str = PyUnicode_Check(*argument) ? PyUnicode_AsUTF8AndSize(*argument, &size) : nullptr;
    if (!str) {
        PyErr_Clear();
        return nullptr;
    }
    std::string normalized = qore_python_normpath(std::string(str, size));
    return PyUnicode_FromStringAndSize(normalized.c_str(), normalized.size());
}
