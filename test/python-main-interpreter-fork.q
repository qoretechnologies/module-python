#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# run by python-main-interpreter.qtest with QORE_PYTHON_MAIN_INTERPRETER=1: os.fork() in the main interpreter after
# other threads used it; Python deletes the thread states of the other threads in the child, and those that the thread
# itself does not use at the time; the child uses Python in the same Program, in a new thread and in other Programs,
# and deletes the Programs

%modern
%no-child-restrictions

const Source = "%requires python
int sub use(int i) { return PythonProgram::evalExpression(i.toString()); }
int sub do_fork() {
    PythonProgram::evalStatementKeep('import os, warnings\nwarnings.simplefilter(\"ignore\")\npid = os.fork()');
    return PythonProgram::evalExpression('pid');
}
int sub wait_for_child() {
    return PythonProgram::evalExpression('os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])');
}
";

Program sub get_program() {
    Program p(PO_NEW_STYLE);
    p.parse(Source, "fork");
    return p;
}

int sub use_in_thread(Program p, int i) {
    Queue q();
    background sub () { q.push(p.callFunction("use", i)); }();
    return q.get();
}

Program p = get_program();
# a thread that has ended, and one that exists at the time of the fork
use_in_thread(p, 1);
Counter ready(1);
Counter go(1);
Counter done(1);
background sub () {
    on_exit done.dec();
    p.callFunction("use", 1);
    ready.dec();
    go.waitForZero();
}();
ready.waitForZero();

if (!p.callFunction("do_fork")) {
    int sum = p.callFunction("use", 1) + use_in_thread(p, 2);
    {
        # gets a subinterpreter, as p has the main interpreter
        Program p1 = get_program();
        sum += p1.callFunction("use", 4);
    }
    delete p;
    # gets the main interpreter
    Program p2 = get_program();
    sum += p2.callFunction("use", 8);
    delete p2;
    exit(sum);
}
printf("status: %d\n", p.callFunction("wait_for_child"));
go.dec();
done.waitForZero();
