# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

"""Is imported while the import of first_use_a is stopped; stops at "b_held" until that import has gone on."""

import first_use_sync as sync

sync.wait(sync.a_stopped)

__all__ = ["b_first", "b_held", "b_second"]

b_first = 1
b_second = 3


def __getattr__(name):
    if name == "b_held":
        sync.b_stopped.set()
        sync.wait(sync.a_continued)
        return 2
    raise AttributeError(name)
