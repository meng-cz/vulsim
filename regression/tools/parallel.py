"""Share one job budget between regression tasks and their nested workers."""
from collections import deque
from concurrent.futures import FIRST_COMPLETED, wait
import os
import sys


def job_limit():
    value = os.environ.get("VUL_REGRESSION_JOBS", "4")
    if not value.isascii() or not value.isdecimal() or int(value) < 1:
        sys.exit("VUL_REGRESSION_JOBS must be a positive integer")
    return int(value)


def dispatch(pool, worker, tasks, jobs):
    """Reserve all slots before starting a task, even if it owns a nested pool."""
    queue = deque(tasks)
    pending = {}
    free = jobs
    while queue or pending:
        while queue and queue[0][0] <= free:
            slots, args = queue.popleft()
            free -= slots
            pending[pool.submit(worker, *args)] = slots, args
        if not pending:
            raise ValueError(f"task needs more than {jobs} jobs")
        done, _ = wait(pending, return_when=FIRST_COMPLETED)
        for future in done:
            slots, args = pending.pop(future)
            free += slots
            yield args, future.result()
