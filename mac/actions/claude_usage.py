"""Reads this month's Claude usage credits from Claude Code's /usage screen and
sends them to the screen's Claude page every 15 minutes, and each time a chat finishes.

Opens Claude Code in the background (in this folder, which you trusted once),
types /usage, reads the "Usage credits" line and closes it again. No message is
sent to Claude, so this costs nothing. Needs the terminal version signed in.
"""
import datetime
import fcntl
import json
import os
import pty
import queue
import re
import select
import signal
import struct
import subprocess
import termios
import time

from settings import claude_path

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
INTERVAL_S = 15 * 60
RETRY_S = 3 * 60
RESEND_S = 60
GAP_S = 60       # at most one reading a minute, so chats that finish together share one
SETTLE_S = 3     # the last costs of a chat arrive a moment after it finished
POP_S = 120      # the page comes up by itself only after tasks at least this long
DAY_FILE = os.path.join(HERE, "usage_day.json")   # what was used when today began
LINE = re.compile(rb"(\d+)% used\s*\$([\d,]+(?:\.\d+)?)\s*/\s*\$([\d,]+(?:\.\d+)?)\s*spent\s*\xc2\xb7\s*Resets ([A-Z][a-z]{2} \d{1,2}, \d{4})")
ANSI = re.compile(rb"\x1b\[[0-9;?]*[ -/]*[@-~]|\x1b\][^\x07]*\x07|\x1b[()][0-9A-B]|\r")


class NeedsYou(Exception):
    """Something only the user can fix (sign in, trust the folder)."""


def claude():
    p = claude_path()
    if not os.access(p, os.X_OK):
        raise NeedsYou("Claude Code not found on the Mac")
    return p


def read_usage():
    m, s = pty.openpty()
    fcntl.ioctl(s, termios.TIOCSWINSZ, struct.pack("HHHH", 50, 110, 0, 0))
    p = subprocess.Popen([claude()], cwd=HERE, stdin=s, stdout=s, stderr=s, start_new_session=True,
                         env={**os.environ, "TERM": "xterm-256color"})
    os.close(s)
    buf = b""

    def pump(sec, until=None):
        nonlocal buf
        end = time.time() + sec
        while time.time() < end:
            if select.select([m], [], [], 0.2)[0]:
                try:
                    buf += os.read(m, 65536)
                except OSError:
                    return
            if until and re.search(until, ANSI.sub(b"", buf)):
                return

    try:
        pump(20, rb"for ?shortcuts|for ?agents|shift\+tab|Select ?login|trust ?this|trust ?the")
        pump(1)
        screen = ANSI.sub(b"", buf)
        if re.search(rb"Select ?login ?method", screen):
            raise NeedsYou("Claude Code is signed out - sign in again in Terminal")
        if re.search(rb"(?i)do ?you ?trust|trust ?this ?folder|trust ?the ?files", screen):
            raise NeedsYou("Claude Code asks to trust the desk-agent folder - open it once in Terminal")
        start = len(buf)
        os.write(m, b"/usage")
        pump(1.2)
        os.write(m, b"\r")
        pump(6, LINE)
        pump(4)   # the first number can be a cached one; it refreshes within seconds
        found = LINE.findall(ANSI.sub(b"", buf[start:]))
        if not found:
            raise RuntimeError("no usage-credits line on the /usage screen")
        pct, used, limit, resets = found[-1]
        f = lambda x: float(x.decode().replace(",", ""))
        day = datetime.datetime.strptime(resets.decode(), "%b %d, %Y").date()
        return {"used": f(used), "limit": f(limit), "pct": int(pct), "resets": day.isoformat()}
    finally:
        # Keep reading while it closes: Claude Code can't exit if nobody takes its output
        try:
            os.write(m, b"\x1b")
            pump(0.5)
            os.write(m, b"/exit\r")
        except OSError:
            pass
        for sig in (None, signal.SIGTERM, signal.SIGKILL):
            if sig is not None:
                try:
                    os.killpg(p.pid, sig)
                except OSError:
                    pass
            end = time.time() + 3
            while p.poll() is None and time.time() < end:
                pump(0.2)
                time.sleep(0.05)
            if p.poll() is not None:
                break
        os.close(m)


def spent_today(used):
    """Today's spending = used now minus used at the start of the day.

    The start is yesterday's last reading. Without one (first day, or the Mac was
    off yesterday) counting starts at today's first reading, and since says when.
    """
    now = datetime.datetime.now()
    today = now.date().isoformat()
    try:
        with open(DAY_FILE) as f:
            d = json.load(f)
    except (OSError, ValueError):
        d = {}
    if d.get("date") != today:
        yesterday = (now.date() - datetime.timedelta(days=1)).isoformat()
        if d.get("date") == yesterday:
            d = {"date": today, "base": d.get("last", used), "since": ""}
        else:
            d = {"date": today, "base": used, "since": now.strftime("%H:%M")}
    if used < d["base"]:   # the monthly budget was reset
        d.update(base=0, since="")
    d["last"] = used
    with open(DAY_FILE, "w") as f:
        json.dump(d, f)
    return used - d["base"], d["since"]


def finished_chats(board, wait):
    """Waits until a chat finishes, at most this long. Returns (one did, one of them was a longer task)."""
    took = []
    try:
        took.append(board.finished.get(timeout=max(0.1, wait)))
        while True:
            took.append(board.finished.get_nowait())
    except queue.Empty:
        pass
    return bool(took), any(t >= POP_S for t in took)


def run(board, log):
    last, message, read_at, due, sent_at, tried_at = None, None, 0, 0, 0, 0
    pop = False    # a longer task finished: the page comes up with the next reading
    while True:
        if time.time() >= due:
            tried_at = time.time()
            wait = INTERVAL_S
            try:
                u = read_usage()
                today, since = spent_today(u["used"])
                message = {"used": "%.2f" % u["used"], "limit": "%.2f" % u["limit"], "resets": u["resets"],
                           "today": "%.2f" % today, "since": since}
                read_at = time.time()
                if u != last:
                    log("$%.2f of $%.2f used (%d%%), resets %s" % (u["used"], u["limit"], u["pct"], u["resets"]))
                last = u
            except NeedsYou as e:
                log(str(e))
                message, read_at = {"error": str(e)}, time.time()
            except Exception as e:   # odd screen, timeout: try again sooner
                log("could not read /usage: %s" % e)
                wait = RETRY_S
            due, sent_at = time.time() + wait, 0
        # Resend every minute, so the page fills again soon after the screen restarts
        if message and time.time() - sent_at >= RESEND_S:
            fresh = pop and time.time() - read_at < 30
            board.post("/claude", age=int(time.time() - read_at), **message, **({"pop": 1} if fresh else {}))
            sent_at = time.time()
            if fresh:
                pop = False
        done, longer = finished_chats(board, (min(due, sent_at + RESEND_S) if message else due) - time.time())
        if done:
            pop = pop or longer
            due = min(due, max(time.time() + SETTLE_S, tried_at + GAP_S))
