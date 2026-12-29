# Copyright (C) 2026 Qore Technologies, s.r.o.
# SPDX-License-Identifier: MIT

"""Used by concurrent-first-use.cpp: the order in which first_use_a and first_use_b are imported."""

import threading

# set when the import of first_use_a has stopped in the middle
a_stopped = threading.Event()
# set when the import of first_use_b has stopped in the middle
b_stopped = threading.Event()
# set when first_use_a has imported all the names that are checked
a_continued = threading.Event()


def wait(event):
    """Waits for the other import; fails instead of blocking for ever if it cannot run at the same time."""
    if not event.wait(30):
        raise RuntimeError("the other import does not run at the same time")
