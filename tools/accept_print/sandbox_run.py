#!/usr/bin/env python3
"""Run the print acceptance harness under the machine-wide WSB lock.

The Windows Sandbox is a single-instance resource shared by every project
on the host. This wrapper takes %USERPROFILE%\\.wsb\\wsb_lock, waits for a
previous sandbox to tear down, keeps the lock alive with heartbeats and
passes the remaining arguments to run-acceptance.ps1 unchanged.

Usage:
    python -I tools/accept_print/sandbox_run.py -Smoke -Config ReleaseStatic
    python -I tools/accept_print/sandbox_run.py --lock-wait 120

The lock wait is spelled as two words ("--lock-wait 120"); the "=" form is
not accepted.

Exit codes: 2 - bad arguments, 3 - the lock is busy, 4 - sandbox processes
did not tear down, 5 - the lock was lost during the run (its result is not
trustworthy), otherwise the harness exit code.
"""

import math
import os
import subprocess
import sys
import threading
from pathlib import Path

WSB_HOME = Path(os.environ.get("WSB_HOME", Path.home() / ".wsb"))
sys.path.insert(0, str(WSB_HOME))
import wsb_lock  # noqa: E402

ROOT = Path(__file__).resolve().parents[2]
PS1 = ROOT / "tools" / "accept_print" / "run-acceptance.ps1"
LOCK_TTL_S = 2700
HEARTBEAT_S = 300
# 24H2 keeps the remote session and vmmemWindowsSandbox alive longer than
# the old client pair. WindowsSandboxServer.exe is a long-lived broker,
# not a VM marker, so it is not in the shared teardown list.
TEARDOWN_S = 180


def parse_lock_wait(argv):
    if "--lock-wait" not in argv:
        return 0.0
    index = argv.index("--lock-wait")
    if index + 1 >= len(argv):
        return None
    raw = argv[index + 1]
    try:
        value = float(raw)
    except ValueError:
        return None
    if not math.isfinite(value) or value < 0:
        return None
    del argv[index:index + 2]
    return value


def main(argv):
    lock_wait = parse_lock_wait(argv)
    if lock_wait is None:
        print("usage: --lock-wait <seconds> (a non-negative number)",
              file=sys.stderr)
        return 2

    running = wsb_lock.foreign_processes()
    if running:
        print("wsb: sandbox processes already present: "
              + ", ".join(running), file=sys.stderr)

    lock = wsb_lock.acquire("bred4", "accept_print", ttl_s=LOCK_TTL_S,
                            wait_s=lock_wait)
    if lock is None:
        return 3

    stop = threading.Event()
    lost = threading.Event()

    def heartbeat():
        while not stop.wait(HEARTBEAT_S):
            if not wsb_lock.heartbeat(lock):
                # The harness owns the sandbox teardown in its finally block,
                # so it keeps running: killing it here would orphan the VM and
                # break the single-instance rule. The exit code reports that
                # the run cannot be trusted.
                lost.set()
                print("wsb: heartbeat lost; the lock is no longer ours",
                      file=sys.stderr)
                return

    beat = threading.Thread(target=heartbeat, daemon=True)
    beat.start()
    try:
        if not wsb_lock.wait_teardown(TEARDOWN_S):
            print("wsb: sandbox processes did not tear down within "
                  f"{TEARDOWN_S} s", file=sys.stderr)
            return 4
        command = ["powershell", "-NoProfile", "-ExecutionPolicy", "Bypass",
                   "-File", str(PS1)] + argv
        rc = subprocess.call(command, cwd=str(ROOT))
        if not wsb_lock.wait_teardown(TEARDOWN_S):
            print("wsb: sandbox teardown did not finish within "
                  f"{TEARDOWN_S} s; check the host", file=sys.stderr)
            return 4
        if lost.is_set():
            print("wsb: the lock was lost during the run; the result is "
                  "not trustworthy", file=sys.stderr)
            return 5
        return rc
    finally:
        stop.set()
        wsb_lock.release(lock)


if __name__ == "__main__":
    raise SystemExit(main(sys.argv[1:]))
