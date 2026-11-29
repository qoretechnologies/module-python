# Copyright (C) 2026 Qore Technologies, s.r.o.
# a module that the host Program imports for the test of the use of inherited Python symbols by sandboxed code

# the Python state of the Python program that imports the module
state = 'host'


def get_state():
    return state


def set_state(new_state):
    global state
    state = new_state
    return state


class Cls:
    def __init__(self):
        self.where = state

    def get_where(self):
        return self.where

    # a builtin function in the class is a static method
    c_static_len = len

    @staticmethod
    def static_state():
        return state

    @staticmethod
    def set_static_state(new_state):
        global state
        state = new_state
        return state

    @classmethod
    def class_state(cls):
        return state
