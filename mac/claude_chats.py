"""Reads your regular Claude chats from what the Claude app keeps on this Mac.

The app saves its chat list and the chats you open in a small database (IndexedDB, in
LevelDB files). Only that is read: nothing is changed, no login is used and nothing is sent
to Claude. The format is internal to the app, so an update can break this; then the regular
chats go missing and everything else keeps working.

How to tell what a chat is doing:
- You send a message: the list gets that moment, written by the app (milliseconds).
- The answer is complete: about 3 seconds later the app saves the chat with its end time.
- The list is loaded again from Claude: its times then come from there (microseconds).
"""
import calendar
import glob
import os
import struct
import time

DB = os.path.expanduser("~/Library/Application Support/Claude/IndexedDB/https_claude.ai_0.indexeddb.leveldb")
LIST_KEY = "react-query-cache".encode("utf-16-be"), "react-query-cache".encode("utf-16-le")
KEEP_S = 3 * 24 * 3600
GIVE_UP_S = 20 * 60       # no end seen for this long: it is not running any more


# ---- LevelDB files: https://github.com/google/leveldb/tree/main/doc ----
def vi(b,i):
    s=r=0
    while True:
        c=b[i]; i+=1; r|=(c&127)<<s; s+=7
        if c<128: return r,i
def snappy(b):
    n,i=vi(b,0); o=bytearray()
    while i<len(b):
        t=b[i]; i+=1; k=t&3
        if k==0:
            l=t>>2
            if l>=60: x=l-59; l=int.from_bytes(b[i:i+x],"little"); i+=x
            o+=b[i:i+l+1]; i+=l+1; continue
        if k==1: l=((t>>2)&7)+4; d=((t>>5)<<8)|b[i]; i+=1
        elif k==2: l=(t>>2)+1; d=b[i]|b[i+1]<<8; i+=2
        else: l=(t>>2)+1; d=int.from_bytes(b[i:i+4],"little"); i+=4
        if d>=l: o+=o[-d:len(o)-d+l]
        else:
            for _ in range(l): o.append(o[-d])
    return bytes(o)
def log(p):
    b=open(p,"rb").read(); i=0; buf=b""
    while i+7<=len(b):
        left=32768-i%32768
        if left<7: i+=left; continue
        ln,t=struct.unpack("<HB",b[i+4:i+7]); d=b[i+7:i+7+ln]; i+=7+ln
        if t==0: break
        buf=d if t in(1,2) else buf+d
        if t in(1,4):
            seq,=struct.unpack("<Q",buf[:8]); j=12
            while j<len(buf):
                k=buf[j]; j+=1; l,j=vi(buf,j); key=buf[j:j+l]; j+=l; v=None
                if k==1: l,j=vi(buf,j); v=buf[j:j+l]; j+=l
                yield key,seq,v; seq+=1
def block(b,off,sz):
    d=b[off:off+sz]; return snappy(d) if b[off+sz]==1 else d
def ents(d):
    n,=struct.unpack("<I",d[-4:]); end=len(d)-4-4*n; i=0; k=b""
    while i<end:
        s,i=vi(d,i); u,i=vi(d,i); v,i=vi(d,i); k=k[:s]+d[i:i+u]; i+=u; yield k,d[i:i+v]; i+=v
def ldb(p):
    b=open(p,"rb").read(); f=b[-48:]; _,i=vi(f,0); _,i=vi(f,i); o,i=vi(f,i); s,i=vi(f,i)
    for _,h in ents(block(b,o,s)):
        o,j=vi(h,0); s,j=vi(h,j)
        for k,v in ents(block(b,o,s)):
            q,=struct.unpack("<Q",k[-8:]); yield k[:-8],q>>8,(v if q&255 else None)
def load():
    """Newest value of every key: older ones are in *.ldb, the latest in *.log."""
    m={}
    for p in glob.glob(DB+"/*.ldb"): 
        for k,s,v in ldb(p):
            if k not in m or m[k][0]<s: m[k]=(s,v)
    for p in glob.glob(DB+"/*.log"):
        for k,s,v in log(p):
            if k not in m or m[k][0]<s: m[k]=(s,v)
    return m


# ---- V8's format for stored values ----
def parse(v):
    _,i=vi(v,0)
    if v[i:i+3]==b"\xff\x11\x02": v=snappy(v[i+3:]); i=0
    elif v[i:i+2]==b"\xff\x11": raise ValueError("blob")
    if v[i]==0xff and v[i+1]>=0x11 and v[i+2]==0xfe: i+=15
    if v[i]==0xff: i+=2
    return R(v,i).val()
class R:
    def __init__(s,b,i): s.b,s.i,s.o=b,i,[]
    def v(s): r,s.i=vi(s.b,s.i); return r
    def d(s): r,=struct.unpack("<d",s.b[s.i:s.i+8]); s.i+=8; return r
    def val(s):
        t=chr(s.b[s.i]); s.i+=1
        if t=="\0": return s.val()
        if t=='"': n=s.v(); r=s.b[s.i:s.i+n].decode("latin1"); s.i+=n; return r
        if t=="c": n=s.v(); r=s.b[s.i:s.i+n].decode("utf-16le","replace"); s.i+=n; return r
        if t=="S": n=s.v(); r=s.b[s.i:s.i+n].decode("utf8","replace"); s.i+=n; return r
        if t=="I": n=s.v(); return (n>>1)^-(n&1)
        if t=="U": return s.v()
        if t in "ND": 
            r=s.d()
            if t=="D": s.o.append(r)
            return r
        if t in "T": return True
        if t=="F": return False
        if t in "0_-": return None
        if t=="^": return s.o[s.v()]
        if t=="o":
            r={}; s.o.append(r)
            while s.b[s.i]!=ord("{"): k=s.val(); r[k]=s.val()
            s.i+=1; s.v(); return r
        if t=="A":
            n=s.v(); r=[]; s.o.append(r)
            for _ in range(n): r.append(s.val())
            while s.b[s.i]!=ord("$"): s.val(); s.val()
            s.i+=1; s.v(); s.v(); return r
        if t=="a":
            n=s.v(); r=[None]*n; s.o.append(r)
            while s.b[s.i]!=ord("@"): k=s.val(); x=s.val(); r[k]=x
            s.i+=1; s.v(); s.v(); return r
        if t==";":
            r={}; s.o.append(r)
            while s.b[s.i]!=ord(":"): k=s.val(); r[str(k)]=s.val()
            s.i+=1; s.v(); return r
        if t=="'":
            r=[]; s.o.append(r)
            while s.b[s.i]!=ord(","): r.append(s.val())
            s.i+=1; s.v(); return r
        raise ValueError("tag %r at %d"%(t,s.i))

def ms(iso):
    """'2026-12-23T15:34:40.637Z' -> (milliseconds since 1970, written by the app itself)"""
    base, _, frac = iso.rstrip("Z").partition(".")
    frac = frac.split("+")[0]
    return calendar.timegm(time.strptime(base[:19], "%Y-%m-%dT%H:%M:%S")) * 1000 + int((frac + "000")[:3]), len(frac) == 3


def words(message):
    parts = message.get("content") or []
    return "\n".join(p.get("text") or "" for p in parts if isinstance(p, dict) and p.get("type") == "text").strip() or message.get("text") or ""


class Chats:
    def __init__(self):
        self.stamp, self.list, self.saved, self.sent = None, [], {}, {}

    def refresh(self):
        stamp = [(f, os.path.getsize(f)) for f in sorted(glob.glob(DB + "/*.l*"))]
        if stamp == self.stamp:
            return
        rows, saved = [], {}
        for key, (seq, v) in load().items():
            if not v:
                continue
            if any(k in key for k in LIST_KEY) and len(v) > 2000:
                try:
                    queries = parse(v)["clientState"]["queries"]
                except (ValueError, KeyError, IndexError, TypeError):
                    continue
                for q in queries:
                    k, data = q.get("queryKey") or [], (q.get("state") or {}).get("data")
                    if k and k[0] == "chat_conversation_list" and isinstance(data, dict) and not (isinstance(k[-1], dict) and k[-1].get("archived")):
                        rows += [x for p in data.get("pages") or [] for x in p.get("data") or []]
            elif b"conversationUuid" in v:
                try:
                    c = parse(v)
                except (ValueError, KeyError, IndexError, TypeError):
                    continue
                s = saved.setdefault(c.get("conversationUuid"), {"end": 0, "opened": 0, "messages": []})
                s["end"] = max(s["end"], c.get("conversationUpdatedAt") or 0)
                s["opened"] = max(s["opened"], c.get("lastOpenedAt") or 0)
                if isinstance(c.get("tree"), dict):
                    s["messages"] = c["tree"].get("chat_messages") or []
        self.list, self.saved, self.stamp = rows, saved, stamp

    def get(self):
        """Chats of the last days: id, title, running, sent and end (ms), opened (ms), used on this Mac, prompt, reply."""
        self.refresh()
        now, out, seen = time.time() * 1000, [], set()
        for x in self.list:
            uid = x.get("uuid")
            if not uid or uid in seen or x.get("is_archived") or x.get("is_temporary") or not x.get("updated_at"):
                continue
            seen.add(uid)
            at, own = ms(x["updated_at"])
            if now - at > KEEP_S * 1000:
                continue
            s = self.saved.get(uid, {"end": 0, "opened": 0, "messages": []})
            if own:
                self.sent[uid] = at
            sent = self.sent.get(uid, 0)
            if s["end"] >= max(sent - 1500, 1):             # the answer is saved
                running, end = False, max(s["end"], at if not own else 0)
            elif sent and (own or at - sent < 3000):   # sent, and no later time from Claude yet
                running, end = now - sent < GIVE_UP_S * 1000, at
            else:
                running, end = False, at
            texts = {m.get("sender"): words(m) for m in s["messages"]}   # the last of each
            out.append({"id": uid, "title": x.get("name") or "New chat", "running": running, "sent": sent or end, "end": end,
                        "opened": s["opened"], "here": bool(sent), "prompt": "" if running else texts.get("human", ""),
                        "reply": texts.get("assistant", "") if s["end"] >= sent else ""})
        return out
