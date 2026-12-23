#!/usr/bin/python3
"""Desk agent: runs all the time on the Mac and sends things to the desk screen.

Every file in actions/ is one action with a run(board, log) function. Each runs
in its own thread and is restarted if it crashes. To add an action, add a file; to
switch one off, set it to false in config.json.
"""
import importlib.util
import json
import os
import pathlib
import queue
import socket
import threading
import time
import urllib.error
import urllib.parse
import urllib.request

from settings import config

HERE = pathlib.Path(__file__).resolve().parent
BOARD = os.environ.get("DESK_BOARD") or config["display"]
_print_lock = threading.Lock()


def log(msg):
    with _print_lock:
        print(time.strftime("%Y-%m-%d %H:%M:%S"), msg, flush=True)


class Board:
    """Sends commands to the screen. Never raises: returns False if it is unreachable."""

    def __init__(self, host):
        self.host, _, port = host.partition(":")
        self.port = port or "80"
        self.addr = None
        self.reachable = None
        self.finished = queue.SimpleQueue()   # seconds each finished Claude chat took, from sessions.py to claude_usage.py
        # Go straight to the local network, never through a company proxy
        self.opener = urllib.request.build_opener(urllib.request.ProxyHandler({}))

    def post(self, path, body=b"", **params):
        try:
            if not self.addr:   # remember the address: .local lookups can be slow
                self.addr = socket.getaddrinfo(self.host, None, socket.AF_INET)[0][4][0]
            url = "http://%s:%s%s?%s" % (self.addr, self.port, path, urllib.parse.urlencode(params))
            with self.opener.open(urllib.request.Request(url, data=body, method="POST",
                                         headers={"Content-Type": "application/json"} if body else {}), timeout=2) as r:
                r.read()
            ok, why = True, ""
        except urllib.error.HTTPError as e:
            ok, why = False, "HTTP %d for %s" % (e.code, path)
        except OSError as e:
            self.addr = None
            ok, why = False, str(e)
        if ok != self.reachable:
            log("screen connected" if ok else "screen not reachable: " + why)
            self.reachable = ok
        return ok

    def get(self, path, **params):
        """The JSON answer of the screen, or None if it can't be read."""
        try:
            if not self.addr:
                self.addr = socket.getaddrinfo(self.host, None, socket.AF_INET)[0][4][0]
            url = "http://%s:%s%s?%s" % (self.addr, self.port, path, urllib.parse.urlencode(params))
            with self.opener.open(url, timeout=8) as r:
                return json.loads(r.read())
        except (OSError, ValueError):
            return None


def keep_running(name, run, board):
    while True:
        try:
            run(board, lambda m: log("[%s] %s" % (name, m)))
        except Exception as e:
            log("[%s] crashed: %r, restarting in 10 s" % (name, e))
        time.sleep(10)


def main():
    board = Board(BOARD)
    for f in sorted((HERE / "actions").glob("*.py")):
        if not config["actions"].get(f.stem, True):
            log("switched off: " + f.stem)
            continue
        spec = importlib.util.spec_from_file_location(f.stem, f)
        mod = importlib.util.module_from_spec(spec)
        try:
            spec.loader.exec_module(mod)
        except Exception as e:   # e.g. a wrong value in config.json: the other actions still run
            log("[%s] could not start: %r" % (f.stem, e))
            continue
        threading.Thread(target=keep_running, args=(f.stem, mod.run, board), daemon=True).start()
        log("started action: " + f.stem)
    while True:
        time.sleep(3600)


if __name__ == "__main__":
    main()
