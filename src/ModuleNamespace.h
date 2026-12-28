/* -*- mode: c++; indent-tabs-mode: nil -*- */
/** @file ModuleNamespace.h defines the Python ModuleNamespace class */
/*
    Qore Programming Language

    Copyright 2020 - 2021 Qore Technologies, s.r.o.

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

#ifndef _QORE_PYTHON_MODULENAMESPACE_H
#define _QORE_PYTHON_MODULENAMESPACE_H

#include "QorePythonProgram.h"
#include "QorePythonDeclHandle.h"

#include <memory>

//! returns a new type of the modules of namespaces for the current interpreter (see QorePythonInterpreterTypes)
DLLLOCAL PyObject* ModuleNamespace_CreateType();

DLLLOCAL bool ModuleNamespace_Check(PyObject* obj);

DLLLOCAL PyObject* ModuleNamespace_New(const char* name, const QoreNamespace* ns);

struct ModuleNamespace {
    //! the handle of the namespace, owned by the module; nullptr if the module was not made by ModuleNamespace_New()
    /** The module can be used after the Program of the namespace has been deleted (ex: if another module holds it)
    */
    std::shared_ptr<QorePythonDeclHandle>* handle;
};

#endif
