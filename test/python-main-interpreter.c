/* Copyright (C) 2026 Qore Technologies, s.r.o. */

/* Extension modules in one file, as large Python libraries have them:

   - qmi_once: refuses to be loaded a second time in the process (as numpy's _multiarray_umath does)
   - qmi_single: single-phase initialization (as pybind11 and Cython modules have) that imports qmi_once

   - qmi_exit: has an exit handler of the process that needs the GIL (as the static objects of PyTorch do)

   Python 3.13 and later run the initialization of qmi_single in the main interpreter first, also when a
   subinterpreter imports it, so its import of qmi_once fails if the subinterpreter has loaded that before.
*/

#include <Python.h>
#include <stdlib.h>
#include <unistd.h>

static int once_loaded = 0;

static int once_exec(PyObject* m) {
    if (once_loaded) {
        PyErr_SetString(PyExc_ImportError, "cannot load module more than once per process");
        return -1;
    }
    once_loaded = 1;
    return PyModule_AddIntConstant(m, "value", 42);
}

static PyModuleDef_Slot once_slots[] = {
    {Py_mod_exec, (void*)once_exec},
    {0, NULL},
};

static PyModuleDef once_def = {
    PyModuleDef_HEAD_INIT, "qmi_once", NULL, 0, NULL, once_slots, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_qmi_once(void) {
    return PyModuleDef_Init(&once_def);
}

static PyModuleDef single_def = {
    PyModuleDef_HEAD_INIT, "qmi_single", NULL, -1, NULL, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_qmi_single(void) {
    PyObject* once = PyImport_ImportModule("qmi_once");
    PyObject* m;
    if (!once) {
        return NULL;
    }
    m = PyModule_Create(&single_def);
    if (m && PyModule_AddObjectRef(m, "once", once)) {
        Py_CLEAR(m);
    }
    Py_DECREF(once);
    return m;
}

static void exit_handler(void) {
    PyGILState_STATE state = PyGILState_Ensure();
    PyObject* v = PyLong_FromLong(7);
    ssize_t rc = write(STDOUT_FILENO, PyLong_AsLong(v) == 7 ? "exit handler;" : "exit error;", v ? 13 : 11);
    (void)rc;
    Py_XDECREF(v);
    PyGILState_Release(state);
}

static PyModuleDef exit_def = {
    PyModuleDef_HEAD_INIT, "qmi_exit", NULL, -1, NULL, NULL, NULL, NULL, NULL
};

PyMODINIT_FUNC PyInit_qmi_exit(void) {
    if (atexit(exit_handler)) {
        PyErr_SetString(PyExc_RuntimeError, "cannot register the exit handler");
        return NULL;
    }
    return PyModule_Create(&exit_def);
}
