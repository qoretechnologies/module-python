#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# run by python-main-interpreter.qtest with QORE_PYTHON_MAIN_INTERPRETER=1: os.fork() in the main interpreter while
# other threads call Python all the time; each child uses Python in the same Program, in a new thread and in another
# Program, and ends with the sum of the results

%modern
%no-child-restrictions

const Threads = 4;
const Forks = 20;

const Source = "%requires python
int sub use(int i) { return PythonProgram::evalExpression(i.toString()); }
auto sub eval(string str) { return PythonProgram::evalExpression(str); }
sub init() {
    # a child that hangs is ended by the signal
    PythonProgram::evalStatementKeep('
import os, signal, warnings
warnings.simplefilter(\"ignore\")
def fork():
    global pid
    pid = os.fork()
    if not pid:
        signal.alarm(30)
    return pid
def wait():
    return os.waitstatus_to_exitcode(os.waitpid(pid, 0)[1])
');
}
";

Program sub get_program() {
    Program p(PO_NEW_STYLE);
    p.parse(Source, "fork");
    return p;
}

Program p = get_program();
p.callFunction("init");
our bool stop = False;
Counter ready(Threads);
Counter done(Threads);
for (int i = 0; i < Threads; ++i) {
    background sub () {
        on_exit done.dec();
        p.callFunction("use", 1);
        ready.dec();
        while (!stop) {
            p.callFunction("use", 1);
        }
    }();
}
ready.waitForZero();

hash<string, int> results();
for (int i = 0; i < Forks; ++i) {
    if (!p.callFunction("eval", "fork()")) {
        int sum = p.callFunction("use", 1);
        Queue q();
        background sub () { q.push(p.callFunction("use", 2)); }();
        sum += q.get();
        {
            Program p1 = get_program();
            sum += p1.callFunction("use", 4);
        }
        exit(sum);
    }
    ++results{p.callFunction("eval", "wait()").toString()};
}
stop = True;
done.waitForZero();
printf("%y\n", results);
