#!/usr/bin/env qore
# -*- mode: qore; indent-tabs-mode: nil -*-
# Copyright (C) 2026 Qore Technologies, s.r.o.

# run by python-child-signals.qtest with QORE_PYTHON_MAIN_INTERPRETER=1: Python handles signals only in the main
# interpreter, and only there subprocess can run Python code in the child (preexec_fn)

%modern

%requires python

PythonProgram::evalStatementKeep("import signal, subprocess, qore_child_signals as q");
printf("main interpreter: %y\n", PythonProgram::isMainInterpreter());
printf("preexec_fn: %s", PythonProgram::evalExpression("q.output(q.argv(), preexec_fn=lambda: None)"));
# the signals that the function blocks stay blocked
printf("preexec_fn that blocks a signal: %s", PythonProgram::evalExpression("q.output(q.argv(), preexec_fn=lambda: "
    "signal.pthread_sigmask(signal.SIG_BLOCK, [signal.SIGUSR2])) == '[%d]\\n' % signal.SIGUSR2") ? "kept\n" : "lost\n");
map printf("%s: %y\n", $1, PythonProgram::evalExpression("q.by_multiprocessing('" + $1 + "')")), ("spawn", "forkserver");
# Qore's signal thread takes the signal with this handler, so that Python's handler never runs in this process
PythonProgram::evalStatementKeep("signal.signal(signal.SIGUSR1, lambda *args: None)");
set_signal_handler(SIGUSR1, sub (int sig) {});
printf("%s\n", PythonProgram::evalExpression("q.storm(100)"));
