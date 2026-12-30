# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

"""Its import stops at "a_held" until the import of first_use_b has stopped at "b_held"."""

import first_use_sync as sync

__all__ = ["a_first", "a_held", "a_second", "a_last"]

a_first = 1
a_second = 3


def __getattr__(name):
    if name == "a_held":
        sync.a_stopped.set()
        sync.wait(sync.b_stopped)
        return 2
    if name == "a_last":
        sync.a_continued.set()
        return 4
    raise AttributeError(name)
