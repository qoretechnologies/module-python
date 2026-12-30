/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file QorePythonChildSignals.h the signals of the processes that Python code starts */
/*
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

#ifndef _QORE_PYTHON_QOREPYTHONCHILDSIGNALS_H
#define _QORE_PYTHON_QOREPYTHONCHILDSIGNALS_H

#include "python-module.h"

//! Lets the processes that Python code starts in a Qore process receive signals
/** Qore blocks nearly all signals in its threads and handles them in a thread of its own.  A process inherits the
    blocked signals, so a program that Python started ignored \c SIGTERM, \c SIGINT and others (qore#10415).

    Nothing is changed if Qore does not handle signals (\c qore \c -b, or a Python process that uses Qore).
*/
class QorePythonChildSignals {
public:
    //! registers the handler for the child of fork(); called once per process
    /** The handler cannot be removed: the module must stay loaded (see qore_python_register_fork_protocol())

        @return 0 for OK, otherwise an error number
    */
    DLLLOCAL static int registerForkHandler();

    //! replaces the functions that start processes in the current interpreter; called with the GIL
    /** @return 0 for OK, -1 if a Python exception was raised
    */
    DLLLOCAL static int install();
};

#endif
