/* -*- mode: c++; indent-tabs-mode: nil -*- */
/*
  QorePythonProgram.h

  Qore Programming Language

  Copyright (C) 2020 - 2026 Qore Technologies, s.r.o.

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

#ifndef _QORE_QOREPYTHONPROGRAM

#define _QORE_QOREPYTHONPROGRAM

#include "python-module.h"

#include "QorePythonClass.h"
#include "QorePythonPrivateData.h"
#include "QorePythonDeclHandle.h"

#include <atomic>
#include <pythonrun.h>

#include <set>
#include <map>
#include <cstdint>
#include <memory>

// forward reference
class QorePythonProgram;
class PythonQoreClass;

#define IF_CLASS (1 << 0)
#define IF_OTHER (1 << 1)
#define IF_ALL   (IF_CLASS | IF_OTHER)
//! do not import module attributes as constants
#define IF_NO_CONSTANTS (1 << 2)

//! no Program ID (see QorePythonProgram::qpgm_id)
#define QORE_PYTHON_NO_PROGRAM_ID (~static_cast<qore_program_id_t>(0))

//! best guess at the ratio of stack size / x = python recursion limit to avoid crashes
constexpr int PYTHON_LARGE_STACK_FACTOR = 10 * 1024;
constexpr int PYTHON_SMALL_STACK_FACTOR = 6 * 1024;
//! the stack bytes reserved for each level of recursion counted by the C recursion counter of Python 3.11 - 3.13
constexpr int PYTHON_C_STACK_FACTOR = 1024;

struct QorePythonThreadStateInfo {
    PyThreadState* state;
    bool owns_state;
};

#ifdef _QORE_HAS_PROGRAM_EXTERNAL_DATA_EX
// the external data of a Program reports the errors of its copy and of its release in an ExceptionSink
// (qoretechnologies/qore#6918)
class QorePythonProgram : public AbstractQoreProgramExternalDataEx {
#else
class QorePythonProgram : public AbstractQoreProgramExternalData {
#endif
public:
    typedef std::set<std::string> strset_t;

    //! Python context using the main interpreter
    DLLLOCAL QorePythonProgram();

    //! Python context using the interpreter of the given attached thread state, which it does not own, with its own
    //! Qore Program: the Python program of a sub-interpreter that imports qoreloader when Python is the host
    DLLLOCAL explicit QorePythonProgram(PyThreadState* python);

    //! Creates the Python program of a Qore Program that loads the module; does not own the QoreProgram reference
    /** @param xsink errors are raised here, and the program is then invalid; if nullptr, they are printed (the API
        that copies the external data of a Program has no ExceptionSink)
        @param use_main if true, the program uses the main interpreter of the process if no other live program has
        claimed it, otherwise it gets a subinterpreter of its own; the caller checks if the Program may use the main
        interpreter (see mayUseMainInterpreter())
    */
    DLLLOCAL QorePythonProgram(QoreProgram* qpgm, QoreNamespace* pyns, ExceptionSink* xsink, bool use_main = false);

    //! New Qore Python context; does not own the QoreProgram reference
    /** @param xsink errors are raised here, and the program is then invalid; if nullptr, they are printed
    */
    DLLLOCAL QorePythonProgram(const QorePythonProgram& old, QoreProgram* qpgm, ExceptionSink* xsink = nullptr)
            : QorePythonProgram(qpgm, qpgm->findNamespace(QORE_PYTHON_NS_NAME), xsink) {
        if (!pyns) {
            pyns = PNS->copy();
            qpgm->getRootNS()->addNamespace(pyns);
        }
    }

    DLLLOCAL QorePythonProgram(const QoreString& source_code, const QoreString& source_label, int start,
        ExceptionSink* xsink);

#ifdef _QORE_HAS_PROGRAM_EXTERNAL_DATA_EX
    using AbstractQoreProgramExternalDataEx::copy;
    using AbstractQoreProgramExternalDataEx::doDeref;

    //! Returns the Python program of a child Program; an error creating it fails the creation of the child
    DLLLOCAL AbstractQoreProgramExternalData* copy(QoreProgram* pgm, ExceptionSink* xsink) const override {
        QorePythonProgram* rv;
        try {
            rv = new QorePythonProgram(*this, pgm, xsink);
        } catch (AbstractException& e) {
            // a C++ exception must not leave the copy
            e.convert(xsink);
            return nullptr;
        }
        if (*xsink) {
            // the invalid program is released at once; its interpreter, if any, is deleted
            rv->doDeref(xsink);
            return nullptr;
        }
        return rv;
    }

    //! Releases the program; errors are raised in \a xsink, and the program is released anyway
    /** Also called for a copy whose creation failed, or for which init() was never called
    */
    DLLLOCAL void doDeref(ExceptionSink* xsink) override {
        printd(5, "QorePythonProgram::doDeref() this: %p\n", this);
        deleteIntern(xsink);
        weakDeref();
    }
#else
    DLLLOCAL virtual AbstractQoreProgramExternalData* copy(QoreProgram* pgm) const {
        return new QorePythonProgram(*this, pgm);
    }

    DLLLOCAL virtual void doDeref() {
        printd(5, "QorePythonProgram::doDeref() this: %p\n", this);
        ExceptionSink xsink;
        deleteIntern(&xsink);
        weakDeref();
        if (xsink) {
            throw QoreXSinkException(xsink);
        }
    }
#endif

    DLLLOCAL void destructor(ExceptionSink* xsink) {
        deleteIntern(xsink);
    }

    //! finishes the deletion of the program that the current thread deferred (see deleteIntern()), if the thread no
    //! longer uses the program; called when a QorePythonHelper of the program is destroyed
    DLLLOCAL void checkPendingDelete();

    DLLLOCAL void py_destructor(ExceptionSink* xsink) {
        needs_deregistration = false;
        deleteIntern(xsink);
    }

    DLLLOCAL QoreValue run(ExceptionSink* xsink) {
        assert(python_code);
        QorePythonHelper qph(this, xsink);
        if (qph.wasInterrupted() || checkValid(xsink)) {
            return QoreValue();
        }
        assert(module_dict);
        QorePythonReferenceHolder return_value(PyEval_EvalCode(*python_code, module_dict, module_dict));

        // check for Python exceptions
        if (checkPythonException(xsink)) {
            return QoreValue();
        }

        return getQoreValue(xsink, return_value);
    }

    //! Evaluates the statement and returns any result
    DLLLOCAL QoreValue eval(ExceptionSink* xsink, const QoreString& source_code, const QoreString& source_label,
            int input, bool encapsulate);

    //! Returns the value of a global variable of the program's module
    DLLLOCAL QoreValue getAttribute(ExceptionSink* xsink, const QoreString& name);

    //! Sets a global variable of the program's module
    DLLLOCAL void setAttribute(ExceptionSink* xsink, const QoreString& name, QoreValue value);

    //! Call the function and return the result
    /** @param kwargs the keyword arguments of the call, if any
    */
    DLLLOCAL QoreValue callFunction(ExceptionSink* xsink, const QoreString& func_name, const QoreListNode* args,
        size_t arg_offset = 0, const QoreHashNode* kwargs = nullptr);

    //! Call a method and return the result
    /** converts the string arguments to UTF-8 and makes the call
    */
    DLLLOCAL QoreValue callMethod(ExceptionSink* xsink, const QoreString& class_name, const QoreString& method_name,
        const QoreListNode* args, size_t arg_offset = 0, const QoreHashNode* kwargs = nullptr);

    //! Call a method and return the result
    /** string args are assumed to be in UTF-8 encoding
    */
    DLLLOCAL QoreValue callMethod(ExceptionSink* xsink, const char* cname, const char* mname,
        const QoreListNode* args, size_t arg_offset = 0, PyObject* first = nullptr,
        const QoreHashNode* kwargs = nullptr);

    //! Call a callable and and return the result
    /** @param kwargs the keyword arguments of the call, if any; the keys are the names of the arguments
    */
    DLLLOCAL QoreValue callInternal(ExceptionSink* xsink, PyObject* callable, const QoreListNode* args,
        size_t arg_offset = 0, PyObject* first = nullptr, const QoreHashNode* kwargs = nullptr);

    //! Call a callable and and return the result, with the Qore program context and the Python context of the
    //! program already set
    DLLLOCAL QoreValue callWithContext(ExceptionSink* xsink, PyObject* callable, const QoreListNode* args,
        size_t arg_offset = 0, PyObject* first = nullptr, const QoreHashNode* kwargs = nullptr);

    //! Call a callable and and return the result as a Python value
    DLLLOCAL PyObject* callPythonInternal(ExceptionSink* xsink, PyObject* callable, const QoreListNode* args,
        size_t arg_offset = 0, PyObject* first = nullptr, PyObject* kwargs = nullptr);

    //! Call a PyFunctionObject and and return the result
    DLLLOCAL QoreValue callFunctionObject(ExceptionSink* xsink, PyObject* func, const QoreListNode* args,
        size_t arg_offset = 0, PyObject* first = nullptr);

    //! Sets the "save object callback" for %Qore objects created in Python code
    DLLLOCAL void setSaveObjectCallback(const ResolvedCallReferenceNode* save_object_callback) {
        //printd(5, "QorePythonProgram::setSaveObjectCallback() this: %p old: %p new: %p\n", this,
        //  *this->save_object_callback, save_object_callback);
        this->save_object_callback = save_object_callback ? save_object_callback->refRefSelf() : nullptr;
    }

    //! Returns the "save object callback" for %Qore objects created in Python code
    DLLLOCAL ResolvedCallReferenceNode* getSaveObjectCallback() const {
        return *save_object_callback;
    }

    //! Checks for a Python exception and creates a Qore exception from it
    DLLLOCAL int checkPythonException(ExceptionSink* xsink);

    //! Clears any Python
    DLLLOCAL void clearPythonException();

    //! Import Python code into the Qore program object
    DLLLOCAL int import(ExceptionSink* xsink, const char* module, const char* symbol = nullptr, int filter = IF_ALL);

    //! Returns the attribute of the given object as a Qore value
    /** must already have the Python thread context set
    */
    DLLLOCAL QoreValue getQoreAttr(PyObject* obj, const char* attr, ExceptionSink* xsink);

    //! Returns a Qore value for the given Python value; does not dereference val
    /** must already have the Python thread context set
    */
    DLLLOCAL QoreValue getQoreValue(ExceptionSink* xsink, PyObject* val);

    //! Returns a Qore value for the given Python value
    /** must already have the Python thread context set
    */
    DLLLOCAL QoreValue getQoreValue(ExceptionSink* xsink, QorePythonReferenceHolder& val);

    //! Returns a Qore list from a Python list
    /** must already have the Python thread context set
    */
    DLLLOCAL QoreListNode* getQoreListFromList(ExceptionSink* xsink, PyObject* val);

    //! Returns a Qore list from the Python tuple of the arguments of a call
    /** must already have the Python thread context set

        The tuple is not added to the conversion path that detects cycles: a cycle through it also goes through one
        of its elements, which are added
    */
    DLLLOCAL QoreListNode* getQoreListFromTuple(ExceptionSink* xsink, PyObject* val, size_t offset = 0,
            bool for_args = false);

    //! Returns a Qore hash from a Python dict
    /** must already have the Python thread context set
    */
    DLLLOCAL QoreHashNode* getQoreHashFromDict(ExceptionSink* xsink, PyObject* val);

    //! Set Python thread context
    /** @param check_interrupt if true, check for interrupt before acquiring the GIL
    */
    DLLLOCAL QorePythonThreadInfo setContext(bool check_interrupt = false) const;

    //! Release Python thread context
    DLLLOCAL void releaseContext(const QorePythonThreadInfo& oldstate) const;

    DLLLOCAL void addObj(PyObject* obj) {
        AutoLocker al(py_thr_lck);
        obj_sink.push_back(obj);
    }

    //! Checks if the program is valid
    DLLLOCAL int checkValid(ExceptionSink* xsink) const {
        // the GIL must be held when this function is called
        if (!valid) {
            xsink->raiseException("PYTHON-INTERPRETER-DELETED",
                "cannot execute Python callable: the Python interpreter has been deleted");
            return -1;
        }
#if PY_VERSION_HEX >= 0x030D0000
        // Python 3.13+: Our tracking (_qore_tss_tstate) should be set by setContext().
        // However, external modules like JNI can acquire/release the GIL without going through
        // our APIs, causing our tracking to be out of sync. In such cases, fall back to
        // PyGILState_Check() and sync our tracking if we actually have the GIL.
        if (!_qore_PyCeval_GetGilLockedStatus()) {
            // Our tracking says we don't have the GIL - check Python's actual state
            if (PyGILState_Check()) {
                // We actually have the GIL - sync our tracking
                PyThreadState* tss_state = PyGILState_GetThisThreadState();
                if (tss_state) {
                    _qore_PyGILState_SetThisThreadState(tss_state);
                    printd(5, "checkValid() synced _qore_tss_tstate to %p from PyGILState_Check\n", tss_state);
                }
            } else {
                // We really don't have the GIL - this is an error
                assert(false && "GIL not held when calling checkValid()");
            }
        }
#else
        assert(PyGILState_Check());
#endif
        return 0;
    }

    //! Returns true if the program is valid (does not require GIL)
    //! Returns the sandbox of the code that created the interpreter, or nullptr if there is none
    DLLLOCAL std::shared_ptr<QoreSandboxCapture> getSandboxCapture() const {
        return sandbox;
    }

    //! Registers the fork handlers of the process-wide locks of this class; returns -1 if there is no memory
    DLLLOCAL static int registerForkHandlers();

    //! Removes the fork handlers registered with registerForkHandlers()
    DLLLOCAL static void unregisterForkHandlers();

    DLLLOCAL bool isValid() const {
        return valid;
    }

    //! Returns whether a Python reference can be used directly in this interpreter.
    DLLLOCAL bool sharesInterpreter(const QorePythonProgram* other) const {
        return other && interpreter && interpreter == other->interpreter;
    }

    //! Returns true if the program has claimed the main interpreter (does not require the GIL)
    DLLLOCAL bool usesMainInterpreter() const {
        return claimed_main;
    }

    //! Returns true if the use of the main interpreter was asked for and the Program is allowed to use it
    /** The use of the main interpreter is asked for with the environment variable \c QORE_PYTHON_MAIN_INTERPRETER.
        It is not allowed if Python hosts the process (the interpreter is the host's), if the Program is restricted
        with \c PO_NO_UNCONTROLLED_APIS or has a sandbox manager, or if a sandbox governs the running code: the state
        of the main interpreter outlives the Program and is used by the next one
    */
    DLLLOCAL static bool mayUseMainInterpreter(QoreProgram* pgm);

    //! Returns true if a program has used the main interpreter in this process
    DLLLOCAL static bool wasMainInterpreterUsed() {
        return main_program_used;
    }

    //! Returns true if the thread state was made for the program that uses the main interpreter
    /** Such a state is deleted with the program, although the interpreter remains; called with the GIL
    */
    DLLLOCAL static bool isMainProgramState(PyThreadState* state);

    //! runs the atexit functions of the main interpreter if a program has used it
    /** Called when the module is deleted, when no Program uses Python any more
    */
    DLLLOCAL static void runMainExitFunctions();

    //! Returns true if the program has claimed the main interpreter and its Program was restricted since then
    /** The Program got a sandbox manager or PO_NO_UNCONTROLLED_APIS after it loaded the module.  Calls to Python from
        such a Program are refused (fail closed): see mayUseMainInterpreter()
    */
    DLLLOCAL bool isMainInterpreterRefused() const;

    //! Checks that the program can make the Python module of a Qore or Java namespace
    /** Code of a deleted Program that had the main interpreter (ex: in a thread that Python created) runs in the context
        of the global program: a module made for that would stay in sys.modules for the program that has the interpreter
        now, or for the next one
        @return 0 for OK, -1 with an ImportError set
    */
    DLLLOCAL int checkImport(const char* name) const;

    //! Returns true if the program is being or has been destroyed (does not require GIL)
    DLLLOCAL bool isDestroyed() const {
        return destroyed;
    }

    //! Returns the Qore program
    DLLLOCAL QoreProgram* getQoreProgram() const {
        return qpgm;
    }

    //! Saves a unique string
    DLLLOCAL const char* saveString(const char* str) {
        std::string sstr = str;
        AutoLocker al(py_thr_lck);
        // the strings in the set are not moved when others are added
        return strset.insert(std::move(sstr)).first->c_str();
    }

    //! Saves Qore objects in thread-local data or using a callback
    DLLLOCAL int saveQoreObjectFromPython(const QoreValue& rv, ExceptionSink& xsink);

    //! Imports the given Qore namespace to Python under the given module path
    DLLLOCAL void importQoreNamespaceToPython(const QoreNamespace& ns, const QoreString& py_mod_path,
            ExceptionSink* xsink);

    //! returns a registered PythonQoreClass for the given Qore class
    DLLLOCAL PythonQoreClass* findCreatePythonClass(const QoreClass& cls, const char* mod_name);

    //! Imports a Qore namespace into a Python module
    DLLLOCAL void importQoreToPython(PyObject* mod, const QoreNamespace& ns, const char* mod_name);

    //! Imports a Qore constant into a Python module
    DLLLOCAL int importQoreConstantToPython(PyObject* mod, const QoreExternalConstant& constant);

    //! imports a Qore function into a Python module
    DLLLOCAL int importQoreFunctionToPython(PyObject* mod, const QoreExternalFunction& func);

    //! Imports a Qore class into a Python module
    DLLLOCAL int importQoreClassToPython(PyObject* mod, const QoreClass& cls, const char* mod_name);

    //! Creates an alias for an existing definition
    DLLLOCAL void aliasDefinition(const QoreString& source_path, const QoreString& target_path);

    //! export a Python class and create a QoreClass for it
    DLLLOCAL void exportClass(ExceptionSink* xsink, QoreString& arg);

    //! export a Python function and create a Qore function for it
    DLLLOCAL void exportFunction(ExceptionSink* xsink, QoreString& arg);

    //! add a path to the Python module search path
    DLLLOCAL void addModulePath(ExceptionSink* xsink, QoreString& arg);

    //! Raise a Python exception from a Qore exception; consumes the Qore exception
    DLLLOCAL void raisePythonException(ExceptionSink& xsink);

    //! Returns a Python list for the given Qore list
    DLLLOCAL PyObject* getPythonList(ExceptionSink* xsink, const QoreListNode* l);

    //! Returns a Python tuple for the given Qore list
    DLLLOCAL PyObject* getPythonTupleValue(ExceptionSink* xsink, const QoreListNode* l, size_t arg_offset = 0,
            PyObject* first = nullptr);

    //! Returns a Python dict for the given Qore hash
    DLLLOCAL PyObject* getPythonDict(ExceptionSink* xsink, const QoreHashNode* h);

    //! Populates the QoreClass based on the Python class
    DLLLOCAL QorePythonClass* setupQorePythonClass(ExceptionSink* xsink, QoreNamespace* ns, PyTypeObject* type,
            QoreClassHolder& holder, strset_t& nsset, int flags = 0);

    //! Adds the methods and members of the dict of the given Python type to the Qore class
    /** @param names the names already added, which are skipped (names defined by subclasses); updated
    */
    //! Returns the Python type of the objects of a Qore class that inherits the Python class given
    /** The type is a generated subclass of the Python class whose methods that the Qore class overrides call the Qore
        methods, so that Python code calling them (ex: self.hook()) calls the Qore overrides; its objects hold their
        Qore object in a slot (see getQoreSubclassObject()).

        @return a borrowed reference to the type, the Python class itself if the Qore class overrides none of its
        methods, or nullptr with a Qore exception in \a xsink
    */
    DLLLOCAL PyObject* getQoreSubclassType(ExceptionSink* xsink, const QoreClass& qcls, PyTypeObject* pycls);

    //! Creates the Python object of a Qore object of a Qore class that inherits a Python class
    /** The Python object is set as the private data of the Qore object for the Qore class of the Python class before
        it is initialized.

        @param type the type returned by getQoreSubclassType()
        @param cid the class ID of the Qore class of the Python class

        @return 0 for OK, -1 for error with a Qore exception in \a xsink
    */
    DLLLOCAL int newQoreSubclassObject(ExceptionSink* xsink, PyTypeObject* type, QoreObject* self,
        qore_classid_t cid, const QoreListNode* args);

    //! Calls the Qore method that overrides a method of a Python class; the function of the generated type
    /** @param name the name of the Qore method
        @param args the arguments of the Python call; the first is the Python object
    */
    DLLLOCAL static PyObject* callQoreOverride(PyObject* name, PyObject* args);

    //! Returns the Python type of a hashdecl: a dict subclass whose objects are hashes of the hashdecl in Qore
    /** @return a borrowed reference to the type, or nullptr with a Qore exception in \a xsink
    */
    DLLLOCAL PyObject* getHashDeclType(ExceptionSink* xsink, const TypedHashDecl* hd);

    //! Imports a Qore enum into a Python module as an enum class (see getEnumType())
    DLLLOCAL int importQoreEnumToPython(PyObject* mod, const QoreEnumDecl& ed);

    //! Returns the Python enum class of a Qore enum (enum.IntEnum, enum.StrEnum or enum.Enum); its members are the
    //! values of the Qore enum in Qore
    /** @return a borrowed reference to the class, or nullptr with a Qore exception in \a xsink
    */
    DLLLOCAL PyObject* getEnumType(ExceptionSink* xsink, const QoreEnumDecl* ed);

    //! __init__() of the Python types of hashdecls: sets the default values and then the arguments as dict.update()
    /** @param capsule holds the hashdecl
        @param args the arguments; the first is the object
    */
    DLLLOCAL static PyObject* hashDeclInit(PyObject* capsule, PyObject* args, PyObject* kwargs);

    //! Adds the class methods of the type and its base classes as static methods bound to the type
    DLLLOCAL void addPythonClassMethods(PyTypeObject* type, QorePythonClass* cls);

    DLLLOCAL void addPythonTypeAttributes(PyTypeObject* type, QorePythonClass* cls, strset_t& names);

    //! Creates ot retrieves a QoreClass for the given Python type
    DLLLOCAL QoreClass* getCreateQorePythonClass(ExceptionSink* xsink, PyTypeObject* type, int flags = 0);

    //! Register a persistent reference while this interpreter's context is held.
    DLLLOCAL void registerPersistentReference(QorePythonManualReferenceHolder* reference);

    //! Release a persistent reference in its owning interpreter's context.
    DLLLOCAL void releasePersistentReference(QorePythonManualReferenceHolder* reference);

    //! Increment the weak ref count
    DLLLOCAL void weakRef() {
        weak_refs.ROreference();
    }

    //! Decrement the weak ref count
    DLLLOCAL void weakDeref() {
        if (weak_refs.ROdereference()) {
            delete this;
        }
    }

    //! Sets the Python recursion limit according to the current default thread stack size
    DLLLOCAL int setRecursionLimit(ExceptionSink* xsink);

    //! Returns the estimated recursion limit based on the current stack pointer in the current thread's stack
    DLLLOCAL static int getRecursionLimit();

    //! Returns a Qore binary from a Python Bytes object
    DLLLOCAL static BinaryNode* getQoreBinaryFromBytes(PyObject* val);

    //! Returns a Qore binary from a Python ByteArray object
    DLLLOCAL static BinaryNode* getQoreBinaryFromByteArray(PyObject* val);

    //! Returns a Qore relative date time value from a Python Delta object
    DLLLOCAL static DateTimeNode* getQoreDateTimeFromDelta(PyObject* val);

    //! Returns a Qore absolute date time value from a Python DateTime object
    /** @param xsink exception sink for error reporting (can be nullptr to ignore timezone errors)
        @param val the Python datetime object
        @return the Qore DateTimeNode or nullptr on error (if xsink is set)
    */
    DLLLOCAL DateTimeNode* getQoreDateTimeFromDateTime(ExceptionSink* xsink, PyObject* val);

    //! Returns a Qore absolute date time value from a Python Date object
    DLLLOCAL static DateTimeNode* getQoreDateTimeFromDate(PyObject* val);

    //! Returns a Qore absolute date time value on 1970-01-01 from a Python Time object
    DLLLOCAL DateTimeNode* getQoreDateTimeFromTime(ExceptionSink* xsink, PyObject* val);

    //! Sets the Qore time zone for the given Python UTC offset (a datetime.timedelta); nullptr is UTC
    /** @return 0 for OK, -1 with a Qore exception (if xsink is set) if the offset has microseconds
    */
    DLLLOCAL static int getQoreOffsetZone(ExceptionSink* xsink, PyObject* offset, const AbstractQoreZoneInfo*& zone);

    //! Returns a Python string for the given Qore string
    DLLLOCAL PyObject* getPythonString(ExceptionSink* xsink, const QoreString* str);

    //! Returns a Python string for the given Qore string
    DLLLOCAL static PyObject* getPythonByteArray(ExceptionSink* xsink, const BinaryNode* b);

    //! Returns a Python delta for the given Qore relative date/time value
    DLLLOCAL static PyObject* getPythonDelta(ExceptionSink* xsink, const DateTime* dt);

    //! Returns a Python string for the given Qore absolute date/time value
    DLLLOCAL static PyObject* getPythonDateTime(ExceptionSink* xsink, const DateTime* dt);

    //! Returns a Python callable object for the given Qore closure / call reference
    /** a call reference of a Python callable of this interpreter is converted to the Python callable itself
    */
    DLLLOCAL PyObject* getPythonCallable(ExceptionSink* xsink, const ResolvedCallReferenceNode* call);

    //! Returns a new reference
    /** if this method returns nullptr, then a Qore exception is guaranteed to have been raised in \a xsink;
        any pending Python exception is converted to a Qore exception, so that callers can rely on \a xsink
        alone to detect conversion failures
    */
    DLLLOCAL PyObject* getPythonValue(QoreValue val, ExceptionSink* xsink);

    //! Returns a new reference; may return nullptr with only a Python exception set
    DLLLOCAL PyObject* getPythonValueIntern(QoreValue val, ExceptionSink* xsink);

    //! Inserts a new class in the map; does nothing if the map has a class for qcls (see findCreatePythonClass())
    DLLLOCAL void insertClass(const QoreClass* qcls, PythonQoreClass* pycls) {
        py_cls_map.insert(py_cls_map_t::value_type(qcls, pycls));
    }

    //! Creates a new module or package
    DLLLOCAL PyObject* newModule(const char* name, const QoreNamespace* ns_pkg = nullptr);

    //! Returns a c string for the given python unicode value
    DLLLOCAL static const char* getCString(PyObject* obj) {
        assert(PyUnicode_Check(obj));
        return PyUnicode_AsUTF8(obj);
    }

    //! Returns the Python program of the class of a method; raises PYTHON-ERROR and returns nullptr if it has none
    DLLLOCAL static QorePythonProgram* getPythonProgramFromMethod(const QoreMethod& meth, ExceptionSink* xsink) {
        const QoreClass* cls = meth.getClass();
        assert(dynamic_cast<const QorePythonClass*>(cls));
        QorePythonProgram* pypgm = static_cast<const QorePythonClass*>(cls)->getPythonProgram();
        if (!pypgm) {
            xsink->raiseException("PYTHON-ERROR", "cannot call %s::%s(): the class has no Python program",
                meth.getClassName(), meth.getName());
        }
        return pypgm;
    }

    //! Returns the Python program for the functions and slots through which Python calls into Qore
    /** The program of the interpreter that runs on the thread, which converts their values, else as
        getProgramContext() if its interpreter is the one that runs on the thread or if no Python code runs on the
        thread; nullptr if getProgramContext() returns it or if the interpreter that runs on the thread has no live
        program (ex: it is being deleted): the values of a call from Python are never converted in another interpreter
        (qore#7547)
    */
    DLLLOCAL static QorePythonProgram* getExecutionContext();

    //! Returns the Qore object of the Python object of a Qore object whose class inherits a Python class
    /** @return the Qore object (no reference is added: the Python object holds a weak reference to it), or nullptr if
        the object is not the Python object of such a Qore object
    */
    DLLLOCAL static QoreObject* getQoreSubclassObject(PyObject* pyobj);

    //! Returns the Python program of the Qore code that runs on the thread, or nullptr if it has none
    /** The program of the interpreter running on the thread (Qore code called from Python) if it belongs to the
        current Program or if no sandbox governs the running code, else as getProgramContext(), so that code that a
        sandbox governs never uses the Python state of another Program (fail closed)
    */
    DLLLOCAL static QorePythonProgram* getContext();

    //! Returns the Python program of the current Program, else that of the caller Program, else the main interpreter's
    /** The Python program of the current Program, else that of the Program of the code that called the running code
        through the call chain (qore_get_caller_program()), else the main interpreter's program, which is shared by the
        whole process and so never returned for code that a sandbox governs: nullptr is returned for such code

        @param sandboxed true if the caller already found that a sandbox governs the running code
    */
    DLLLOCAL static QorePythonProgram* getProgramContext(bool sandboxed);

    //! Returns the program of the interpreter that runs on the thread, or nullptr if there is none
    DLLLOCAL static QorePythonProgram* getThreadContext();

    //! Returns getExecutionContext(), or raises a Python \c RuntimeError and returns nullptr if there is none
    /** For the functions and slots through which Python calls into Qore
    */
    DLLLOCAL static QorePythonProgram* getContextOrRaisePython();

    //! Returns getContext(), or raises a Qore \c PYTHON-ERROR exception and returns nullptr if there is none
    DLLLOCAL static QorePythonProgram* getContextOrRaise(ExceptionSink* xsink);

    //! Checks that the running code may use an imported Python function, constructor or static method
    /** Code that a sandbox governs may use only the imported Python functions and the constructors and static methods
        of the imported Python classes of the Python programs of the Program of the calling code (the Program of the
        location of the current call: in the methods of an imported class, getProgram() is the Program of the class):
        the ones of another Program's Python program, such as the ones that a child Program inherits from its parent,
        would run in that Python program, with its Python state (qore#7529).  Python objects that other code gives to
        the running code are capabilities and are not checked here.

        @param owner the Python program that imported the function or class
        @param what a description of what is used, for the exception (ex: "Python function", "constructor")
        @param class_name the name of the class of the constructor or static method used, nullptr for a function
        @param method_name the name of the static method used, nullptr for a constructor or function
        @param xsink raises \c PYTHON-ERROR if the use is refused

        @return 0 if the use is allowed, -1 if it is refused (an exception is raised)
    */
    DLLLOCAL static int checkSandboxedUse(const QorePythonProgram* owner, const char* what, const char* class_name,
            const char* method_name, ExceptionSink* xsink);

    //! Checks that Python code may use a static method of an imported Python class through the qore package
    /** As checkSandboxedUse(), but the Program of the calling code is the Program of the Python program of the
        calling Python code (@p caller): the Python entry points into Qore set the Program context of the method's
        class before the call (issue #4330), so the location of the call is the class's Program

        @param owner the Python program that imported the class
        @param caller the Python program of the calling Python code
    */
    DLLLOCAL static int checkSandboxedUse(const QorePythonProgram* owner, const QorePythonProgram* caller,
            const char* what, const char* class_name, const char* method_name, ExceptionSink* xsink);

    //! Raises PYTHON-ERROR and returns -1 if a sandbox governs the running code (or if that cannot be determined), else
    //! returns 0; for checkSandboxedUse()
    DLLLOCAL static int raiseIfSandboxed(const char* what, const char* class_name, const char* method_name,
            ExceptionSink* xsink);

    //! returns the number of fork() calls that made this process from the process that loaded the module
    DLLLOCAL static unsigned getForkGeneration() {
        return fork_generation;
    }

    //! Forgets the thread states of the main interpreter that Python deleted in a child of its fork protocol
    /** Python deletes all states of the main interpreter in the child but the one of the forking thread that is
        attached; called with the GIL held by the only thread of the child (see qore_python_at_fork_after_in_child())
    */
    DLLLOCAL static void forgetDeletedThreadStates();

    //! Static initialization
    DLLLOCAL static int staticInit();

    //! Delete thread local data when a thread terminates
    DLLLOCAL static void pythonThreadCleanup(void*);

    //! Does this thread hold the GIL?
    DLLLOCAL static bool haveGil();

    //! Does this thread hold the GIL with the given thread state?
    DLLLOCAL static bool haveGilUnlocked(PyThreadState* tstate);

    //! Returns the program count
    DLLLOCAL static int getProgramCount() {
        AutoLocker al(py_thr_lck);
        return pgm_count;
    }

protected:
    PyInterpreterState* interpreter = nullptr;
    QorePythonReferenceHolder module;
    QorePythonReferenceHolder python_code;
    PyObject* module_dict = nullptr;
    PyObject* builtin_dict = nullptr;
    //! each Python program object must have a corresponding Qore program object for Qore class generation
    QoreProgram* qpgm = nullptr;
    //! the ID of the Program of qpgm, which is kept when qpgm is cleared (see checkSandboxedUse())
    qore_program_id_t qpgm_id = QORE_PYTHON_NO_PROGRAM_ID;
    //! Python namespace ptr
    QoreNamespace* pyns = nullptr;

    // list of objects to dereference when classes are deleted; guarded by py_thr_lck, as the GIL does not serialize the
    // threads in free-threaded builds
    typedef std::vector<PyObject*> obj_sink_t;
    obj_sink_t obj_sink;

    //! the sandbox of the code that created the interpreter
    /** Captured when the interpreter is created for a Qore Program or a PythonProgram object; it governs the threads
        that Python creates in the interpreter when the Program that owns the interpreter has no sandbox of its own
        (see QorePythonQoreEntryHelper).  nullptr for the global interpreter, which serves all Programs
    */
    std::shared_ptr<QoreSandboxCapture> sandbox;

    //! set to true if this object owns the Qore program reference
    bool owns_qore_program_ref = false;
    //! true if the object is valid
    bool valid = true;
    //! needs deregistration
    bool needs_deregistration = false;
    //! has this object been destroyed
    bool destroyed = false;
    //! true if the deletion of the program is deferred until the thread that deletes it no longer uses it (see
    //! deleteIntern()); read by the helpers of other threads
    std::atomic<bool> delete_pending{false};

    //! if we should destroy the interpreter state
    bool owns_interpreter = false;

    //! true if the program has claimed the main interpreter, which it does not own (see main_program)
    bool claimed_main = false;

    //! true once the main interpreter is prepared: the program has a registered thread state in it
    bool main_prepared = false;

    //! true if the constructor could not create or prepare the interpreter; the program is then invalid
    bool init_failed = false;

    //! the \c __main__ module of the main interpreter that the program's module replaces while it uses it
    QorePythonReferenceHolder saved_main_module;

    //! the names of the modules that the program itself added to sys.modules in the main interpreter
    strset_t main_module_names;

    //! the live program that uses the main interpreter for a Qore Program, if any; protected by py_thr_lck
    /** At most one: programs in one interpreter would share all their Python state, including sys.modules with the
        modules made for the Qore namespaces of one of them, and the Python objects of Qore objects.  The global
        program (qore_python_pgm), which is also a program of the main interpreter, is not a claimant
    */
    DLLLOCAL static QorePythonProgram* main_program;

    //! true once a program has claimed the main interpreter: the libraries that it loaded stay loaded there
    DLLLOCAL static std::atomic<bool> main_program_used;

    //! the ID of the last thread state created in the main interpreter before main_program claimed it
    /** A thread that Python created earlier (ex: by the code of a Program that has been deleted) does not belong to
        main_program.  A thread that such an old thread starts later has a newer state and belongs to the program that
        has the interpreter then: Python does not record which thread started another one; protected by py_thr_lck
    */
    DLLLOCAL static uint64_t main_program_first_state;

    //! maps types to classes
    typedef std::map<PyTypeObject*, QorePythonClass*> clmap_t;
    clmap_t clmap;

    //! the Python types of the objects of Qore classes that inherit Python classes: (Qore class ID, Python class) ->
    //! a generated subclass of the Python class, or the Python class if the Qore class overrides no method of it;
    //! holds references (released in deleteIntern()); guarded by qpy_subclass_type_lock
    typedef std::map<std::pair<qore_classid_t, PyTypeObject*>, PyObject*> subclass_type_map_t;
    subclass_type_map_t subclass_type_map;

    //! the Python type of a Qore declaration
    struct decl_type_t {
        //! the type; a reference
        PyObject* type;
        //! the handle of the declaration; an entry whose handle is invalid is replaced, as the declaration was freed
        //! and its address can belong to another declaration
        std::shared_ptr<QorePythonDeclHandle> handle;
    };

    //! the Python types of hashdecls (dict subclasses): hashdecl -> type; holds references (released in
    //! deleteIntern()); guarded by qpy_subclass_type_lock
    typedef std::map<const TypedHashDecl*, decl_type_t> hashdecl_type_map_t;
    hashdecl_type_map_t hashdecl_type_map;

    //! the Python enum classes of Qore enums: enum -> class; holds references (released in deleteIntern()); guarded by
    //! qpy_subclass_type_lock
    typedef std::map<const QoreEnumDecl*, decl_type_t> enum_type_map_t;
    enum_type_map_t enum_type_map;

    //! the Python classes of Qore classes replaced in py_cls_map because the Program of their Qore class was deleted;
    //! released with the classes in py_cls_map
    std::vector<PythonQoreClass*> stale_py_cls_vec;

    //! maps python functions to Qore functions
    typedef std::map<PyObject*, QoreExternalFunction*> flmap_t;
    flmap_t flmap;

    //! ensures modules are only imported once; guarded by py_thr_lck, as obj_sink
    typedef std::set<PyObject*> pyobj_set_t;
    pyobj_set_t mod_set;

    //! Returns true if the import of the module has been started
    DLLLOCAL bool isModuleImported(PyObject* mod) const {
        AutoLocker al(py_thr_lck);
        return mod_set.find(mod) != mod_set.end();
    }

    //! Registers the import of the module; returns false if it has already been started
    DLLLOCAL bool startModuleImport(PyObject* mod) {
        AutoLocker al(py_thr_lck);
        return mod_set.insert(mod).second;
    }

    //! set of unique strings; guarded by py_thr_lck, as obj_sink
    strset_t strset;

    //! mutex for thread state map and counter operations
    static QoreThreadLock py_thr_lck;
    //! mutex for serializing mainThreadState access during GIL acquisition
    //! Lock ordering: main_ts_lck -> GIL (acquire main_ts_lck before GIL)
    //! This is separate from py_thr_lck to avoid deadlocks:
    //! - Constructor: main_ts_lck -> GIL -> py_thr_lck
    //! - setContext/releaseContext: py_thr_lck (brief, then released) -> GIL
    static QoreThreadLock main_ts_lck;
    //! map of TIDs to the thread state
    typedef std::map<int, QorePythonThreadStateInfo> py_tid_map_t;
    //! map of QorePythonProgram objects to thread states for the current thread
    typedef std::map<const QorePythonProgram*, py_tid_map_t> py_thr_map_t;
    DLLLOCAL static py_thr_map_t py_thr_map;
    //! for lookups from TID to thread state
    typedef std::set<PyThreadState*> py_thr_set_t;
    typedef std::map<int, py_thr_set_t> py_global_tid_map_t;
    DLLLOCAL static py_global_tid_map_t py_global_tid_map;

    //! Qore-created states, including states from exited threads; protected by py_thr_lck.
    mutable py_thr_set_t owned_thread_states;
    //! Initial state owns threading._main_thread's completion sentinel.
    PyThreadState* initial_thread_state = nullptr;

    //! number of program objects; writable only in the py_thr_lck lock
    DLLLOCAL static unsigned pgm_count;

    //! the number of fork() calls that made this process and its ancestors from the process that loaded the module
    /** Incremented in the child of each fork() by the fork handler of py_thr_lck (forkChildThreadStates()); only the
        forking thread runs then, and threads created later read it.
    */
    DLLLOCAL static unsigned fork_generation;
    //! the TID of the thread that called fork() in this process; valid if fork_generation is not 0
    DLLLOCAL static int fork_tid;
    //! set in a child of fork() until the thread states recorded for the threads of the parent are removed
    /** Protected by py_thr_lck; see purgeForkedThreadStatesIntern()
    */
    DLLLOCAL static bool fork_purge_pending;

    //! the value of fork_generation when the interpreter was created
    unsigned interp_fork_generation = 0;

    // for local program thread management
    mutable int pgm_thr_cnt = 0;
    //! the threads that use the program: TID -> number of uses (the uses counted in pgm_thr_cnt); in the py_thr_lck
    //! lock
    mutable std::map<int, int> pgm_thr_uses;
    //! the threads whose Qore calls the deletion of the program cancelled (see deleteIntern()); each one clears its
    //! cancellation when it leaves the program; in the py_thr_lck lock
    mutable std::set<int> pgm_cancelled_tids;
    //! true if the deletion of the program cancelled the Qore calls of other threads (see deleteIntern()); in the
    //! py_thr_lck lock
    bool pgm_threads_cancelled = false;
    //! the TID of the thread that deletes the program (see deleteIntern()); in the py_thr_lck lock
    int deleting_tid = 0;
    mutable int pgm_thr_waiting = 0;
    mutable QoreCondition pgm_thr_cond;

    // call reference for saving object references
    mutable ReferenceHolder<ResolvedCallReferenceNode> save_object_callback;

    //! Map of Qore classes to Python classes
    py_cls_map_t py_cls_map;

    //! for weak refs
    QoreReferenceCounter weak_refs;

    //! adds the reason to the description of the ImportError for a library that needs the main interpreter
    /** Only if QORE_PYTHON_MAIN_INTERPRETER is set and another program has the main interpreter.  Takes py_thr_lck
    */
    DLLLOCAL void addImportErrorHint(QoreStringNode& desc) const;

    //! Raises the Qore exception for the Python exception given and for the exceptions chained to it
    /** @param xsink the exception is added to the exceptions in the sink
        @param ex_type the type of the exception
        @param ex_value the normalized exception
        @param traceback the traceback of the exception or Py_None
        @param seen the exceptions already raised, so that a cycle of chained exceptions ends
        @param chained_loc the location of the exception that this one is chained to, if any; the location of an
        exception without a traceback (one that was never raised, ex: a __cause__ set directly)
    */
    DLLLOCAL void raiseQoreException(ExceptionSink& xsink, PyObject* ex_type, PyObject* ex_value,
        PyObject* traceback, pyobj_set_t& seen, const QoreExternalProgramLocationWrapper* chained_loc = nullptr);

    //! Raises a Qore exception raised in Python again with its location, call stack and chained exceptions
    /** @param max_exceptions the maximum number of exceptions of its chain raised

        @return true if the Python exception was raised for a Qore exception, which was raised again in \a xsink,
        false if not
    */
    DLLLOCAL bool raiseOriginalQoreException(ExceptionSink& xsink, PyObject* ex_value, int max_exceptions);

    //! Returns a new qoreloader.QoreException object for the Qore exception given and the exceptions chained to it
    /** @return the exception or nullptr with a Python exception set
    */
    DLLLOCAL PyObject* getPythonQoreException(const QoreHashNode* info, int depth);

    //! Returns a new reference to the Python exception raised in Qore as the argument of the Qore exception
    /** @return the exception, or nullptr if the Qore exception was not raised for a Python exception in the same
        interpreter
    */
    DLLLOCAL PyObject* getOriginalPythonException(ExceptionSink& xsink);

    //! Creates the __main__ module, imports the builtins into Qore and qoreloader into the interpreter
    /** Called with the thread state of the interpreter attached when the program is created

        @return 0 for OK, -1 with a Qore exception in \a xsink
    */
    DLLLOCAL int initModules(ExceptionSink* xsink);

    //! Claims the main interpreter if no other program uses it; does not require the GIL
    /** @return true if the program has the main interpreter now, false if another program uses it
    */
    DLLLOCAL bool claimMainInterpreter();

    //! Prepares the main interpreter, claimed with claimMainInterpreter(), for the program
    /** @return 0 for OK, -1 with a Qore exception in \a xsink
    */
    DLLLOCAL int initMainInterpreter(ExceptionSink* xsink);

    //! Removes what belongs to the program from the main interpreter; called with the program's context
    DLLLOCAL void cleanMainInterpreter();

    //! Gives up the main interpreter
    DLLLOCAL void unclaimMainInterpreter();

    //! Deletes the idle thread states of the program and gives up the main interpreter
    DLLLOCAL void releaseMainInterpreter();

    DLLLOCAL int importQoreNamespaceToPython(PyObject* mod, const QoreNamespace& ns);

    DLLLOCAL QoreNamespace* getNamespaceForObject(PyObject* type);

    //! Resolves a Python class's defining module, falling back to the import context when unavailable
    /** @return the namespace, or nullptr with an exception in xsink
    */
    DLLLOCAL QoreNamespace* getNamespaceForClass(ExceptionSink* xsink, PyTypeObject* type,
        const QoreString& relative_path);

    //! returns the Qore class of a Python type, creating it if necessary
    /** @param uses the uses of the Qore classes of the Python types made for Qore classes that are returned or used as
        base classes; held by the caller until it has used the class
    */
    DLLLOCAL QoreClass* getCreateQorePythonClassIntern(ExceptionSink* xsink, PyTypeObject* type, strset_t& nsset,
            QorePythonDeclUseList& uses, const char* cls_name = nullptr, int flags = 0);

    DLLLOCAL QorePythonClass* addClassToNamespaceIntern(ExceptionSink* xsink, QoreNamespace* ns, PyTypeObject* type,
            const char* cname, clmap_t::iterator i, strset_t& nsset, int flags = 0);

    //! Call a method and and return the result
    DLLLOCAL QoreValue callCFunctionMethod(ExceptionSink* xsink, PyObject* func, const QoreListNode* args,
            size_t arg_offset = 0);

    //! Call a wrapper descriptor method and return the result
    DLLLOCAL QoreValue callWrapperDescriptorMethod(ExceptionSink* xsink, PyObject* self, PyObject* obj,
            const QoreListNode* args, size_t arg_offset = 0);
    //! Call a method descriptor method and return the result
    DLLLOCAL QoreValue callMethodDescriptorMethod(ExceptionSink* xsink, PyObject* self, PyObject* obj,
            const QoreListNode* args, size_t arg_offset = 0);
    //! Call a classmethod descriptor method and return the result
    DLLLOCAL QoreValue callClassMethodDescriptorMethod(ExceptionSink* xsink, PyObject* self, PyObject* obj,
            const QoreListNode* args, size_t arg_offset = 0);

    //! Retrieve and import the given symbol
    DLLLOCAL int checkImportSymbol(ExceptionSink* xsink, const char* module, PyObject* mod, bool is_package,
            const char* symbol, int filter, bool ignore_missing);

    //! Imports a submodule that the package lists in __all__, if the package does not have it yet
    /** As in Python's "from package import *", but a name that cannot be imported is left out

        @return 0 for OK, also if the name cannot be imported, -1 if the import must end
    */
    DLLLOCAL int importListedSubmodule(ExceptionSink* xsink, PyObject* package, const char* symbol);

    //! Import the given symbol into the Qore program object
    /** @param named true if the import names the symbol; false if all symbols of a module are imported: a value that
        has no Qore equivalent is then left out instead of failing the import
    */
    DLLLOCAL int importSymbol(ExceptionSink* xsink, PyObject* value, const char* module, const char* symbol,
            int filter, bool named);

    //! Imports the given module
    /** @param named true if the import names the module; false if it is imported with the package that contains it: a
        module whose symbols cannot be listed is then left out instead of failing the import
    */
    DLLLOCAL int importModule(ExceptionSink* xsink, PyObject* mod, const char* module, int filter,
            bool named = true);

    //! Saves the module in sys.modules
    DLLLOCAL int saveModule(const char* name, PyObject* mod);

    //! Creates a new package module with an empty __path__ (its submodules are not found in the file system)
    DLLLOCAL PyObject* newPackageModule(const char* name);

    DLLLOCAL int findCreateQoreFunction(PyObject* value, const char* symbol, q_external_func_t func);

    //! Returns a Qore value for the given Python value; does not dereference val
    DLLLOCAL QoreValue getQoreValue(ExceptionSink* xsink, PyObject* val, pyobj_set_t& rset);
    //! Returns a Qore value for the given Python value
    DLLLOCAL QoreValue getQoreValue(ExceptionSink* xsink, QorePythonReferenceHolder& val, pyobj_set_t& rset);
    //! Returns a Python int (integral values) or decimal.Decimal for the given Qore number
    DLLLOCAL PyObject* getPythonNumber(ExceptionSink* xsink, const QoreNumberNode* n);
    //! Returns a Qore number for the given decimal.Decimal
    DLLLOCAL QoreNumberNode* getQoreNumberFromDecimal(ExceptionSink* xsink, PyObject* val);
    //! Returns a Qore integer, or a number outside the int64 range, for the given Python int
    DLLLOCAL QoreValue getQoreIntegerFromLong(ExceptionSink* xsink, PyObject* val);
    //! Returns a Qore hash from a Python dict
    DLLLOCAL QoreHashNode* getQoreHashFromDict(ExceptionSink* xsink, PyObject* val, pyobj_set_t& rset);
    //! Returns a Qore hash of the fields of a Python named tuple
    DLLLOCAL QoreHashNode* getQoreHashFromNamedTuple(ExceptionSink* xsink, PyObject* val, PyObject* fields,
            pyobj_set_t& rset);
    //! Returns a Qore list of the elements of a Python iterable (ex: a set)
    DLLLOCAL QoreListNode* getQoreListFromIterable(ExceptionSink* xsink, PyObject* val, pyobj_set_t& rset);
    //! Returns a Qore list from a Python list
    DLLLOCAL QoreListNode* getQoreListFromList(ExceptionSink* xsink, PyObject* val, pyobj_set_t& rset);
    //! Returns a Qore list from a Python tuple
    DLLLOCAL QoreListNode* getQoreListFromTuple(ExceptionSink* xsink, PyObject* val, pyobj_set_t& rset,
            size_t offset = 0, bool for_args = false);
    //! Returns a Qore list from the elements of a Python tuple
    DLLLOCAL QoreListNode* getQoreListFromTupleElements(ExceptionSink* xsink, PyObject* val, pyobj_set_t& rset,
            size_t offset, bool for_args);
    //! Returns a Qore call reference from a Python function
    DLLLOCAL ResolvedCallReferenceNode* getQoreCallRefFromFunc(ExceptionSink* xsink, PyObject* val);
    //! Returns a Qore call reference from a Python method
    DLLLOCAL ResolvedCallReferenceNode* getQoreCallRefFromMethod(ExceptionSink* xsink, PyObject* val);

    //! Sets and replaces the global dictionoary
    DLLLOCAL int setGlobalDictionary(PyObject* mod);

    //! Waits for all threads to complete; must be called in the py_thr_lck lock
    DLLLOCAL void waitForThreadsIntern();

    DLLLOCAL static void execPythonConstructor(const QoreMethod& meth, PyObject* pycls, QoreObject* self,
            const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);
    DLLLOCAL static void execPythonDestructor(const QorePythonClass& thisclass, PyObject* pycls, QoreObject* self,
            QorePythonPrivateData* pd, ExceptionSink* xsink);
    //! the copy method of the Qore classes of Python types: the copy gets a copy of the Python object (see
    //! copyPythonObject())
    DLLLOCAL static void execPythonCopy(const QoreClass& thisclass, PyObject* pycls, QoreObject* self,
            QoreObject* old, QorePythonPrivateData* pd, RuntimeConfig& rc, ExceptionSink* xsink);

    //! returns a copy of the Python object of a Qore object for its copy (self), as copy.copy() makes; nullptr with
    //! a Qore exception on error
    DLLLOCAL PyObject* copyPythonObject(ExceptionSink* xsink, PyObject* pyobj, QoreObject* self);

    //! sets the Qore object of an object of the Python type generated for a Qore class that inherits a Python class
    DLLLOCAL int setQoreSubclassObject(ExceptionSink* xsink, PyObject* pyobj, QoreObject* self);

    DLLLOCAL static QoreValue execPythonStaticMethod(const QoreMethod& meth, PyObject* m, const QoreListNode* args,
            q_rt_flags_t rtflags, ExceptionSink* xsink);
    //! AbstractIterator::next() of the Qore classes of Python iterators: gets the next item of the iterator
    DLLLOCAL static QoreValue execPythonIteratorNext(const QoreMethod& meth, const void* m, QoreObject* self,
        QorePythonPrivateData* pd, const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);

    //! AbstractIterator::getValue() of the Qore classes of Python iterators: returns the current item
    DLLLOCAL static QoreValue execPythonIteratorGetValue(const QoreMethod& meth, const void* m, QoreObject* self,
        QorePythonPrivateData* pd, const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);

    //! AbstractIterator::valid() of the Qore classes of Python iterators: returns true if there is a current item
    DLLLOCAL static QoreValue execPythonIteratorValid(const QoreMethod& meth, const void* m, QoreObject* self,
        QorePythonPrivateData* pd, const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);

    DLLLOCAL static QoreValue execPythonNormalMethod(const QoreMethod& meth, PyObject* m, QoreObject* self,
            QorePythonPrivateData* pd, const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);

    DLLLOCAL static QoreValue execPythonNormalWrapperDescriptorMethod(const QoreMethod& meth, PyObject* m,
            QoreObject* self, QorePythonPrivateData* pd, const QoreListNode* args, q_rt_flags_t rtflags,
            ExceptionSink* xsink);
    DLLLOCAL static QoreValue execPythonNormalMethodDescriptorMethod(const QoreMethod& meth, PyObject* m,
            QoreObject* self, QorePythonPrivateData* pd, const QoreListNode* args, q_rt_flags_t rtflags,
            ExceptionSink* xsink);
    DLLLOCAL static QoreValue execPythonNormalClassMethodDescriptorMethod(const QoreMethod& meth, PyObject* m,
            QoreObject* self, QorePythonPrivateData* pd, const QoreListNode* args, q_rt_flags_t rtflags,
            ExceptionSink* xsink);

    DLLLOCAL static QoreValue execPythonStaticCFunctionMethod(const QoreMethod& meth, PyObject* func,
            const QoreListNode* args, q_rt_flags_t rtflags, ExceptionSink* xsink);

    //! The Python functions of Qore function variants
    /** A Qore function variant can outlive the Python program that created it (a child Program that does not inherit
        the Program data of its parent inherits its functions), and Qore function variants have no destructor for
        their data, so a variant holds only the ID of its function (never reused) in the table of the functions of
        the live Python programs (FunctionTable).  A call looks the ID up and holds a weak reference to the owning
        Python program while it calls the function in that program; the owner removes its functions from the table
        when it is deleted, after which a call raises PYTHON-INTERPRETER-DELETED.
    */
    class FunctionTable;

    //! adds a function owned by this program to the table and returns its ID; the program references the function
    /** @return the ID of the function, or 0 if it cannot be added: the program is being deleted and has removed its
        functions (removeFunctions()), or no more IDs can be stored in the data of a Qore function variant
    */
    DLLLOCAL uint64_t addFunction(PyObject* func);

    //! removes the functions of this program from the table; called when the program is deleted
    DLLLOCAL void removeFunctions();

    //! the IDs of the functions that this program owns in the table; guarded by the lock of the table
    std::vector<uint64_t> function_ids;
    //! set when the program has removed its functions from the table; no function is added afterwards; guarded by
    //! the lock of the table
    bool functions_removed = false;

public:
    //! registers the fork handlers of the lock of the function table; returns -1 on error
    DLLLOCAL static int registerFunctionTableForkHandler();

    //! removes the fork handlers registered with registerFunctionTableForkHandler()
    DLLLOCAL static void unregisterFunctionTableForkHandler();

protected:
    DLLLOCAL static QoreValue execPythonCFunction(const void* id, const QoreListNode* args, q_rt_flags_t rtflags,
            ExceptionSink* xsink);
    DLLLOCAL static QoreValue execPythonFunction(const void* id, const QoreListNode* args, q_rt_flags_t rtflags,
            ExceptionSink* xsink);

    //! Python integration
    DLLLOCAL static PyObject* callQoreFunction(PyObject* self, PyObject* args);

    DLLLOCAL virtual ~QorePythonProgram() {
        //printd(5, "QorePythonProgram::~QorePythonProgram() this: %p\n", this);
        assert(!qpgm);
        // the functions are removed when the program is deleted (deleteIntern()), and none is added afterwards
        assert(function_ids.empty());
    }

    // Protected by py_thr_lck; Python reference operations also require the owning context.
    std::set<QorePythonManualReferenceHolder*> persistent_references;
    //! the objects of persistent references released by other threads while the program is deleted
    /** A thread that releases a persistent reference while another thread deletes the program cannot enter the
        interpreter (see cancelThreads()); it moves the object here, and the deleting thread releases it in the
        interpreter (releaseOrphanedReferences()).  Protected by py_thr_lck
    */
    std::vector<PyObject*> orphaned_references;
    //! set by the deleting thread when it has released every persistent reference for the last time, right before it
    //! invalidates the program; protected by py_thr_lck
    /** From then on, no object can be orphaned or registered: the registry is empty, no other Python code runs in the
        interpreter, and a reference can only be registered while the program is valid, so a holder that is released
        later has no object
    */
    bool persistent_references_cleared = false;
    DLLLOCAL void clearPersistentReferences();
    //! releases the persistent references and the orphaned objects in the interpreter, until none is left
    /** Called by the deleting thread in the interpreter, after the threads have left it and before the interpreter is
        ended: once before the program's own objects are released, and a final time after them (the releases can run
        Python finalizers), right before the program is invalidated

        @param final true for the final call, which sets persistent_references_cleared
    */
    DLLLOCAL void releaseOrphanedReferences(bool final);

    DLLLOCAL void deleteIntern(ExceptionSink* xsink);

    //! returns true if the current thread uses the program (a QorePythonHelper of the program exists in the thread)
    DLLLOCAL bool isUsedByCurrentThread() const;

    //! cancels the Qore calls of the other threads that use the program; called when the program is deleted
    DLLLOCAL void cancelThreads();

    //! the child handler of py_thr_lck (see QoreForkHandler.h): the child runs only the thread that called fork()
    /** Initializes the lock again; the uses of each interpreter are counted again with the helpers of the forking
        thread, which is the only thread left, and the thread states recorded for the other threads of the parent are
        removed on the next use of the maps (purgeForkedThreadStatesIntern()): removing them here would free memory in
        a fork handler.

        @param arg the lock (py_thr_lck)
    */
    DLLLOCAL static void forkChildThreadStates(void* arg);

    //! removes the thread states recorded for the threads of the parent in a child of fork(); py_thr_lck must be held
    DLLLOCAL static void checkForkIntern() {
        if (fork_purge_pending) {
            purgeForkedThreadStatesIntern();
        }
    }

    //! removes the thread states recorded for the threads of the parent; py_thr_lck must be held
    /** Their TIDs can be used by new threads of the child, which must not use them; the states themselves stay in
        owned_thread_states and are deleted with the interpreter.
    */
    DLLLOCAL static void purgeForkedThreadStatesIntern();

    //! returns true if a thread state other than the given one exists in its interpreter
    DLLLOCAL static bool hasOtherThreadStates(PyThreadState* finalizing);

#if !defined(Py_GIL_DISABLED) && PY_VERSION_HEX < 0x030C0000
    //! replaces os.fork() and os.forkpty() in the current subinterpreter with functions that raise RuntimeError
    /** Python 3.12 and later create the subinterpreter with fork() disallowed instead.

        @return 0 for OK, -1 if a Python exception was raised
    */
    DLLLOCAL static int disallowFork();
#endif

#if PY_VERSION_HEX < 0x030D0000
    //! prepares threading._shutdown() to run callbacks and join workers even if the thread that imported threading ended
    /** Call with the GIL held immediately before Py_EndInterpreter().  Returns false if shutdown cannot be prepared.
    */
    DLLLOCAL static bool prepareThreadingShutdown();
#endif

#if !defined(Py_GIL_DISABLED) && PY_VERSION_HEX < 0x030E0000
    //! returns true if another thread would still have a state in the interpreter after Py_EndInterpreter() has
    //! waited for the threads it waits for, so that it would abort the process
    /** @param finalizing the current thread state, with which the interpreter would be finalized
    */
    DLLLOCAL static bool hasThreadsNotJoinedAtEnd(PyThreadState* finalizing);

    //! calls the callbacks that modules registered with threading for the end of the interpreter, the last one first
    /** Call with the GIL held and no Python exception pending when the interpreter ends.  concurrent.futures shuts its
        pools down with them; Python calls them from threading._shutdown(), which is not called for an interpreter
        that is left in memory.  An exception of a callback is written as an unraisable exception.
    */
    DLLLOCAL static void runThreadingExitCallbacks();
#endif

    //! warns of the threads that Py_EndInterpreter() will wait for, if any
    /** Py_EndInterpreter() waits for the threads of the threading module that are not daemon threads to end, as
        Python does when the process exits; a thread that never ends (ex: one blocked waiting for work) makes the
        deletion of the program wait forever.  Before the interpreter is finalized, each alive non-daemon thread
        other than the threading main thread and the finalizing thread is named (its name, identifier and the
        qualified name of its target) in a RuntimeWarning, which Python writes to sys.stderr unless its warning
        filters say otherwise.

        Nothing is checked if the threading module was not imported in the interpreter.  A failure to check the
        threads or to issue the warning is written as an unraisable exception (sys.unraisablehook), and the deletion
        continues.

        Must be called with the GIL held, in the interpreter, before it is finalized.
    */
    DLLLOCAL static void warnThreadsWaitedForAtEnd();

    //! the GIL must be held when this function is called
    DLLLOCAL int createInterpreter(QorePythonGilHelper& qpgh, ExceptionSink* xsink);

    //! Returns the cached Python thread state for this interpreter of the current thread, if any, and counts the use
    /** @param python the cached state, if any
        @param owns_state set to true if the module created the cached state for this program
        @return false if another thread deletes the program (the use is not counted)
    */
    DLLLOCAL bool getAcquireThreadState(PyThreadState*& python, bool& owns_state) const {
        AutoLocker al(py_thr_lck);
        checkForkIntern();
        int tid = q_gettid();
        if (deleting_tid && deleting_tid != tid) {
            return false;
        }
        ++pgm_thr_cnt;
        ++pgm_thr_uses[tid];
        python = getThreadStateIntern(&owns_state);
        return true;
    }

    //! Returns the Python thread state for this interpreter; releases the thread context
    DLLLOCAL PyThreadState* getReleaseThreadState() const {
        AutoLocker al(py_thr_lck);
        checkForkIntern();
        PyThreadState* python = getThreadStateIntern();
#if 0
        // XXX DEBUG
        if (!python) {
            py_thr_map_t::iterator i = py_thr_map.find(this);
            if (i == py_thr_map.end()) {
                printd(0, "QorePythonProgram::releaseContext() ERROR missing pgm: %p\n", this);
            } else {
                for (auto& i : i->second) {
                    printd(0, "QorePythonProgram::releaseContext() this: %p ERROR missing TID: {TID %d, {%p, "
                        "own: %d}}\n", this, i.first, i.second.state, i.second.owns_state);
                }
            }
        }
        // XXX DEBUG
#endif
        assert(python);

        if (!--pgm_thr_cnt && pgm_thr_waiting) {
            pgm_thr_cond.signal();
        }
        return python;
    }

    //! Returns true if the cached state of the current thread can be used: it exists and belongs to the thread
    /** Called without locks and with the use of the program counted (see getAcquireThreadState()); can take the GIL

        @param python the cached state
        @param owns_state true if the module created the state for this program
    */
    DLLLOCAL bool isCachedStateUsable(PyThreadState* python, bool owns_state) const;

    //! Returns true if the state is in the interpreter's list of thread states
    /** The list must not change during the call: the GIL must be held (or the list locked, with Python 3.11)
    */
    DLLLOCAL static bool isInThreadList(PyInterpreterState* interp, PyThreadState* state);

    //! Returns the Python thread state for this interpreter; py_thr_lck must be held
    /** @param owns_state if given, set to true if the module created the state for this program
    */
    DLLLOCAL PyThreadState* getThreadStateIntern(bool* owns_state = nullptr) const {
        py_thr_map_t::iterator i = py_thr_map.find(this);
        if (i == py_thr_map.end()) {
            return nullptr;
        }
        int tid = q_gettid();
        py_tid_map_t::iterator ti = i->second.find(tid);
        //printd(5, "QorePythonProgram::getThreadState() this: %p found TID %d: %p\n", this, q_gettid(),
        //  ti == i->second.end() ? nullptr : ti->second);
        if (ti == i->second.end()) {
            return nullptr;
        }
        if (owns_state) {
            *owns_state = ti->second.owns_state;
        }
        return ti->second.state;
    }

    //! Creates a QoreProgram object owned by this object
    DLLLOCAL void createQoreProgram();

    //! initializes a program for an interpreter that it does not own, given by the attached thread state, if any
    DLLLOCAL void initForInterpreter(PyThreadState* python);
};

class QorePythonProgramData : public AbstractPrivateData, public QorePythonProgram {
public:
   DLLLOCAL QorePythonProgramData(const QoreString& source_code, const QoreString& source_label, int start,
        ExceptionSink* xsink) : QorePythonProgram(source_code, source_label, start, xsink) {
        //printd(5, "QorePythonProgramData::QorePythonProgramData() this: %p\n", this);
    }

    using AbstractPrivateData::deref;
    DLLLOCAL virtual void deref(ExceptionSink* xsink) {
        if (ROdereference()) {
            deleteIntern(xsink);
            weakDeref();
        }
    }

private:
    DLLLOCAL ~QorePythonProgramData() {
    }
};

class QorePythonProgramWeakReferenceHolder {
public:
    DLLLOCAL QorePythonProgramWeakReferenceHolder(QorePythonProgram* py_pgm) : py_pgm(py_pgm) {
    }

    DLLLOCAL ~QorePythonProgramWeakReferenceHolder() {
        py_pgm->weakDeref();
    }

    DLLLOCAL QorePythonProgram* operator->() {
        return py_pgm;
    }

    DLLLOCAL QorePythonProgram* operator*() {
        return py_pgm;
    }

private:
    QorePythonProgram* py_pgm;
};

//! Sets the module that the current thread imports from Python to Qore
/** The context belongs to the thread: other threads can import modules into the same program at the same time, also
    with the GIL, which is released while an import runs Python code (ex: the __getattr__() of a module)
*/
class PythonModuleContextHelper {
public:
    DLLLOCAL PythonModuleContextHelper(const QorePythonProgram* pypgm, const char* mod) : pypgm(pypgm), mod(mod),
            prev(current) {
        current = this;
    }

    DLLLOCAL ~PythonModuleContextHelper() {
        assert(current == this);
        current = prev;
    }

    //! Returns the module that the current thread imports into the given program, or nullptr if there is none
    DLLLOCAL static const char* get(const QorePythonProgram* pypgm) {
        for (const PythonModuleContextHelper* h = current; h; h = h->prev) {
            if (h->pypgm == pypgm) {
                return h->mod;
            }
        }
        return nullptr;
    }

    PythonModuleContextHelper(const PythonModuleContextHelper&) = delete;
    PythonModuleContextHelper& operator=(const PythonModuleContextHelper&) = delete;

private:
    const QorePythonProgram* pypgm;
    const char* mod;
    const PythonModuleContextHelper* prev;

    static thread_local const PythonModuleContextHelper* current;
};

#endif
