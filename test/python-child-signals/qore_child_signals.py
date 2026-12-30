# Copyright (C) 2026 Qore Technologies, s.r.o.
"""Python code for python-child-signals.qtest: starts processes in every way that Python has.

Each child is the Python that the module uses; it prints the signals that are blocked in it.
"""
import multiprocessing
import os
import shlex
import signal
import subprocess
import sys

# the time in seconds after which a child that does not end is killed
MAX_END = 30

CODE = "import signal; print(sorted(map(int, signal.pthread_sigmask(signal.SIG_BLOCK, []))))"


def python():
    """the executable of the Python version that the module uses, or None"""
    exe = os.path.join(sys.base_exec_prefix, "bin", "python%d.%d" % sys.version_info[:2])
    return exe if os.path.exists(exe) else None


def blocked():
    """the signals that are blocked in the calling thread"""
    return sorted(map(int, signal.pthread_sigmask(signal.SIG_BLOCK, [])))


def argv(name=None):
    return [name or python(), "-I", "-S", "-c", CODE]


def path_env():
    return dict(os.environ, PATH=os.path.dirname(python()) + os.pathsep + os.environ.get("PATH", ""))


def output(*args, **kwargs):
    return subprocess.run(*args, stdout=subprocess.PIPE, check=True, text=True, **kwargs).stdout


def spawned(func, name, **kwargs):
    """the output of a program that func starts with a pipe as its stdout"""
    r, w = os.pipe()
    with os.fdopen(r) as pipe:
        try:
            pid = func(name, argv(name), path_env(), file_actions=[(os.POSIX_SPAWN_DUP2, w, 1)], **kwargs)
        finally:
            os.close(w)
        out = pipe.read()
    assert os.waitpid(pid, 0)[1] == 0
    return out


def by_system(path):
    status = os.system("%s > %s" % (shlex.join(argv()), shlex.quote(path)))
    assert status == 0, status
    with open(path) as f:
        return f.read()


def by_popen():
    with os.popen(shlex.join(argv())) as f:
        return f.read()


def ways(tmp):
    """what the child prints for each way in which it is started"""
    exe = python()
    name = os.path.basename(exe)
    return {
        "subprocess, full path": output(argv()),
        "subprocess, full path, files not closed": output(argv(), close_fds=False),
        "subprocess, name": output(argv(name), env=path_env()),
        "subprocess, new session": output(argv(), start_new_session=True),
        "subprocess, group and user": output(argv(), group=os.getgid(), user=os.getuid()),
        "subprocess, signals not restored": output(argv(), restore_signals=False),
        "subprocess, shell": output(shlex.join(argv()), shell=True),
        "os.posix_spawn": spawned(os.posix_spawn, exe),
        "os.posix_spawnp": spawned(os.posix_spawnp, exe),
        "os.popen": by_popen(),
        "os.system": by_system(os.path.join(tmp, "system")),
    }


def own_mask():
    """the value that the caller gives is used"""
    return spawned(os.posix_spawn, python(), setsigmask=[signal.SIGUSR1])


def ids():
    code = "import os; print(os.getresuid(), os.getresgid(), sorted(os.getgroups()))"
    own = "%s %s %s\n" % (os.getresuid(), os.getresgid(), sorted(os.getgroups()))
    return [own, output([python(), "-I", "-S", "-c", code])]


def terminate():
    # the child writes a line when it runs, then it waits for a signal
    code = "import signal; print('ready', flush=True); signal.pause()"
    with subprocess.Popen([python(), "-I", "-S", "-c", code], stdout=subprocess.PIPE) as p:
        p.stdout.readline()
        p.terminate()
        try:
            return p.wait(MAX_END)
        except subprocess.TimeoutExpired:
            p.kill()
            return "SIGTERM did not end the child"


def errors():
    """the exceptions for programs that cannot be started, and the exit status of a program"""
    result = []
    # a directory of the caller's search path that this user cannot read would give a PermissionError
    path = {"PATH": "/usr/bin:/bin"}
    for func in (lambda: subprocess.run(["qore-no-such-program"], env=path),
                 lambda: subprocess.run(["/no/such/program"]),
                 lambda: os.posix_spawn("/no/such/program", ["x"], {}), lambda: subprocess.run([]),
                 lambda: subprocess.run([None])):
        try:
            func()
            result.append("no error")
        except Exception as e:
            result.append(type(e).__name__)
    return result


def system_status():
    result = [os.waitstatus_to_exitcode(os.system(command="exit 7")), os.waitstatus_to_exitcode(os.system("kill -9 $$")),
              os.waitstatus_to_exitcode(os.system("kill -TERM $$; exit 4")),
              os.waitstatus_to_exitcode(os.system(b"exit 3"))]
    for args in ((), (1,), ("a\0b",), ("true", "true")):
        try:
            os.system(*args)
            result.append("no error")
        except Exception as e:
            result.append(type(e).__name__)
    return result


def system_env(path):
    os.environ["QORE_CHILD_SIGNALS"] = "from Python"
    os.system("printf %%s \"$QORE_CHILD_SIGNALS\" > %s" % shlex.quote(path))
    del os.environ["QORE_CHILD_SIGNALS"]
    with open(path) as f:
        return f.read()


def send_blocked(conn):
    conn.send(blocked())


def wait_forever(conn):
    conn.send("ready")
    signal.pause()


def context(method):
    ctx = multiprocessing.get_context(method)
    ctx.set_executable(python())
    return ctx


def by_multiprocessing(method):
    """the signals blocked in the child, and its exit code after terminate()"""
    ctx = context(method)
    r, w = ctx.Pipe(False)
    p = ctx.Process(target=send_blocked, args=(w,))
    p.start()
    result = [r.recv()]
    p.join()
    p = ctx.Process(target=wait_forever, args=(w,))
    p.start()
    r.recv()
    p.terminate()
    p.join(MAX_END)
    if p.exitcode is None:
        p.kill()
        p.join()
        return result + ["SIGTERM did not end the child"]
    return result + [p.exitcode]


def tracker():
    """the signals blocked in this thread before and after the resource tracker is started, two times"""
    from multiprocessing import resource_tracker
    result = [blocked()]
    for _ in range(2):
        resource_tracker.ensure_running()
        result.append(blocked())
        # the tracker is alive: it takes a message
        resource_tracker._resource_tracker._check_alive() or result.append("the tracker does not run")
        resource_tracker._resource_tracker._stop()
    return result


def tracker_child():
    """the signals blocked in a program that is started as the resource tracker, before it ignores them"""
    from multiprocessing import util
    r, w = os.pipe()
    code = ("from multiprocessing.resource_tracker import main;import os, signal;"
            "os.write(%d, str(sorted(map(int, signal.pthread_sigmask(signal.SIG_BLOCK, [])))).encode())" % w)
    with os.fdopen(r) as pipe:
        try:
            pid = util.spawnv_passfds(os.fsencode(python()), [python(), "-I", "-S", "-c", code], (w,))
        finally:
            os.close(w)
        out = pipe.read()
    assert os.waitpid(pid, 0)[1] == 0
    return out


def replaced():
    """the functions of Python that the module has replaced: those that have the original function as __self__"""
    import _posixsubprocess
    return [f.__name__ for f in (_posixsubprocess.fork_exec, subprocess._fork_exec, os.posix_spawn, os.posix_spawnp,
                                 os.system) if callable(f.__self__)]


def storm(starts):
    """starts programs while signals are sent to the whole process group

    The caller has set Python's handler for SIGUSR1, which does not run in this process, as Qore handles the signal: a
    byte in the wakeup pipe was written by the handler in a child.
    """
    import threading
    os.setpgid(0, 0)
    r, w = os.pipe()
    os.set_blocking(r, False)
    os.set_blocking(w, False)
    signal.set_wakeup_fd(w, warn_on_full_buffer=False)
    end = threading.Event()
    sent = [0]

    def send():
        while not end.is_set():
            os.killpg(0, signal.SIGUSR1)
            sent[0] += 1

    thread = threading.Thread(target=send)
    thread.start()
    try:
        for _ in range(starts):
            try:
                subprocess.Popen(["true"]).wait()
            except (OSError, subprocess.SubprocessError):
                # the child was ended by the signal before it started the program
                pass
    finally:
        end.set()
        thread.join()
        signal.set_wakeup_fd(-1)
    try:
        data = os.read(r, 65536)
    except BlockingIOError:
        data = b""
    return "signals sent: %s, bytes from children: %d" % (sent[0] > 0, len(data))
