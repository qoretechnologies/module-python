# Copyright (C) 2026 Qore Technologies, s.r.o.
# a module that a sandboxed Program imports itself for the test of the use of inherited Python symbols by sandboxed
# code


def own_state():
    return 'own'


class OwnCls:
    def get(self):
        return 'own'

    @staticmethod
    def static_own():
        return 'own'
