"""Shows the Teams call state on the screen: muted, mic on, or just "in a call",
plus the call length, camera on/off and whether the screen is being shared.

In a call: Teams has told macOS "Microsoft Teams Call in progress" (teams_mic).
That starts when you join, not on the preview screen.
Muted or not: macOS plays the mute/unmute sound for Teams and notes it in the
system log - but only when the state CHANGES, and Teams keeps that state from one
call to the next. So the last entry counts, also when it is from an earlier call.
At startup it is read from the log history; a restarted Teams starts unmuted.
If a macOS or Teams update changes this, the screen stays at "mic on".
Camera and screen sharing: macOS lists which app uses them (the dots in the menu
bar) and logs every change to that list.
Teams' own local API (Settings > Privacy > Third-party app API) is used instead
whenever it is available.
"""
import base64
import datetime
import json
import os
import pathlib
import re
import socket
import struct
import subprocess
import threading
import time
import urllib.parse

HERE = pathlib.Path(__file__).resolve().parent.parent
TOKEN = HERE / "teams_token"
MIC = HERE / "teams_mic"
PORT = int(os.environ.get("DESK_TEAMS_PORT", "8124"))
HEARTBEAT_S = 5
SYSTEM_LOG = ["/usr/bin/log", "stream", "--style", "compact", "--predicate",
            'process == "audioaccessoryd" AND (eventMessage BEGINSWITH "Mute Control: Updating mute action" '
            'OR eventMessage BEGINSWITH "Mute Control: app bundle identifier set") '
              'OR process == "ControlCenter" AND eventMessage BEGINSWITH "Active activity attributions changed to"']
if os.environ.get("DESK_SYSTEM_LOG"):   # for tests
    SYSTEM_LOG = [os.environ["DESK_SYSTEM_LOG"]]
SAME_CALL_S = 4   # a shorter gap is just Teams switching microphones


class WebSocket:
    """Just enough WebSocket to talk to Teams on this Mac, without extra installs."""

    def __init__(self, port, path):
        self.s = socket.create_connection(("127.0.0.1", port), timeout=3)
        self.s.settimeout(None)
        self.buf = b""
        key = base64.b64encode(os.urandom(16)).decode()
        self.s.sendall(("GET %s HTTP/1.1\r\nHost: localhost:%d\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
                        "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n\r\n" % (path, port, key)).encode())
        while b"\r\n\r\n" not in self.buf:
            self._more()
        head, self.buf = self.buf.split(b"\r\n\r\n", 1)
        status = head.split(b"\r\n", 1)[0].decode("latin-1")
        if " 101 " not in status + " ":
            raise ConnectionError("Teams refused the connection: " + status)

    def _more(self):
        d = self.s.recv(65536)
        if not d:
            raise ConnectionError("Teams closed the connection")
        self.buf += d

    def _take(self, n):
        while len(self.buf) < n:
            self._more()
        d, self.buf = self.buf[:n], self.buf[n:]
        return d

    def send(self, data, op=1):
        n, mask = len(data), os.urandom(4)
        size = struct.pack("!B", 0x80 | n) if n < 126 else struct.pack("!BH", 0xFE, n)
        self.s.sendall(bytes([0x80 | op]) + size + mask + bytes(b ^ mask[i % 4] for i, b in enumerate(data)))

    def recv(self):
        msg = b""
        while True:
            b0, b1 = self._take(2)
            n = b1 & 0x7F
            if n == 126:
                n = struct.unpack("!H", self._take(2))[0]
            elif n == 127:
                n = struct.unpack("!Q", self._take(8))[0]
            data, op = self._take(n), b0 & 0x0F
            if op == 8:
                raise ConnectionError("Teams closed the connection")
            if op == 9:
                self.send(data, 10)
            elif op in (0, 1, 2):
                msg += data
                if b0 & 0x80:
                    return msg.decode("utf-8", "replace")

    def close(self):
        self.s.close()


class State:
    def __init__(self):
        self.changed = threading.Event()
        self.api = None      # None = no info from Teams, else "off" / "muted" / "live"
        self.mic = False     # in a Teams call (from macOS)
        self.teams = None    # Teams process the mute state belongs to
        self.muted = None    # last mute/unmute in this call (from the system log), None = not known yet
        self.camera = False  # Teams is using the camera
        self.sharing = False # Teams is capturing the screen

    def set(self, **kw):
        for k, v in kw.items():
            if getattr(self, k) != v:
                setattr(self, k, v)
                self.changed.set()

    def current(self):
        if self.api is not None:
            return self.api
        if not self.mic:
            return "off"
        # Not known (no entry yet): assume the mic is on, so the screen never looks
        # calm while people can hear you
        return "muted" if self.muted else "live"


def watch_api(state, log):
    last = None
    while True:
        ws = None
        try:
            token = TOKEN.read_text().strip() if TOKEN.exists() else ""
            ws = WebSocket(PORT, "/?" + urllib.parse.urlencode({
                "token": token, "protocol-version": "2.0.0", "manufacturer": "Desk",
                "device": "Desk screen", "app": "Desk agent", "app-version": "1.0"}))
            log("connected to Teams")
            last, asked = None, False
            while True:
                m = json.loads(ws.recv())
                if m.get("tokenRefresh"):
                    fd = os.open(TOKEN, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
                    with os.fdopen(fd, "w") as f:
                        f.write(m["tokenRefresh"])
                    log("Teams approved this app")
                if m.get("errorMsg"):
                    log("Teams says: %s" % m["errorMsg"])
                up = m.get("meetingUpdate") or {}
                st = up.get("meetingState")
                if st and "isInMeeting" in st:
                    state.set(api="off" if not st["isInMeeting"] else "muted" if st.get("isMuted") else "live")
                can_pair = (up.get("meetingPermissions") or {}).get("canPair")
                if can_pair and not asked:
                    asked = True   # Teams shows an "allow" prompt; ask once per call
                    ws.send(json.dumps({"requestId": 1, "action": "pair", "parameters": {}}).encode())
                    log("asked Teams for permission: click Allow in Teams")
                elif can_pair is False:
                    asked = False
        except (OSError, ValueError) as e:
            if str(e) != last:
                log("no mute info from Teams (%s)" % e)
                last = str(e)
        finally:
            state.set(api=None)
            if ws:
                ws.close()
        time.sleep(5)


def teams_process():
    """(pid, start time) of the running Teams, or (None, None)."""
    out = subprocess.run(["/bin/ps", "-Ao", "pid=,lstart=,comm="], capture_output=True, text=True, errors="replace",
                         env={"LC_ALL": "C"}).stdout
    for line in out.splitlines():
        if line.rstrip().endswith("/MSTeams"):
            f = line.split()
            return int(f[0]), datetime.datetime.strptime(" ".join(f[1:6]), "%a %b %d %H:%M:%S %Y")
    return None, None


def call_seconds():
    """How long the current call has been going on, according to macOS; None if there is none."""
    out = subprocess.run(["/usr/bin/pmset", "-g", "assertions"], capture_output=True, text=True, errors="replace").stdout
    found = [int(h) * 3600 + int(m) * 60 + int(s) for h, m, s in
             re.findall(r"(\d+):(\d\d):(\d\d) \S+ named: \"Microsoft Teams Call in progress\"", out)]
    return max(found) if found else None


def load_history(state, log):
    """The mute state left over from earlier calls, from the log of the last day."""
    pid, started = teams_process()
    if not pid or os.environ.get("DESK_SYSTEM_LOG"):
        return
    since = max(started, datetime.datetime.now() - datetime.timedelta(hours=24))
    out = subprocess.run(["/usr/bin/nice", "/usr/bin/log", "show", "--style", "compact", "--start",
                          since.strftime("%Y-%m-%d %H:%M:%S"), "--predicate", SYSTEM_LOG[-1]],
                         capture_output=True, text=True, errors="replace", timeout=180).stdout
    muted, last, media = None, None, None
    for line in out.splitlines():
        if "Active activity attributions changed to" in line:
            media = line
        elif "Updating mute action Mute" in line:
            muted = True
        elif "Updating mute action Unmute" in line:
            muted = False
        elif "app bundle identifier set" in line:
            if muted is not None and "com.microsoft.teams" in line:
                last = muted
            muted = None
    if media and not state.media_seen:   # started during a call: camera and sharing as they are
        state.set(camera='"cam:com.microsoft.teams' in media, sharing='"scr:com.microsoft.teams' in media)
    if state.muted is None:   # nothing newer arrived while we were reading
        state.teams = pid
        state.set(muted=bool(last))
        log("mute state from before: " + ("muted" if last else "mic on"))


def watch_log(state, log):
    while True:
        p = subprocess.Popen(SYSTEM_LOG, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, text=True, errors="replace")
        muted = None
        for line in p.stdout:
            if "Active activity attributions changed to" in line:
                state.media_seen = True
                state.set(camera='"cam:com.microsoft.teams' in line, sharing='"scr:com.microsoft.teams' in line)
            # Mute: two entries per change, first the action, then which app
            elif "Updating mute action Mute" in line:
                muted = True
            elif "Updating mute action Unmute" in line:
                muted = False
            elif "app bundle identifier set" in line:
                if muted is not None and "com.microsoft.teams" in line:
                    state.teams = teams_process()[0]
                    state.set(muted=muted)
                muted = None
        log("system log reader stopped (%s), restarting" % p.wait())
        state.set(muted=None, camera=False, sharing=False)
        time.sleep(10)


def watch_mic(state, log):
    while MIC.exists():
        p = subprocess.Popen([str(MIC)], stdin=subprocess.PIPE, stdout=subprocess.PIPE, text=True)
        for line in p.stdout:
            on = line.strip() == "1"
            if on and not state.mic:
                pid = teams_process()[0]
                if state.teams and pid != state.teams:   # Teams was restarted: it starts unmuted
                    state.teams = pid
                    state.set(muted=False)
            state.set(mic=on)
        state.set(mic=False)
        time.sleep(10)
    log("call helper is missing, run install.sh")


def run(board, log):
    state = State()
    state.media_seen = False
    for f in (watch_api, watch_mic, watch_log, load_history):
        threading.Thread(target=f, args=(state, log), daemon=True).start()
    shown, began, ended = ("off", 0, 0), 0, float("-inf")
    # Clear old state. Doing this now also makes macOS ask for network access before the
    # first call, and gets past the first connection, which macOS sometimes drops.
    for _ in range(10):
        if call_seconds() is not None or board.post("/call", state="off"):
            break
        time.sleep(1)
    sent = True
    while True:
        state.changed.wait(HEARTBEAT_S if sent else 1)   # retry soon if the screen missed something
        state.changed.clear()
        call, now = state.current(), time.monotonic()
        if call != "off":
            if shown[0] == "off" and now - ended > SAME_CALL_S:
                began = now - (call_seconds() or 0)   # also right if this program starts mid-call
            want = (call, int(state.camera), int(state.sharing))
        else:
            want = ("off", 0, 0)
            if shown[0] != "off":
                ended = now
        if want != shown:
            log("call: %s%s%s" % (call, ", camera on" if want[1] else "", ", SHARING SCREEN" if want[2] else ""))
        if call != "off":   # repeat while in a call; the screen resets itself if we stop
            sent = board.post("/call", state=call, cam=want[1], share=want[2], secs=int(now - began))
        elif shown[0] != "off":
            sent = True   # if this fails, the screen resets itself after 20 s
            board.post("/call", state="off")
        shown = want
