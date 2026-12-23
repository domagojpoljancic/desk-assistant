"""Tells the screen's Sessions page which chats you left Claude working in, in Claude Code and
in regular chats (see claude_chats.py): the chat's
name, whether it is still working, finished, or waiting for you, and one line more: your last
message while it works, the result once it is finished.
A finished chat counts as new until you have looked at it.

Everything comes from files Claude keeps on this Mac (~/.claude/sessions and the desktop
app's chat records); nothing is changed there and nothing is sent to Claude, so it is
free. These files are internal to Claude: if an update changes them, chats go missing.
"""
import glob
import json
import os
import re
import subprocess
import time
from datetime import datetime

import claude_chats

HERE = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
CACHE = os.path.join(HERE, "sessions.json")
LIVE = os.path.expanduser("~/.claude/sessions/*.json")
FRONT = os.path.join(HERE, "claude_front")
CHATS = os.path.expanduser("~/.claude/projects/*/%s.jsonl")
APP_LOG = os.path.expanduser("~/Library/Logs/Claude/main.log")
RECORDS = os.path.expanduser("~/Library/Application Support/Claude/claude-code-sessions/*/*/local_*.json")
POLL_S, RESEND_S = 5, 60
KEEP_S = 24 * 3600        # finished chats leave the page after a day,
UNSEEN_S = 3 * KEEP_S     # those you have not come back to after three
BACK_S = 5                # you are back in an open chat: mouse or keyboard, this long after it finished
POP_S = 120               # the page comes up by itself only after tasks at least this long


def read_json(path):
    try:
        with open(path) as f:
            return json.load(f)
    except (OSError, ValueError):
        return {}


def save(data):
    with open(os.open(CACHE, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600), "w") as f:
        json.dump(data, f)


def plain(text, limit):
    """One line without Markdown, cut at a word."""
    text = re.sub(r"\[([^\]]*)\]\([^)]*\)", r"\1", text or "")
    text = " ".join(re.sub(r"[*`#>|]+", "", text).split())
    return text if len(text) <= limit else text[:limit].rsplit(" ", 1)[0].rstrip(",.;:-") + "..."


def alive(pid):
    try:
        os.kill(pid, 0)
        return True
    except PermissionError:
        return True
    except (OSError, TypeError):
        return False


def text_of(entry):
    c = (entry.get("message") or {}).get("content")
    if isinstance(c, str):
        return c
    return "\n".join(p.get("text", "") for p in c or [] if isinstance(p, dict) and p.get("type") == "text")


def last_prompt(session_id):
    """(what you typed last in this chat, when), also when you sent it while Claude was working."""
    paths = glob.glob(CHATS % session_id)
    if not paths:
        return "", 0
    at = 0
    with open(max(paths, key=os.path.getmtime), "rb") as f:
        f.seek(max(0, os.fstat(f.fileno()).st_size - 1_000_000))
        lines = f.read().split(b"\n")
    for line in reversed(lines):
        if b'"type":"user"' not in line and b'"queued_command"' not in line and b'"type":"last-prompt"' not in line:
            continue
        try:
            e = json.loads(line)
        except ValueError:
            continue
        queued = e.get("attachment") or {}
        if e.get("type") == "user" and (e.get("origin") or {}).get("kind") == "human" and not e.get("isMeta"):
            text = text_of(e)
        elif queued.get("type") == "queued_command" and (queued.get("origin") or {}).get("kind") == "human":
            text = queued.get("prompt")
            if isinstance(text, list):
                text = text_of({"message": {"content": text}})
        else:
            continue
        if text and text.strip():
            try:
                at = datetime.fromisoformat(e.get("timestamp", "").replace("Z", "+00:00")).timestamp()
            except ValueError:
                pass
            break
    else:   # further back than this part of the file: Claude repeats the last one now and then
        found = [json.loads(x).get("lastPrompt") for x in lines if x.startswith(b'{"type":"last-prompt"') and x.endswith(b"}")]
        text = found[-1] if found else ""
    text = re.sub(r"https?://\S+/pull/(\d+)\S*", r"PR \1", text or "")
    text = re.sub(r"https?://(?:www\.)?([^/\s]+)\S*", r"\1", text)
    return plain(text, 80), at


def last_reply(session_id):
    """Claude's latest text, read from the end of the chat file (these can be 50 MB)."""
    paths = glob.glob(CHATS % session_id)
    if not paths:
        return ""
    with open(max(paths, key=os.path.getmtime), "rb") as f:
        f.seek(max(0, os.fstat(f.fileno()).st_size - 1_000_000))
        lines = f.read().split(b"\n")
    for line in reversed(lines):
        if b'"type":"assistant"' in line:
            try:
                e = json.loads(line)
            except ValueError:
                continue
            if not e.get("isSidechain") and text_of(e).strip():
                return text_of(e).strip()
    return ""


def last_touch():
    """When you last moved the mouse or typed with Claude in front, or 0 if it isn't in front."""
    try:
        idle = int(subprocess.run([FRONT], capture_output=True, text=True, timeout=5).stdout)
    except (OSError, ValueError, subprocess.TimeoutExpired):
        return 0
    return time.time() - idle if idle >= 0 else 0


def open_session(before):
    """The Claude Code chat that is open in the app, "" if something else is (from the app's own log)."""
    try:
        with open(APP_LOG, "rb") as f:
            f.seek(max(0, os.fstat(f.fileno()).st_size - 300_000))
            found = re.findall(rb"setFocusedSession: sessionId=(\S+)", f.read())
    except OSError:
        return before
    return before if not found else "" if found[-1] == b"null" else found[-1].decode()


def regular(source, known, log):
    """Regular chats in the same form as collect(). They never stop the page: the app's files can change."""
    try:
        chats = source.get()
        source.failed = False
    except Exception as e:
        if not getattr(source, "failed", False):
            log("regular chats can't be read: %r" % e)
        source.failed = True
        return []
    out = []
    for c in chats:
        sid = "chat-" + c["id"]
        c["foreign"] = not c["here"] and sid not in known   # used elsewhere, e.g. on your phone: never new
        turn = int(c["sent"] if c["here"] else known.get(sid, {}).get("turn") or c["end"])
        since = (c["sent"] if c["running"] else c["end"]) / 1000
        if not c["running"] and time.time() - since > KEEP_S and known.get(sid, {}).get("seen", turn) == turn:
            continue
        out.append((sid, c["title"], "work" if c["running"] else "done", turn, since, c))
    return out


def collect(known):
    """Every chat of the last day, as (id, title, state, turn, since, record)."""
    records = {}
    for path in glob.glob(RECORDS):
        if time.time() - os.path.getmtime(path) < 3 * KEEP_S:
            r = read_json(path)
            if r.get("cliSessionId"):
                records[r["cliSessionId"]] = r
    live = {}
    for path in glob.glob(LIVE):
        s = read_json(path)
        if s.get("sessionId") and s.get("kind") == "interactive" and s.get("cwd") != HERE and alive(s.get("pid")):
            live[s["sessionId"]] = s
    out = []
    for sid in set(live) | set(records):
        s, r = live.get(sid, {}), records.get(sid, {})
        if r.get("isArchived"):
            continue
        old = known.get(sid, {})
        turn = s.get("promptedAt") or old.get("turn") or r.get("latestUserFrameAt")
        if not turn:
            continue   # nothing asked yet
        status = s.get("status")
        state = {"busy": "work", "waiting": "wait"}.get(status, "done")
        if state == "done" and not s:   # the app closed the chat's process meanwhile
            since = old.get("since") if old.get("turn") == turn else r.get("lastTurnEdgeAt") or r.get("lastActivityAt")
        else:
            since = s.get("statusUpdatedAt")
        since = (since or turn) / 1000
        if state == "done" and time.time() - since > (KEEP_S if old.get("seen") == turn or old.get("turn") != turn else UNSEEN_S):
            continue
        out.append((sid, r.get("title") or s.get("name") or "Chat", state, turn, since, r))
    return out


def outcome(record, reply):
    """(needs an answer, one line) for a finished chat."""
    wrap = record.get("turnWrapUp") or {}
    summary = record.get("postTurnSummary") or {}
    if record.get("postTurnSummaryFor") != record.get("lastAssistantUuid"):
        summary = {}   # from an earlier turn
    question = wrap.get("needsUser") or summary.get("needs_action")
    if question:
        return True, plain(question, 110)
    return False, plain(summary.get("status_detail") or wrap.get("description") or reply, 110)


def run(board, log):
    data = read_json(CACHE)
    known = data.setdefault("chats", {})
    sent, sent_at, source, opened = None, 0, claude_chats.Chats(), None
    while True:
        items, changed = [], False
        chats = collect(known) + regular(source, known, log)
        opened = open_session(opened)
        newest = max((c[5].get("opened") or 0 for c in chats), default=0)   # the regular chat you opened last
        touch = None
        for sid, title, state, turn, since, record in chats:
            k = known.setdefault(sid, {})
            if k.get("turn") != turn or k.get("state") != state:
                if state == "work" and k.get("state") not in ("work", "wait"):
                    k["began"] = since
                if state == "done":
                    k["took"] = since - k["began"] if k.get("state") in ("work", "wait") and k.get("began") else 0
                    if k.get("state") in ("work", "wait") and time.time() - since < 120:
                        board.finished.put(k["took"])   # the spending is read again
                k.update(turn=turn, state=state, since=since * 1000)
                changed = True
            item = {"k": "%s:%d" % (sid[:13] if "running" in record else sid[:8], turn), "name": plain(title, 60),
                    "st": state, "since": int(k.get("began", since) if state == "work" else since), "res": "", "pop": 0,
                    "chat": int("running" in record)}
            is_chat = "running" in record
            if state == "work" and is_chat:
                item["res"] = plain(record["prompt"], 80) or "Writing the answer"
            elif state == "work":   # your last message, so you know what it is busy with
                # It is saved a moment after the work starts: until then the one before is still the last.
                # Later an older one is right, as Claude can also start by itself (a finished background task).
                text, at = last_prompt(sid)
                if text and (at >= turn / 1000 - 2 or time.time() - turn / 1000 > 20):
                    k.update(prompt=text, prompt_for=turn)
                item["res"] = k["prompt"] if k.get("prompt_for") == turn and k.get("prompt") else "Reading your message"
            if state == "done":
                if not is_chat and k.get("result_for") != (turn, record.get("lastAssistantUuid"), record.get("postTurnSummaryFor")):
                    k["reply"] = "" if record.get("turnWrapUp") or record.get("postTurnSummary") else last_reply(sid)[:300]
                    k["result_for"] = (turn, record.get("lastAssistantUuid"), record.get("postTurnSummaryFor"))
                needs, item["res"] = (False, plain(record["reply"], 110) or "The answer is ready") if is_chat else outcome(record, k.get("reply"))
                # Seen: you opened the chat after it finished, or it was open and you are back at it
                if k.get("seen") != turn:
                    if is_chat:   # the app notes "opened" also when an answer arrives in the open chat
                        seen = record["opened"] / 1000 > since + BACK_S or record["foreign"]
                        is_open = opened == "" and record["opened"] and record["opened"] == newest
                    else:
                        seen = (record.get("lastFocusedAt") or 0) / 1000 >= since
                        is_open = opened and opened == record.get("sessionId")
                    if not seen and is_open:
                        touch = last_touch() if touch is None else touch
                        seen = touch > since + BACK_S
                    if seen:
                        k["seen"], changed = turn, True
                seen = k.get("seen") == turn
                item["st"] = "ask" if needs else "done" if seen else "new"
                item["pop"] = int(k.get("took", 0) >= POP_S and not seen)
            elif state == "wait":
                item["res"] = "Waiting for your answer"
                item["pop"] = 1
            items.append(item)
        if changed:
            for sid in [s for s, k in known.items() if time.time() - k.get("turn", 0) / 1000 > 7 * KEEP_S]:
                del known[sid]
            save(data)
        order = {"work": 0, "wait": 1, "ask": 2, "new": 3, "done": 4}
        items.sort(key=lambda i: (order[i["st"]], -i["since"]))
        body = json.dumps({"items": items[:12]})
        if body != sent or time.time() - sent_at > RESEND_S:
            if board.post("/sessions", body=body.encode()):
                sent = body
            sent_at = time.time()
        time.sleep(POLL_S)
