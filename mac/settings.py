"""Your choices from config.json (see config.example.json). What isn't in there uses the
values below, so a missing file or line is fine; a file with a typo in it is not."""
import json
import os
import shutil

HERE = os.path.dirname(os.path.abspath(__file__))
DEFAULTS = {
    "display": "dashboard.local",
    "actions": {},            # name of a file in actions/ -> false to switch it off
    "claude_path": "~/.local/bin/claude",
    "claude_model": "claude-haiku-5-5",
    "calendar": {"connector": "mcp__claude_ai_Microsoft_365", "weekdays": [1, 2, 3, 4, 5],
                 "from_hour": 7, "to_hour": 19, "every_minutes": 30},
    "summary": {"from_hour": 7, "topic": "", "reader": "", "prefer": ""},   # no topic: no summary
    "article_sites": [],      # only the text of these sites is read
    "article_starts": {},     # site -> words that begin each story, for pages that hold several
    "article_skip": "",       # paragraphs with this in them are left out (a regular expression)
}


def load():
    try:
        with open(os.path.join(HERE, "config.json")) as f:
            mine = json.load(f)
    except FileNotFoundError:
        mine = {}
    out = {}
    for key, value in DEFAULTS.items():
        out[key] = {**value, **(mine.get(key) or {})} if isinstance(value, dict) else mine.get(key, value)
        if type(out[key]) is not type(value):
            raise ValueError('config.json: "%s" has the wrong kind of value' % key)
    return out


config = load()


def claude_path():
    p = os.path.expanduser(config["claude_path"])
    return p if os.access(p, os.X_OK) else shutil.which("claude") or p
