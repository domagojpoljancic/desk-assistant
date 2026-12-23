"""Gets the full text for the News page.

Most feeds only send a sentence or nothing. The screen lists the articles that still
lack their text; this reads the article's own page, keeps the paragraphs and sends
them over. No Claude involved, so it costs nothing.
"""
import html.parser
import json
import re
import time
import urllib.parse
import urllib.request

from settings import config

MAX_CHARS = 3400          # the screen stores up to 4096 bytes per text
MIN_CHARS = 250           # less than this is not an article: keep what the feed sent
MAX_BYTES = 3000000
TRIES, RETRY_S = 3, 1800
SITES = config["article_sites"]   # only these are read; include sites a feed forwards to
SKIP = {"script", "style", "nav", "footer", "aside", "form", "header", "noscript", "figure", "button", "svg", "template"}
NOISE = re.compile(r"\{\{|^image source|^p\.s\.|^use ask ai|^resize the artwork|arrow keys|^subscribe|newsletter|cookie|"
                   r"^sign up|^read more|all rights reserved|appeared first on|^on behalf of|, on behalf of|^share\b|^photo:|^by:? .{0,90}staff|^prices are in|charged in your local|^if your organization is interested"
                   + ("|" + config["article_skip"] if config["article_skip"] else ""), re.I)


class Paragraphs(html.parser.HTMLParser):
    def __init__(self):
        super().__init__()
        self.skip, self.inside, self.part, self.all, self.article = 0, 0, None, [], []

    def handle_starttag(self, tag, attrs):
        if tag in SKIP:
            self.skip += 1
        elif tag in ("article", "main"):
            self.inside += 1
        elif tag in ("p", "li") and not self.skip:
            self.part = []

    def handle_endtag(self, tag):
        if tag in SKIP:
            self.skip = max(0, self.skip - 1)
        elif tag in ("article", "main"):
            self.inside = max(0, self.inside - 1)
        elif tag in ("p", "li") and self.part is not None:
            text = " ".join("".join(self.part).replace("(opens in a new window)", "").replace("\u2060", "").split())
            self.part = None
            if len(text) >= 50 and not NOISE.search(text):
                self.all.append(text)
                if self.inside:
                    self.article.append(text)

    def handle_data(self, data):
        if self.part is not None and not self.skip:
            self.part.append(data)


def extract(page, link):
    p = Paragraphs()
    p.feed(page)
    found = p.article if sum(map(len, p.article)) >= MIN_CHARS else p.all
    mark = config["article_starts"].get(urllib.parse.urlparse(link).hostname)
    if mark:   # one page holds several stories: the headline belongs to the first
        starts = [i for i, t in enumerate(found) if t.startswith(mark)]
        if starts:
            found = found[starts[0]:starts[1] if len(starts) > 1 else None]
            found[0] = found[0][len(mark):].strip()
    out, seen, size = [], set(), 0
    for text in found:
        if text[:40] in seen:   # teasers often repeat the first paragraph
            continue
        seen.add(text[:40])
        room = MAX_CHARS - size
        if len(text) > room:
            cut = text[:room].rfind(". ") + 1   # end on a whole sentence
            if cut > 60:
                out.append(text[:cut])
            break
        out.append(text)
        size += len(text) + 1
    return "\n".join(out)


def allowed(link):
    u = urllib.parse.urlparse(link)
    return u.scheme == "https" and u.hostname in SITES


class Redirect(urllib.request.HTTPRedirectHandler):
    """Follows redirects only within the known sites; macOS's Python doesn't know code 308 yet."""
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        if not allowed(newurl):
            raise ValueError("redirected to another site")
        return super().redirect_request(req, fp, 301 if code == 308 else code, msg, headers, newurl)

    http_error_308 = urllib.request.HTTPRedirectHandler.http_error_302


opener = urllib.request.build_opener(Redirect)


def read(link):
    req = urllib.request.Request(link, headers={"User-Agent": "Mozilla/5.0 (compatible; desk-agent/1.0)", "Accept": "text/html"})
    with opener.open(req, timeout=20) as r:
        return extract(r.read(MAX_BYTES).decode("utf-8", "replace"), link)


def run(board, log):
    tried = {}   # link -> (how often, when)
    while True:
        news = board.get("/news/short") or {}
        done = failed = 0
        for link in news.get("links", []):
            n, at = tried.get(link, (0, 0))
            if not allowed(link) or n >= TRIES or time.time() - at < RETRY_S:
                continue
            tried[link] = (n + 1, time.time())
            try:
                text = read(link)
                if len(text) < MIN_CHARS:
                    raise ValueError("only %d characters found" % len(text))
                if board.post("/news/text", body=json.dumps({"link": link, "text": text}).encode()):
                    done += 1
                else:
                    tried[link] = (n, 0)   # the screen was away: not the article's fault
            except (OSError, ValueError) as e:
                failed += 1
                log("no text for %s: %s" % (link, e))
            time.sleep(1)
        if done or failed:
            log("full text for %d articles, %d failed" % (done, failed))
        time.sleep(60)
