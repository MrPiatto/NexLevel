"""What the NexLevel Discord bot says, and when. Nothing here talks to Discord: bot.py does.

It reads the community database (read only), asks the relay which rooms are open and GitHub which version is out.
Each message is a dict: title, text, color, url, image (PNG bytes), fields [(name, value)].
"""
import json
import os
import re
import socket
import sqlite3
import struct
import tempfile
import time
import urllib.request

VIOLET, TEAL, PINK, GOLD = 0x8C5AFF, 0x2FE6CF, 0xFF5FB0, 0xFFC23D
DAY = 86400
RULES_SEEN = 2       # only posts by who accepted the rules that say they can appear here
WAIT = 90            # seconds before a post is told: time to delete it
WATCH = 30 * DAY     # how long a told post is still checked (hidden by the staff, closed, banned)
ROLE_NAMES = {"decorator": "Decorator", "layout": "Layout builder", "playtester": "Playtester", "verifier": "Verifier"}
FORUM_NAMES = {"help": "Help", "feedback": "Feedback", "showoff": "Show off", "offtopic": "Off topic"}
RELEASES = "https://github.com/MrPiatto/NexLevel/releases"

# One each week, on Friday. In turn, then from the start again.
CHALLENGES = [
    ("One colour", "Build a part that uses only one colour and its shades."),
    ("Ten seconds", "Make ten seconds of gameplay that feel complete, with a start and an end."),
    ("Under water", "Build a place that is deep under water."),
    ("No blocks", "Make a part without a single normal block."),
    ("Swap", "One player builds the layout, another one decorates it. No talking until it's done."),
    ("Old school", "Build a part that could have been in the very first version of the game."),
    ("Machine", "Build something that looks like it's moving: gears, pistons, belts."),
    ("Thirty minutes", "Open a room, set a timer and stop when it rings. Show what you have."),
    ("Night city", "Build a city at night with lights that follow the music."),
    ("Two halves", "Two players, one screen: each one decorates half of it in a different style."),
    ("Tiny", "Make a part where everything is small."),
    ("One song", "Pick a drop and sync every jump to it."),
]
QUESTIONS = [
    "What was the first level you ever built?", "Layout first or decoration first?", "Which part of a level takes you the most time?",
    "What's the hardest thing about building with other people?", "Which trigger do you use the most?", "What level made you want to start building?",
    "How many unfinished levels do you have?", "Show the best ten seconds you've built so far.", "What makes a level fun even when it's hard?",
    "How do you pick a song for a level?", "Glow: a little, a lot or none?", "What would you build with five people and one evening?",
    "Which game mode is the hardest to make fun?", "What do you do when you get stuck on a level?", "Which advice would you give to a new builder?",
    "How big was your biggest collab?", "Do you plan a level before building or start and see?", "What should NexLevel add next?",
]

# Who joins the Discord server. {who}: their mention.
WELCOMES = ["Hey {who}, good to have you here!", "{who} just dropped into the editor!", "{who} joined the room. Time to build!",
            "New builder on the server: {who}!", "{who} is here. Who's opening a room?"]


def safe(text, limit=300):
    """Players' text: no formatting, no links that hide where they go, no pings."""
    text = re.sub(r"\s+", " ", str(text or "")).strip()
    text = re.sub(r"([\\*_`~|>\[\]()#<-])", r"\\\1", text).replace("@", "@\u200b")
    return text if len(text) <= limit else text[:limit - 1].rstrip("\\") + "…"


class State:
    """What was already told. A small file, written in one go."""
    def __init__(self, path):
        self.path, self.data = path, {}
        if os.path.exists(path):
            with open(path, encoding="utf-8") as f:
                self.data = json.load(f)
        for key, empty in (("seen", {}), ("told", {}), ("off", []), ("done", {}), ("board", None), ("release", "")):
            self.data.setdefault(key, empty)

    def save(self):
        fd, tmp = tempfile.mkstemp(dir=os.path.dirname(os.path.abspath(self.path)))
        with os.fdopen(fd, "w", encoding="utf-8") as f:
            json.dump(self.data, f)
        os.replace(tmp, self.path)


class Feed:
    KINDS = {"showcase": "showcase", "recruit": "recruit", "forum": "posts"}

    def __init__(self, db_path, state, now=time.time):
        self.db_path, self.state, self.now = db_path, state, now

    def q(self, sql, *args):
        db = sqlite3.connect(f"file:{self.db_path}?mode=ro", uri=True, timeout=5)
        try:
            db.row_factory = sqlite3.Row
            return db.execute(sql, args).fetchall()
        finally:
            db.close()

    def start(self):
        """First time: what is already there is not told again."""
        seen = self.state.data["seen"]
        for kind, table in list(self.KINDS.items()) + [("reports", "reports")]:
            if kind not in seen:
                seen[kind] = self.q(f"SELECT COALESCE(MAX(id), 0) AS n FROM {table}")[0]["n"]

    def image(self, image_id):
        if not image_id:
            return None
        r = self.q("SELECT data FROM images WHERE id=? AND hidden=0 AND status='approved'", image_id)
        return bytes(r[0]["data"]) if r else None

    def rows(self, kind, where, *args):
        extra = " AND p.parent IS NULL" if kind == "forum" else ""
        return self.q(f"""SELECT p.*, a.username, a.banned, a.rules FROM {self.KINDS[kind]} p JOIN accounts a ON a.account_id=p.author
                          WHERE {where}{extra} ORDER BY p.id LIMIT 20""", *args)

    def new(self, kind):
        """Posts to tell now: (id, message). Each one comes out once."""
        out, seen = [], self.state.data["seen"]
        for r in self.rows(kind, "p.id>? AND p.created<=?", seen[kind], int(self.now()) - WAIT):
            seen[kind] = r["id"]
            if not r["hidden"] and not r["banned"] and r["rules"] >= RULES_SEEN and not (kind == "recruit" and r["closed"]):
                out.append((r["id"], getattr(self, "say_" + kind)(r)))
        return out

    def say_showcase(self, r):
        fields = [("Difficulty", safe(r["difficulty"], 80))] if r["difficulty"] else []
        if r["level_id"]:
            fields.append(("Level ID", str(r["level_id"])))
        if r["credits"]:
            fields.append(("Made by", safe(r["credits"], 120)))
        return {"title": safe(r["level_name"], 80), "text": f"New in the Showcase, by **{safe(r['username'], 40)}**", "color": VIOLET,
                "fields": fields, "image": self.image(r["image_id"]), "foot": "Like it in NexLevel: Showcase"}

    def say_recruit(self, r):
        roles = ", ".join(ROLE_NAMES.get(x, x) for x in json.loads(r["roles"]))
        fields = [("Looking for", roles)] + ([("Level", safe(r["info"], 80))] if r["info"] else [])
        return {"title": safe(r["level_name"], 80), "text": f"**{safe(r['username'], 40)}** needs help with a level.\n{safe(r['description'], 400)}",
                "color": TEAL, "fields": fields, "image": self.image(r["image_id"]), "foot": "Apply in NexLevel: Recruit"}

    def say_forum(self, r):
        return {"title": safe(r["title"], 90), "text": f"{safe(r['body'], 400)}\n\n**{safe(r['username'], 40)}** in {FORUM_NAMES.get(r['category'], 'Forum')}",
                "color": PINK, "fields": [], "image": self.image(r["image_id"]), "foot": "Answer in NexLevel: Forum"}

    def gone(self):
        """Told posts that must go: hidden, closed, deleted, or the author is banned. Returns their keys."""
        out, told = [], self.state.data["told"]
        for key, t in list(told.items()):
            if self.now() - t["at"] > WATCH:
                del told[key]
                continue
            kind, i = key.split(":")
            r = self.rows(kind, "p.id=?", int(i))
            if not r or r[0]["hidden"] or r[0]["banned"] or (kind == "recruit" and r[0]["closed"]):
                out.append(key)
        return out

    def staff(self):
        """For the staff channel: that there is something to do, never what was written."""
        seen, out = self.state.data["seen"], []
        new = self.q("SELECT MAX(id) AS last, COUNT(*) AS n FROM reports WHERE id>? AND resolved=0", seen["reports"])[0]
        if new["n"]:
            seen["reports"] = new["last"]
            out.append({"title": f"{new['n']} new report{'s' if new['n'] > 1 else ''} in NexLevel", "text": "Open Staff panel > Reports.", "color": GOLD})
        waiting = self.q("""SELECT (SELECT COUNT(*) FROM images WHERE status='pending' AND hidden=0)
                            + (SELECT COUNT(*) FROM accounts WHERE pic_status='pending') AS n""")[0]["n"]
        if waiting > seen.get("pictures", 0):
            out.append({"title": f"{waiting} picture{'s' if waiting > 1 else ''} to check", "text": "Open Staff panel > Pictures.", "color": GOLD})
        seen["pictures"] = waiting
        return out

    def top(self, limit=3):
        rows = self.q("""SELECT s.level_name, s.level_id, s.image_id, a.username,
                                (SELECT COUNT(*) FROM likes l WHERE l.showcase_id=s.id) AS likes
                         FROM showcase s JOIN accounts a ON a.account_id=s.author
                         WHERE s.hidden=0 AND a.banned=0 AND a.rules>=? AND s.created>? ORDER BY likes DESC, s.id LIMIT ?""",
                      RULES_SEEN, int(self.now()) - 7 * DAY, limit)
        if not rows:
            return None
        lines = [f"**{n}. {safe(r['level_name'], 60)}** by {safe(r['username'], 40)} - {r['likes']} like{'' if r['likes'] == 1 else 's'}"
                 + (f" (ID {r['level_id']})" if r["level_id"] else "") for n, r in enumerate(rows, 1)]
        return {"title": "Most liked levels of the week", "text": "\n".join(lines), "color": GOLD, "image": self.image(rows[0]["image_id"]),
                "foot": "Yours can be here: post it in NexLevel, Showcase"}

    def player(self, name):
        r = self.q("SELECT * FROM accounts WHERE username=? COLLATE NOCASE AND banned=0 AND rules>=?", name.strip()[:20], RULES_SEEN)
        if not r:
            return None
        r = r[0]
        skills = [f"{k.capitalize()} {v}/5" for k, v in sorted(json.loads(r["skills"]).items(), key=lambda x: -x[1]) if v]
        return {"title": safe(r["username"], 40), "text": safe(r["about"], 300) or "No description yet.", "color": VIOLET,
                "fields": ([("Good at", ", ".join(skills[:4]))] if skills else [])
                + [("Rooms hosted", str(r["rooms_hosted"])), ("Objects placed", f"{r['objects_placed']:,}")]}

    def due(self, when):
        """What is planned for this moment (a local datetime): 'question', 'challenge' or 'top'. Each once."""
        plan = {(0, 18): "top", (1, 17): "question", (3, 17): "question", (6, 17): "question", (4, 17): "challenge"}
        what = plan.get((when.weekday(), when.hour))
        mark = when.strftime("%Y-%m-%d")
        if not what or self.state.data["done"].get(what) == mark:
            return None
        self.state.data["done"][what] = mark
        return what

    def question(self):
        n = self.state.data["done"].get("questions", 0)
        self.state.data["done"]["questions"] = n + 1
        return {"title": QUESTIONS[n % len(QUESTIONS)], "text": "", "color": VIOLET}

    def challenge(self, levels):
        n = self.state.data["done"].get("challenges", 0)
        self.state.data["done"]["challenges"] = n + 1
        name, text = CHALLENGES[n % len(CHALLENGES)]
        return {"title": f"Challenge of the week: {name}", "color": PINK,
                "text": f"{text}\n\nBuild it in a NexLevel room, alone or with others, and post a picture in {levels} before next Friday."}


# ---------------------------------------------------------------- relay and GitHub

def relay_ask(kind, body=b"", host="127.0.0.1", port=47800, timeout=4):
    """core/include/nexlevel/core/relay/protocol.hpp: header "NXRL", version 1, kind; all little-endian."""
    with socket.create_connection((host, port), timeout) as s:
        s.sendall(struct.pack("<IBB", 0x4C52584E, 1, kind) + body)
        data = b""
        while len(data) < 64 * 1024:
            part = s.recv(4096)
            if not part:
                break
            data += part
    if len(data) < 6 or struct.unpack("<I", data[:4])[0] != 0x4C52584E:
        raise OSError("bad answer from the relay")
    return data[5], data[6:]


def online(**where):
    """(rooms open, players in rooms, games with the mod open)"""
    kind, body = relay_ask(11, bytes(8), **where)
    if kind != 0x8A or len(body) < 12:
        raise OSError("bad answer from the relay")
    return struct.unpack("<III", body[:12])


def rooms(**where):
    """Rooms that the hosts chose to list. The code stays out: people join from the mod."""
    kind, body = relay_ask(8, **where)
    if kind != 0x87 or len(body) < 2:
        raise OSError("bad answer from the relay")
    out, count = [], struct.unpack("<H", body[:2])[0]
    for i in range(count):
        r = body[2 + i * 52 + 4:2 + (i + 1) * 52]
        if len(r) < 48 or r[0] not in (1, 2):
            continue
        text = lambda a: r[a:a + 21].split(b"\0")[0].decode("ascii", "replace")
        out.append({"private": r[0] == 2, "players": r[1], "max": r[2], "host": text(5), "level": text(26)})
    return out


def board(list_, count):
    lines = [f"{'🔒' if r['private'] else '🟢'} **{safe(r['level'], 30) or 'A level'}** hosted by {safe(r['host'], 24) or 'a player'} - "
             f"{r['players']}/{r['max']}" + (" - ask to join" if r["private"] else "") for r in sorted(list_, key=lambda r: (r["private"], -r["players"]))[:12]]
    if len(list_) > 12:
        lines.append(f"and {len(list_) - 12} more")
    return {"title": "Rooms open now", "color": TEAL, "text": "\n".join(lines) or "No listed rooms right now. Open one and choose Public to be the first.",
            "fields": [("In rooms", str(count[1])), ("With NexLevel open", str(count[2]))], "foot": "Join from the NexLevel menu in the game"}


def latest_release():
    req = urllib.request.Request("https://api.github.com/repos/MrPiatto/NexLevel/releases/latest", headers={"User-Agent": "NexLevel-bot"})
    with urllib.request.urlopen(req, timeout=15) as r:
        d = json.loads(r.read(300_000))
    return {"tag": str(d["tag_name"])[:20], "text": str(d.get("body") or "")[:20_000]}


def say_release(r):
    points = [re.sub(r"^\s*[-*]\s+", "", x).strip() for x in r["text"].splitlines() if re.match(r"\s*[-*]\s+\S", x)]
    text = "\n".join("• " + (p if len(p) < 300 else p[:297] + "...") for p in points[:6]).replace("@", "@\u200b")
    return {"title": f"NexLevel {r['tag'].lstrip('v')} is out", "url": f"{RELEASES}/tag/{r['tag']}", "color": VIOLET,
            "text": (text + "\n\n" if text else "") + f"[Download it]({RELEASES}/latest) or let NexLevel update itself. Save your level and close the room first."}
