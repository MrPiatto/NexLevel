#!/usr/bin/env python3
"""NexLevel community server: profiles, Recruit, Showcase, Forum, notifications, reports.

Python 3.10+ standard library only (no pip install on the server). One SQLite file.
Players log in with their Geometry Dash account, checked with Argon (argon.globed.dev):
the mod gets an Argon token, this server checks it once and hands out its own session token.

Run:   NEXLEVEL_DB=/var/lib/nexlevel/community.db NEXLEVEL_ADMINS=12345 python3 server.py --port 8090
Put it behind HTTPS (Caddy/nginx): session tokens must never travel in clear text.
"""
from __future__ import annotations

import argparse
import hashlib
import hmac
import json
import os
import re
import secrets
import sqlite3
import base64
import struct
import threading
import time
import unicodedata
import urllib.error
import urllib.parse
import urllib.request
import zlib
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DAY = 86400
RAW = "__raw__"  # handler result key: (bytes, content type) sent as is
MAX_IMAGE = 400 * 1024
SESSION_TTL = 30 * DAY
STAFF_SESSION = 12 * 3600  # staff powers need an account check (Argon) this recent: the mod does it by itself
REQUESTS = (900, 60)  # per account (or address, when not logged in): far above what the mod sends
AUTH_PER_ADDRESS = (60, 600)
RECRUIT_TTL = 14 * DAY
ROLES = ("decorator", "layout", "playtester", "verifier")
LOOKING_FOR = ("building", "deco", "layout", "playtesting", "verifying", "nothing")
SKILLS = ("layout", "deco", "effects", "gameplay", "playtesting", "verifying")
CATEGORIES = ("help", "feedback", "showoff", "offtopic")
FREE_FRAMES = ("none", "violet", "neon")
# Frames an account has to own. "2027": opened NexLevel 2.4.0 or newer by 7 January 2027 (anywhere in the
# world). "creator": given by the owner (Staff panel) to who makes videos about NexLevel.
OWNED_FRAMES = ("2027", "creator", "duo")
# The shop: bought with coins, and coins are only earned (they are never sold). Price by rarity.
RARITY = {"common": 60, "uncommon": 120, "rare": 200, "epic": 350, "legendary": 600}
SHOP_FRAMES = {"common": "mint coral sky lemon rose slate lime ocean peach grape",
               "uncommon": "checker hazard candy film bricks circuit arrows pixel rope keys",
               "rare": "garden lovely starry melody paws blossom flutter bones bubbles thorns",
               "epic": "inferno galaxy glacier toxic storm magma sakura laser reef crystal",
               "legendary": "gold royal angel saturn phoenix blackhole clockwork prism dragon cosmos"}
SHOP = {f: {"kind": "frame", "rarity": r, "price": RARITY[r]} for r, names in SHOP_FRAMES.items() for f in names.split()}
# Colours of the name (everywhere on NexLevel) and of the mouse pointer the others see in a room.
SHOP.update({f"name-{c}": {"kind": "name", "rarity": "uncommon", "price": 150} for c in ("sunset", "aurora", "rose", "sky", "lime", "gold")})
SHOP.update({f"pointer-{c}": {"kind": "pointer", "rarity": "rare", "price": 200} for c in ("ice", "fire", "toxic", "gold", "rose", "violet")})
# What gives coins. Only things this server sees by itself.
EARN = {"friend": 50, "day": 20, "week": 60, "party": 30, "likes": 40, "helped": 15}
TOGETHER = 15 * 60  # seconds in a room with someone
REFERRAL_DAYS = 7  # a friend's code can be used in the first week on NexLevel
PARTY_MINUTES = 60
NEW_YEAR_UNTIL = 1799409600  # 8 January 2027, 12:00 UTC
# Which skill or "looking for" a recruit role is for (notifications).
ROLE_MATCH = {"decorator": ("deco",), "layout": ("layout",), "playtester": ("playtesting",), "verifier": ("verifying",)}
# The community rules, shown by the mod (Rules button, and once before the first post). Change the text
# here; raise RULES_VERSION when everyone has to read and accept them again.
RULES_VERSION = 2  # 2: posts can also appear on Discord and on the website
RULES_REQUIRED = True  # posting needs the rules accepted (the mod shows them)
RULES = [
    ("Be respectful", "No insults, threats, hate or harassment. You can criticise a level without attacking who made it."),
    ("Protect yourself and others", "Never share or ask for real names, addresses, schools, phone numbers, passwords or photos of people."),
    ("Keep it clean", "No sexual, violent or shocking text, pictures, names or links."),
    ("No stealing", "Don't post or copy someone else's level without their permission. Credit everyone who worked on it."),
    ("No spam or scams", "No ads, chains, flooding, or asking for accounts, codes or money."),
    ("Pictures are checked", "The NexLevel staff sees every picture you send, also in private and team chats, and approves it before the others can see it."),
    ("Where your posts appear", "What you post in Recruit, Showcase and the Forum can also appear on the NexLevel Discord server and website. Private and team chats never do."),
    ("Be yourself", "Don't pretend to be someone else, or part of the staff. Don't use another account to get around a ban."),
    ("Report, don't fight", "Use the Report button. The staff looks at every report; false reports on purpose count as breaking the rules."),
    ("What happens if you break them", "A warning, a mute or a ban, depending on how serious it is. Serious cases are banned right away."),
]
# Staff: what each role can do unless the owner changes it. The owners are the accounts in NEXLEVEL_ADMINS.
PERMS = ("reports", "hide", "pictures", "mute", "ban", "pin", "notice", "log")
STAFF_ROLES = {"helper": ("reports", "pictures", "log"), "moderator": ("reports", "hide", "pictures", "mute", "log"), "admin": PERMS}
STAFF_RANK = {"helper": 1, "moderator": 2, "admin": 3, "owner": 9}
TEAM_MAX, TEAMS_PER_ACCOUNT = 20, 10
# Actions per account and window (seconds): anti-spam.
LIMITS = {
    "post": (5, 600), "reply": (20, 600), "recruit": (3, DAY), "apply": (20, DAY),
    "team": (10, DAY), "team_invite": (60, DAY), "team_message": (60, 600),
    "showcase": (5, DAY), "report": (20, DAY), "friend": (60, DAY), "message": (60, 600), "invite": (40, 3600), "search": (120, 3600), "image": (30, DAY), "attachment": (20, DAY), "room": (30, DAY), "objects": (120, 3600), "like": (120, 3600), "profile": (30, 3600), "auth": (10, 600),
    "crash": (6, 3600), "appeal": (3, DAY), "code": (10, 3600), "buy": (60, 3600), "task": (120, 3600),
}
MAX_TASKS = 60
# What mods without one of our keys are told (build_keys). BLOCKED also reaches players who just have an old
# NexLevel, so it says how to get back in; DENIED is for who sends a made-up key.
LOCKED_SINCE = (2, 4, 1)  # first version with a key
BLOCKED = "This version is blocked. Get the official NexLevel on our GitHub. Copies can't use our servers, and attempts are recorded."
DENIED = ("Access denied and recorded. Don't try it again: copies of NexLevel get reported. "
          "If yours is the official one, update it.")
# The Creators column until the owner changes it (Staff panel > Creators).
CREATORS = {"line": "They make videos about NexLevel", "invite": True, "discord": "",
            "creators": [{"name": "KingZac", "handle": "kingzac6374", "account": 0, "pic": 0}]}
# The website until the owner changes it (Staff panel > Website).
SITE_URL = os.environ.get("NEXLEVEL_SITE", "https://nexlevel.forg3studios.online")
SITE = {"open": False, "title": "Build the same level, at the same time.",
        "line": "NexLevel is a free Geometry Dash mod. Open a room, send a code, and your friends are in your editor.",
        "banner": "", "video": "", "online": True, "levels": False}
MAX = {"site_title": 60, "site_line": 160, "banner": 100, "video": 120, "creator": 32, "line": 40, "link": 60, "team_name": 30, "team_role": 20, "note": 300, "dm": 500, "code": 24, "notice": 140, "title": 80, "body": 2000, "about": 300, "level_name": 40, "info": 80, "credits": 120, "message": 300, "reason": 300, "answer": 400, "appeal": 400, "task": 80, "theme": 40}

SCHEMA = """
PRAGMA journal_mode=WAL;
CREATE TABLE IF NOT EXISTS accounts (
    account_id INTEGER PRIMARY KEY, user_id INTEGER, username TEXT NOT NULL, created INTEGER NOT NULL,
    banned INTEGER NOT NULL DEFAULT 0, about TEXT NOT NULL DEFAULT '', looking_for TEXT NOT NULL DEFAULT 'nothing',
    skills TEXT NOT NULL DEFAULT '{}', frame TEXT NOT NULL DEFAULT 'none',
    notify TEXT NOT NULL DEFAULT '{"requests":true,"replies":true,"applications":true}',
    rooms_hosted INTEGER NOT NULL DEFAULT 0, objects_placed INTEGER NOT NULL DEFAULT 0, collabs INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS settings (key TEXT PRIMARY KEY, value TEXT NOT NULL);
CREATE TABLE IF NOT EXISTS intruders (account_id INTEGER NOT NULL, agent TEXT NOT NULL, forged INTEGER NOT NULL,
    tries INTEGER NOT NULL, first INTEGER NOT NULL, last INTEGER NOT NULL, PRIMARY KEY (account_id, agent, forged));
CREATE TABLE IF NOT EXISTS sessions (token_hash TEXT PRIMARY KEY, account_id INTEGER NOT NULL, expires INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS recruit (
    id INTEGER PRIMARY KEY, author INTEGER NOT NULL, level_name TEXT NOT NULL, level_id INTEGER, info TEXT NOT NULL,
    roles TEXT NOT NULL, description TEXT NOT NULL, created INTEGER NOT NULL, closed INTEGER NOT NULL DEFAULT 0,
    hidden INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS applications (
    id INTEGER PRIMARY KEY, recruit_id INTEGER NOT NULL, account_id INTEGER NOT NULL, message TEXT NOT NULL,
    created INTEGER NOT NULL, UNIQUE(recruit_id, account_id));
CREATE TABLE IF NOT EXISTS showcase (
    id INTEGER PRIMARY KEY, author INTEGER NOT NULL, level_name TEXT NOT NULL, level_id INTEGER, difficulty TEXT NOT NULL,
    credits TEXT NOT NULL, made_with_nexlevel INTEGER NOT NULL DEFAULT 0, created INTEGER NOT NULL,
    hidden INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS likes (showcase_id INTEGER NOT NULL, account_id INTEGER NOT NULL, PRIMARY KEY (showcase_id, account_id));
CREATE TABLE IF NOT EXISTS posts (
    id INTEGER PRIMARY KEY, author INTEGER NOT NULL, parent INTEGER, category TEXT, title TEXT, body TEXT NOT NULL,
    created INTEGER NOT NULL, pinned INTEGER NOT NULL DEFAULT 0, hidden INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS reports (
    id INTEGER PRIMARY KEY, reporter INTEGER NOT NULL, kind TEXT NOT NULL, target INTEGER NOT NULL, reason TEXT NOT NULL,
    created INTEGER NOT NULL, resolved INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS notifications (
    id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL, kind TEXT NOT NULL, text TEXT NOT NULL, ref INTEGER,
    created INTEGER NOT NULL, read INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS images (
    id INTEGER PRIMARY KEY, author INTEGER NOT NULL, data BLOB NOT NULL, created INTEGER NOT NULL,
    hidden INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS post_likes (post_id INTEGER NOT NULL, account_id INTEGER NOT NULL, PRIMARY KEY (post_id, account_id));
CREATE TABLE IF NOT EXISTS friend_requests (from_id INTEGER NOT NULL, to_id INTEGER NOT NULL, created INTEGER NOT NULL,
    PRIMARY KEY (from_id, to_id));
CREATE TABLE IF NOT EXISTS friendships (a INTEGER NOT NULL, b INTEGER NOT NULL, since INTEGER NOT NULL, PRIMARY KEY (a, b));
CREATE TABLE IF NOT EXISTS gd_claims (account INTEGER NOT NULL, friend INTEGER NOT NULL, PRIMARY KEY (account, friend));
CREATE TABLE IF NOT EXISTS messages (id INTEGER PRIMARY KEY, from_id INTEGER NOT NULL, to_id INTEGER NOT NULL, body TEXT NOT NULL,
    created INTEGER NOT NULL, read INTEGER NOT NULL DEFAULT 0, hidden INTEGER NOT NULL DEFAULT 0);
CREATE INDEX IF NOT EXISTS idx_messages_pair ON messages(from_id, to_id, id);
CREATE TABLE IF NOT EXISTS invites (id INTEGER PRIMARY KEY, from_id INTEGER NOT NULL, to_id INTEGER NOT NULL, code TEXT NOT NULL,
    level TEXT NOT NULL, created INTEGER NOT NULL, dismissed INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS notices (
    id INTEGER PRIMARY KEY, text TEXT NOT NULL, created INTEGER NOT NULL, expires INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS staff (account_id INTEGER PRIMARY KEY, role TEXT NOT NULL, perms TEXT NOT NULL,
    added_by INTEGER NOT NULL, since INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS staff_log (id INTEGER PRIMARY KEY, staff INTEGER NOT NULL, action TEXT NOT NULL, target INTEGER,
    detail TEXT NOT NULL DEFAULT '', created INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS warnings (id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL, staff INTEGER NOT NULL,
    reason TEXT NOT NULL, created INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS teams (id INTEGER PRIMARY KEY, name TEXT NOT NULL, owner INTEGER NOT NULL, created INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS team_members (team_id INTEGER NOT NULL, account_id INTEGER NOT NULL, role TEXT NOT NULL DEFAULT '',
    joined INTEGER NOT NULL DEFAULT 0, invited_by INTEGER, last_read INTEGER NOT NULL DEFAULT 0, PRIMARY KEY (team_id, account_id));
CREATE TABLE IF NOT EXISTS team_messages (id INTEGER PRIMARY KEY, team_id INTEGER NOT NULL, from_id INTEGER NOT NULL,
    body TEXT NOT NULL, created INTEGER NOT NULL, hidden INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS appeals (id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL, text TEXT NOT NULL, created INTEGER NOT NULL,
    status TEXT NOT NULL DEFAULT 'open', staff INTEGER, answer TEXT NOT NULL DEFAULT '', closed INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS crashes (id INTEGER PRIMARY KEY, sig TEXT NOT NULL, title TEXT NOT NULL, version TEXT NOT NULL, doing TEXT NOT NULL,
    nexlevel INTEGER NOT NULL, text TEXT NOT NULL, account_id INTEGER NOT NULL DEFAULT 0, created INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS crash_state (sig TEXT PRIMARY KEY, fixed INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS coins (id INTEGER PRIMARY KEY, account_id INTEGER NOT NULL, amount INTEGER NOT NULL, kind TEXT NOT NULL,
    key TEXT NOT NULL, detail TEXT NOT NULL DEFAULT '', staff INTEGER NOT NULL DEFAULT 0, created INTEGER NOT NULL, UNIQUE(account_id, key));
CREATE TABLE IF NOT EXISTS owned (account_id INTEGER NOT NULL, item TEXT NOT NULL, created INTEGER NOT NULL, PRIMARY KEY (account_id, item));
CREATE TABLE IF NOT EXISTS together (day TEXT NOT NULL, a INTEGER NOT NULL, b INTEGER NOT NULL, seconds INTEGER NOT NULL, PRIMARY KEY (day, a, b));
CREATE TABLE IF NOT EXISTS referrals (friend INTEGER PRIMARY KEY, by_id INTEGER NOT NULL, created INTEGER NOT NULL,
    seconds INTEGER NOT NULL DEFAULT 0, done INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS parties (id INTEGER PRIMARY KEY, theme TEXT NOT NULL, starts INTEGER NOT NULL, cancelled INTEGER NOT NULL DEFAULT 0);
CREATE TABLE IF NOT EXISTS party_going (party_id INTEGER NOT NULL, account_id INTEGER NOT NULL, seconds INTEGER NOT NULL DEFAULT 0,
    reminded INTEGER NOT NULL DEFAULT 0, PRIMARY KEY (party_id, account_id));
CREATE TABLE IF NOT EXISTS team_tasks (id INTEGER PRIMARY KEY, team_id INTEGER NOT NULL, text TEXT NOT NULL, who INTEGER NOT NULL DEFAULT 0,
    done INTEGER NOT NULL DEFAULT 0, by_id INTEGER NOT NULL, created INTEGER NOT NULL);
CREATE TABLE IF NOT EXISTS daily (day TEXT NOT NULL, account_id INTEGER NOT NULL, PRIMARY KEY (day, account_id));
CREATE INDEX IF NOT EXISTS idx_crashes_sig ON crashes(sig, id);
CREATE INDEX IF NOT EXISTS idx_reports_target ON reports(kind, target);
CREATE INDEX IF NOT EXISTS idx_team_messages ON team_messages(team_id, id);
CREATE INDEX IF NOT EXISTS idx_team_members ON team_members(account_id);
CREATE INDEX IF NOT EXISTS idx_posts_parent ON posts(parent, id);
CREATE INDEX IF NOT EXISTS idx_notif_account ON notifications(account_id, id);
"""


class ApiError(Exception):
    def __init__(self, status: int, message: str, code: str = ""):
        super().__init__(message)
        self.code = code  # for the mod: "rules" = show the rules to accept
        self.status = status
        self.message = message


# ---------------------------------------------------------------- helpers

def now() -> int:
    return int(time.time())


def clean_avatar(a):
    """Profile picture: the first letter, or the player's GD icon (cube ID + colour indexes)."""
    if isinstance(a, dict) and a.get("type") == "image":
        return {"type": "image"}  # the uploaded picture (shown once approved)
    if not isinstance(a, dict) or a.get("type") != "icon":
        return {"type": "letter"}
    def num(key, lo, hi, default):
        v = a.get(key, default)
        if not isinstance(v, int) or not lo <= v <= hi:
            raise ApiError(400, "Bad picture")
        return v
    return {"type": "icon", "icon": num("icon", 1, 2000, 1), "c1": num("c1", 0, 200, 0), "c2": num("c2", 0, 200, 3),
            "glow": num("glow", -1, 200, -1)}


def hash_token(token: str) -> str:
    return hashlib.sha256(token.encode()).hexdigest()


def clean_text(value, field: str, required: bool = True) -> str:
    """Trimmed, no control characters, within the field's length limit."""
    if value is None:
        value = ""
    if not isinstance(value, str):
        raise ApiError(400, f"{field} must be text")
    value = "".join(ch for ch in value if ch in "\n" or unicodedata.category(ch)[0] != "C").strip()
    if required and not value:
        raise ApiError(400, f"{field} is empty")
    if len(value) > MAX.get(field, 200):
        raise ApiError(400, f"{field} is too long (max {MAX.get(field, 200)})")
    return value


def clean_png(value, max_w: int, max_h: int, max_bytes: int) -> bytes:
    """A real PNG, rebuilt with only its picture data: nothing hidden in it reaches the other players' games."""
    try:
        data = base64.b64decode(value or "", validate=True)
    except (ValueError, TypeError):
        raise ApiError(400, "Bad picture")
    if len(data) > max_bytes or data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ApiError(400, "Bad picture")
    chunks, pos = [], 8
    while pos + 12 <= len(data) and (not chunks or chunks[-1][0] != b"IEND"):
        size, kind = struct.unpack(">I4s", data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        if len(body) != size or data[pos + 8 + size:pos + 12 + size] != struct.pack(">I", zlib.crc32(kind + body)):
            raise ApiError(400, "Bad picture")
        if kind in (b"IHDR", b"PLTE", b"tRNS", b"IDAT", b"IEND"):
            chunks.append((kind, body))
        elif not kind[0] & 32:
            raise ApiError(400, "Bad picture")
        pos += 12 + size
    kinds = [k for k, _ in chunks]
    if not kinds or kinds[0] != b"IHDR" or kinds[-1] != b"IEND" or kinds.count(b"IHDR") != 1 or len(chunks[0][1]) != 13:
        raise ApiError(400, "Bad picture")
    width, height, depth, color, _, _, interlace = struct.unpack(">IIBBBBB", chunks[0][1])
    if not (16 <= width <= max_w and 16 <= height <= max_h):
        raise ApiError(400, "Picture too big")
    channels = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}.get(color)
    if depth != 8 or not channels or interlace:
        raise ApiError(400, "Bad picture")
    if color in (2, 6):  # these don't use a palette (the game writes one with random bytes)
        chunks = [c for c in chunks if c[0] != b"PLTE"]
    full = (width * channels + 1) * height
    try:
        pixels = zlib.decompressobj().decompress(b"".join(b for k, b in chunks if k == b"IDAT"), full + 1)
    except zlib.error:
        raise ApiError(400, "Bad picture")
    if len(pixels) != full:
        raise ApiError(400, "Bad picture")
    return data[:8] + b"".join(struct.pack(">I", len(b)) + k + b + struct.pack(">I", zlib.crc32(k + b)) for k, b in chunks)


class WordFilter:
    """Blocks posts with listed words (one per line in a file), also when written with symbols or spaces."""

    LEET = str.maketrans({"0": "o", "1": "i", "3": "e", "4": "a", "5": "s", "7": "t", "@": "a", "$": "s", "!": "i"})

    def __init__(self, words):
        self.words = [w for w in (self.norm(w) for w in words) if w]

    @classmethod
    def from_file(cls, path):
        if not path or not os.path.exists(path):
            return cls([])
        with open(path, encoding="utf-8") as f:
            return cls(line.strip() for line in f if line.strip() and not line.startswith("#"))

    def norm(self, text: str) -> str:
        text = unicodedata.normalize("NFKD", text.lower()).translate(self.LEET)
        return re.sub(r"[^a-z0-9]", "", text)

    def blocked(self, *texts) -> bool:
        joined = self.norm(" ".join(t for t in texts if t))
        return any(w in joined for w in self.words)


def argon_check(account_id: int, user_id: int, username: str, token: str):
    """Argon v2 (GD 2.2091): the token is valid and belongs to this account (the token's own account
    data is the truth, not what the client says)."""
    req = urllib.request.Request("https://argon.globed.dev/v2/token/validate", method="POST",
                                 data=json.dumps({"token": token}).encode(),
                                 headers={"User-Agent": "NexLevel-community/1", "Content-Type": "application/json"})
    try:
        with urllib.request.urlopen(req, timeout=8) as resp:
            if resp.status != 200:
                return False
            data = json.loads(resp.read().decode())
    except urllib.error.HTTPError as e:
        if e.code in (400, 401, 403):
            return False
        raise ApiError(503, "Could not reach the account check, try again")
    except Exception:
        raise ApiError(503, "Could not reach the account check, try again")
    acc = data.get("account_data") or {}
    if not data.get("valid") or int(acc.get("account_id", -1)) != account_id:
        return False
    return acc  # the real user ID and username, from the token


# ---------------------------------------------------------------- the service

class Community:
    def __init__(self, db_path: str, admins=(), words=(), verify=argon_check, build_keys=()):
        self.db = sqlite3.connect(db_path, check_same_thread=False, isolation_level=None)
        self.db.row_factory = sqlite3.Row
        self.db.executescript(SCHEMA)
        for sql in ("ALTER TABLE recruit ADD COLUMN image_id INTEGER",  # added after the first release
                    "ALTER TABLE showcase ADD COLUMN image_id INTEGER",
                    "ALTER TABLE accounts ADD COLUMN avatar TEXT NOT NULL DEFAULT '{}'",
                    "ALTER TABLE accounts ADD COLUMN pic_id INTEGER",
                    "ALTER TABLE accounts ADD COLUMN pic_status TEXT NOT NULL DEFAULT ''",
                    "ALTER TABLE accounts ADD COLUMN pic_blocked INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE images ADD COLUMN kind TEXT NOT NULL DEFAULT 'level'",
                    "ALTER TABLE posts ADD COLUMN reply_to INTEGER",
                    # pictures sent in chats and the forum: draft (uploaded) -> pending (sent) -> approved / rejected
                    "ALTER TABLE images ADD COLUMN status TEXT NOT NULL DEFAULT 'approved'",
                    "ALTER TABLE posts ADD COLUMN image_id INTEGER",
                    "ALTER TABLE messages ADD COLUMN image_id INTEGER",
                    "ALTER TABLE team_messages ADD COLUMN image_id INTEGER",
                    "ALTER TABLE accounts ADD COLUMN rules INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE accounts ADD COLUMN banned_until INTEGER NOT NULL DEFAULT 0",  # 0: for good
                    "ALTER TABLE accounts ADD COLUMN muted_until INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE accounts ADD COLUMN staff_note TEXT NOT NULL DEFAULT ''",
                    "ALTER TABLE sessions ADD COLUMN created INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE sessions ADD COLUMN build INTEGER NOT NULL DEFAULT 0",  # 1: opened by an official build
                    "ALTER TABLE accounts ADD COLUMN frames TEXT NOT NULL DEFAULT '[]'",
                    "ALTER TABLE recruit ADD COLUMN team_id INTEGER",  # made when the first applicant is accepted
                    "ALTER TABLE applications ADD COLUMN role TEXT NOT NULL DEFAULT ''",
                    "ALTER TABLE applications ADD COLUMN declined INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE reports ADD COLUMN claimed INTEGER NOT NULL DEFAULT 0",  # who of the staff is on it
                    "ALTER TABLE reports ADD COLUMN outcome TEXT NOT NULL DEFAULT ''",  # right, wrong
                    "ALTER TABLE reports ADD COLUMN closed INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE reports ADD COLUMN closed_by INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE accounts ADD COLUMN coins INTEGER NOT NULL DEFAULT 0",
                    "ALTER TABLE accounts ADD COLUMN code TEXT NOT NULL DEFAULT ''",
                    "ALTER TABLE accounts ADD COLUMN name_color TEXT NOT NULL DEFAULT ''",
                    "ALTER TABLE accounts ADD COLUMN pointer TEXT NOT NULL DEFAULT ''",
                    "ALTER TABLE posts ADD COLUMN helped INTEGER NOT NULL DEFAULT 0"):
            try:
                self.db.execute(sql)
            except sqlite3.OperationalError:
                pass
        self.lock = threading.Lock()
        self.request = threading.local()  # about the request being answered (one thread each)
        self.admins = {int(a) for a in admins}
        self.filter = WordFilter(words)
        self.verify = verify
        self.build_keys = tuple(build_keys)  # official builds only; empty: any mod may log in
        self.nonces: dict[str, float] = {}  # login questions not answered yet -> when they run out
        self.hits: dict[tuple[int, str], list[float]] = {}
        self.pairs: dict[tuple[int, int], int] = {}  # two players in the same room -> last time it was seen
        self.presence: dict[int, dict] = {}  # account -> {"status", "level", "code", "at"} (memory only)

    # -- plumbing
    def q(self, sql, *args):
        with self.lock:
            return self.db.execute(sql, args).fetchall()

    def one(self, sql, *args):
        rows = self.q(sql, *args)
        return rows[0] if rows else None

    def run(self, sql, *args) -> int:
        with self.lock:
            cur = self.db.execute(sql, args)
            return cur.lastrowid

    def limit(self, account_id, action: str, rule=None):
        count, window = rule or LIMITS[action]
        key = (account_id, action)
        t = time.time()
        with self.lock:
            if len(self.hits) > 20000:  # forget who has been quiet for a day
                self.hits = {k: v for k, v in self.hits.items() if v and t - v[-1] < DAY}
            recent = [x for x in self.hits.get(key, []) if t - x < window]
            if len(recent) >= count:
                raise ApiError(429, "Slow down a little and try again later")
            recent.append(t)
            self.hits[key] = recent

    def check_words(self, *texts):
        if self.filter.blocked(*texts):
            raise ApiError(400, "Your text contains words that aren't allowed")

    def account(self, account_id: int):
        acc = self.one("SELECT * FROM accounts WHERE account_id=?", account_id)
        if acc and acc["banned"] and 0 < acc["banned_until"] <= now():  # a ban with an end: over
            self.unban(account_id)
            acc = self.one("SELECT * FROM accounts WHERE account_id=?", account_id)
        return acc

    def badges(self, account_id: int):
        if account_id in self.admins:
            return ["dev"]
        return ["staff"] if self.staff_role(account_id) else []

    # -- staff roles
    def staff_role(self, account_id: int) -> str:
        if account_id in self.admins:
            return "owner"
        r = self.one("SELECT role FROM staff WHERE account_id=?", account_id)
        return r["role"] if r else ""

    def staff_perms(self, account_id: int):
        if account_id in self.admins:
            return list(PERMS)
        r = self.one("SELECT perms FROM staff WHERE account_id=?", account_id)
        return [x for x in json.loads(r["perms"]) if x in PERMS] if r else []

    def rank(self, account_id: int) -> int:
        return STAFF_RANK.get(self.staff_role(account_id), 0)

    def can(self, me: int, perm: str) -> bool:
        # a session that is too old (or was copied from an old file) has no staff powers
        return perm in self.staff_perms(me) and getattr(self.request, "fresh", True)

    def need(self, me: int, perm: str):
        if not self.can(me, perm):
            raise ApiError(403, "You don't have this staff permission" if self.staff_role(me) else "Staff only")

    def above(self, me: int, target: int):
        """Nobody acts on someone with the same or a higher role."""
        if target in self.admins:
            raise ApiError(400, "Nobody can do this to the owner")
        if target != me and self.rank(target) >= self.rank(me):
            raise ApiError(403, "They have the same or a higher role than you")

    def log(self, me: int, action: str, target=None, detail: str = ""):
        self.run("INSERT INTO staff_log(staff, action, target, detail, created) VALUES (?,?,?,?,?)", me, action, target, detail[:200], now())

    def can_write(self, me: int):
        acc = self.account(me)
        # Versions before 2.2.0 have no screen for the rules: they can write as before.
        if RULES_REQUIRED and getattr(self.request, "shows_rules", False) and acc["rules"] < RULES_VERSION:
            raise ApiError(403, "Read and accept the community rules first", "rules")
        until = acc["muted_until"]
        if until > now():
            minutes = max(1, (until - now() + 59) // 60)
            left = f"{minutes} min" if minutes < 120 else f"{minutes // 60} h" if minutes < 2880 else f"{minutes // 1440} days"
            raise ApiError(403, f"The staff muted you. You can write again in {left}")

    def unban(self, target: int):
        self.run("UPDATE accounts SET banned=0, banned_until=0 WHERE account_id=?", target)
        for table in ("posts", "recruit", "showcase"):  # what the ban hid (2) comes back, not what staff hid (1)
            self.run(f"UPDATE {table} SET hidden=0 WHERE author=? AND hidden=2", target)

    def avatar_of(self, account_id: int):
        """What others see: the picture, plus what they wear from the shop (frame, colour of the name and of the pointer)."""
        r = self.one("SELECT avatar, pic_id, pic_status, frame, name_color, pointer FROM accounts WHERE account_id=?", account_id)
        if not r:
            return {}
        worn = {k: v for k, v in (("frame", r["frame"] if r["frame"] != "none" else ""), ("name", r["name_color"]), ("pointer", r["pointer"])) if v}
        return dict(self.picture_of(r, account_id), **worn)

    def picture_of(self, r, account_id: int):
        """The letter, the GD icon, or the uploaded picture once staff approved it."""
        try:
            avatar = json.loads(r["avatar"] or "{}")
        except (TypeError, ValueError):
            avatar = {}
        if avatar.get("type") == "image":
            if r["pic_status"] == "approved" and r["pic_id"]:
                return {"type": "image", "image_id": r["pic_id"]}
            if r["pic_status"] == "pending" and r["pic_id"] and self.viewer() == account_id:
                return {"type": "image", "image_id": r["pic_id"]}  # your own, while the staff checks it
            return {"type": "letter"}
        return avatar

    def viewer(self) -> int:
        """Who sent the request being answered (0: not logged in)."""
        if getattr(self.request, "viewer", None) is None:
            try:
                self.request.viewer = self.who(getattr(self.request, "headers", {}))
            except ApiError:
                self.request.viewer = 0
        return self.request.viewer

    def account_named(self, params):
        """The account with this exact GD name (pictures in the list of public rooms)."""
        r = self.one("SELECT account_id FROM accounts WHERE username=? COLLATE NOCASE AND banned=0", (params.get("name") or "").strip()[:20])
        if not r:
            raise ApiError(404, "Nobody on NexLevel has this name")
        return {"account_id": r["account_id"]}

    def name_of(self, account_id: int) -> str:
        row = self.account(account_id)
        return row["username"] if row else "?"

    def notify(self, account_id: int, kind: str, text: str, ref=None, pref=None):
        acc = self.account(account_id)
        if not acc or acc["banned"]:
            return
        if pref and not json.loads(acc["notify"]).get(pref, True):
            return
        self.run("INSERT INTO notifications(account_id, kind, text, ref, created) VALUES (?,?,?,?,?)",
                 account_id, kind, text, ref, now())

    # -- auth
    def challenge(self):
        """A random number the mod answers with its build key at login: good once, for five minutes."""
        nonce, t = secrets.token_hex(16), time.time()
        with self.lock:
            if len(self.nonces) >= 20000:
                self.nonces = {n: end for n, end in self.nonces.items() if end > t}
            if len(self.nonces) >= 20000:
                raise ApiError(503, "Try again in a few minutes")
            self.nonces[nonce] = t + 300
        return {"nonce": nonce}

    def official(self, body, account_id: int, token: str) -> bool:
        """The login comes from a build that has one of our keys (core/src/relay/build_key.cpp)."""
        nonce, proof = str(body.get("nonce") or ""), str(body.get("proof") or "")
        with self.lock:
            end = self.nonces.pop(nonce, 0)
        if end < time.time():
            return False
        data = b"nexlevel-login-1\0" + bytes.fromhex(nonce) + f"{account_id}:{token}".encode()
        ok = False
        for key in self.build_keys:
            ok |= hmac.compare_digest(hashlib.blake2b(data, key=key, digest_size=16).hexdigest().encode(), proof.encode())
        return ok

    def intruder(self, account_id: int, forged: bool):
        """Counts refused logins for 90 days. The account is only what the mod said, not checked: never ban on this alone."""
        agent = re.sub(r"[^\w.\-/ ]", "", str(self.request.headers.get("User-Agent") or ""))[:40]
        if self.one("SELECT COUNT(*) AS n FROM intruders")["n"] >= 20000:
            return
        self.run("""INSERT INTO intruders VALUES (?,?,?,1,?,?)
                    ON CONFLICT(account_id, agent, forged) DO UPDATE SET tries=tries+1, last=excluded.last""",
                 account_id, agent, int(forged), now(), now())
        self.run("DELETE FROM intruders WHERE last<?", now() - 90 * DAY)

    def auth(self, body):
        try:
            account_id, user_id = int(body["account_id"]), int(body["user_id"])
            username, token = str(body["username"])[:20], str(body["argon_token"])
        except (KeyError, ValueError, TypeError):
            raise ApiError(400, "Missing account data")
        if account_id <= 0:
            raise ApiError(400, "Log in to your Geometry Dash account first")
        official = self.official(body, account_id, token)
        if self.build_keys and not official:
            forged = bool(str(body.get("proof") or "").strip("0"))
            self.intruder(account_id, forged)
            raise ApiError(403, DENIED if forged else BLOCKED, "denied" if forged else "update")
        checked = self.verify(account_id, user_id, username, token)
        if not checked:
            raise ApiError(401, "Your Geometry Dash account could not be verified")
        self.limit(account_id, "auth")  # after the check: nobody can use up someone else's logins
        if isinstance(checked, dict):  # trust the token's data over the client's
            username = str(checked.get("username") or username)[:20]
            user_id = int(checked.get("user_id") or user_id)
        acc = self.account(account_id)
        if acc and acc["banned"]:
            raise ApiError(403, "This account is banned from the NexLevel community")
        if acc:
            self.run("UPDATE accounts SET username=?, user_id=? WHERE account_id=?", username, user_id, account_id)
        else:
            self.run("INSERT INTO accounts(account_id, user_id, username, created) VALUES (?,?,?,?)",
                     account_id, user_id, username, now())
        session = secrets.token_urlsafe(32)
        if self.staff_role(account_id):  # one session at a time: a copied one stops working at the next login
            self.run("DELETE FROM sessions WHERE account_id=?", account_id)
        self.run("INSERT INTO sessions(token_hash, account_id, expires, created, build) VALUES (?,?,?,?,?)",
                 hash_token(session), account_id, now() + SESSION_TTL, now(), int(official))
        self.request.viewer, self.request.fresh = account_id, True
        self.run("DELETE FROM sessions WHERE expires < ?", now())
        return {"session": session, "expires_in": SESSION_TTL, "profile": self.me(account_id)}

    def who(self, headers) -> int:
        auth = headers.get("Authorization", "")
        if not auth.startswith("Bearer "):
            raise ApiError(401, "Log in first")
        row = self.one("SELECT account_id, expires, created, build FROM sessions WHERE token_hash=?", hash_token(auth[7:].strip()))
        if not row or row["expires"] < now():
            raise ApiError(401, "Session expired, log in again")
        if self.build_keys and not row["build"]:  # opened before the lock, or by another mod: log in again
            raise ApiError(401, "Session expired, log in again")
        acc = self.account(row["account_id"])
        if not acc or acc["banned"]:
            raise ApiError(403, "This account is banned from the NexLevel community")
        self.request.fresh = row["created"] > now() - STAFF_SESSION
        return row["account_id"]

    def staff_gate(self, method: str, path: str, headers):
        """Before every /v1/admin request: staff only, with a recent account check. Who tries without being staff is noted."""
        me = self.who(headers)
        if not self.staff_role(me):
            if not self.one("SELECT 1 FROM staff_log WHERE staff=? AND action='refused' AND created>?", me, now() - DAY):
                self.log(me, "refused", None, f"not staff, tried {method} {path}")
            raise ApiError(403, "Staff only")
        if not self.request.fresh:
            raise ApiError(401, "Checking your account again, try in a few seconds")

    # -- profiles
    def profile_for(self, account_id: int, headers):
        """Someone's profile as this viewer sees it: friends also see if they're online."""
        p = self.profile(account_id)
        try:
            viewer = self.who(headers)
        except ApiError:
            return p
        p["self"] = viewer == account_id
        p["friend"] = self.are_friends(viewer, account_id)
        p["requested"] = bool(self.one("SELECT 1 FROM friend_requests WHERE from_id=? AND to_id=?", viewer, account_id))
        if p["friend"] or p["self"]:
            on = self.online(account_id)
            p["status"], p["level"] = (on["status"], on["level"]) if on else ("offline", "")
        return p

    def profile(self, account_id: int):
        acc = self.account(account_id)
        if not acc or acc["banned"]:
            raise ApiError(404, "No NexLevel profile for this account")
        works = self.q("SELECT id, level_name, level_id, difficulty, image_id FROM showcase WHERE author=? AND hidden=0 ORDER BY id DESC LIMIT 6",
                       account_id)
        return {
            "account_id": account_id, "username": acc["username"], "badges": self.badges(account_id),
            "about": acc["about"], "looking_for": acc["looking_for"], "skills": json.loads(acc["skills"]),
            "frame": acc["frame"], "avatar": self.avatar_of(account_id),
            "stats": {"rooms_hosted": acc["rooms_hosted"], "objects_placed": acc["objects_placed"], "collabs": acc["collabs"],
                      "likes": self.one("""SELECT (SELECT COUNT(*) FROM likes l JOIN showcase s ON s.id=l.showcase_id WHERE s.author=? AND s.hidden=0)
                                           + (SELECT COUNT(*) FROM post_likes l JOIN posts p ON p.id=l.post_id WHERE p.author=? AND p.hidden=0) AS n""",
                                        account_id, account_id)["n"]},
            "since": acc["created"],
            "works": [dict(w) for w in works],
        }

    def update_profile(self, me: int, body):
        self.limit(me, "profile")
        acc = self.account(me)
        about = clean_text(body.get("about", acc["about"]), "about", required=False)
        if about != acc["about"]:
            self.can_write(me)
        self.check_words(about)
        looking = body.get("looking_for", acc["looking_for"])
        if looking not in LOOKING_FOR:
            raise ApiError(400, "Unknown 'looking for' value")
        skills = body.get("skills", json.loads(acc["skills"]))
        if not isinstance(skills, dict) or any(k not in SKILLS or not isinstance(v, int) or not 0 <= v <= 5 for k, v in skills.items()):
            raise ApiError(400, "Skills are a level from 0 to 5 for: " + ", ".join(SKILLS))
        frame = body.get("frame", acc["frame"])
        if frame not in FREE_FRAMES and frame not in self.frames_of(acc):
            raise ApiError(403, "This frame isn't available yet")
        avatar = body.get("avatar", json.loads(acc["avatar"] or "{}"))
        avatar = clean_avatar(avatar)
        worn = {}
        for field, kind in (("name_color", "name"), ("pointer", "pointer")):
            worn[field] = str(body.get(field, acc[field]) or "")
            if worn[field] and not self.owns(me, worn[field], kind):
                raise ApiError(403, "You don't have this yet: it's in the shop")
        notify = body.get("notify", json.loads(acc["notify"]))
        if not isinstance(notify, dict) or any(k not in ("requests", "replies", "applications") or not isinstance(v, bool) for k, v in notify.items()):
            raise ApiError(400, "Bad notification settings")
        self.run("UPDATE accounts SET about=?, looking_for=?, skills=?, frame=?, notify=?, avatar=?, name_color=?, pointer=? WHERE account_id=?",
                 about, looking, json.dumps({k: v for k, v in skills.items() if v > 0}), frame, json.dumps(notify), json.dumps(avatar), worn["name_color"], worn["pointer"], me)
        return self.profile(me)

    def frames_of(self, acc):
        bought = [r["item"] for r in self.q("SELECT item FROM owned WHERE account_id=? ORDER BY created", acc["account_id"])]
        return [f for f in json.loads(acc["frames"] or "[]") if f in OWNED_FRAMES] + [f for f in bought if SHOP.get(f, {}).get("kind") == "frame"]

    def give_frame(self, account_id: int, frame: str, on: bool = True):
        """Adds (or takes back) a frame; someone who was wearing it goes back to none."""
        acc = self.account(account_id)
        frames = [f for f in json.loads(acc["frames"] or "[]") if f != frame] + ([frame] if on else [])
        self.run("UPDATE accounts SET frames=? WHERE account_id=?", json.dumps(frames), account_id)
        if not on:
            self.run("UPDATE accounts SET frame='none' WHERE account_id=? AND frame=?", account_id, frame)

    def mod_version(self):
        m = re.match(r"NexLevel-mod/v?(\d+)\.(\d+)\.(\d+)", str(getattr(self.request, "headers", {}).get("User-Agent") or ""))
        return tuple(int(x) for x in m.groups()) if m else (0, 0, 0)

    def activity(self, me: int, body):
        """Profile stats, sent by the mod: a room hosted / joined, objects placed (rate limited, capped)."""
        kind = body.get("kind")
        if kind in ("room_hosted", "collab"):
            self.limit(me, "room")
            col = "rooms_hosted" if kind == "room_hosted" else "collabs"
            self.run(f"UPDATE accounts SET {col}={col}+1 WHERE account_id=?", me)
        elif kind == "objects":
            self.limit(me, "objects")
            try:
                n = int(body.get("count", 0))
            except (TypeError, ValueError):
                raise ApiError(400, "Bad count")
            self.run("UPDATE accounts SET objects_placed=objects_placed+? WHERE account_id=?", max(0, min(n, 5000)), me)
        else:
            raise ApiError(400, "Bad activity")
        return {"ok": True}

    # -- recruit
    def recruit_list(self, params, headers=None):
        role = params.get("role")
        try:  # which ones the viewer applied to (when logged in)
            applied = {a["recruit_id"] for a in self.q("SELECT recruit_id FROM applications WHERE account_id=?", self.who(headers or {}))}
        except ApiError:
            applied = set()
        rows = self.q("SELECT * FROM recruit WHERE closed=0 AND hidden=0 AND created>? ORDER BY id DESC LIMIT 50",
                      now() - RECRUIT_TTL)
        out = []
        for r in rows:
            roles = json.loads(r["roles"])
            if role and role not in roles:
                continue
            n = self.one("SELECT COUNT(*) AS n FROM applications WHERE recruit_id=? AND declined=0", r["id"])["n"]
            out.append({"id": r["id"], "author": r["author"], "author_name": self.name_of(r["author"]),
                        "author_badges": self.badges(r["author"]), "author_avatar": self.avatar_of(r["author"]), "level_name": r["level_name"], "level_id": r["level_id"],
                        "info": r["info"], "roles": roles, "description": r["description"], "created": r["created"],
                        "image_id": r["image_id"],
                        "applied": n, "me_applied": r["id"] in applied})
        return {"requests": out}

    def recruit_create(self, me: int, body):
        self.can_write(me)
        self.limit(me, "recruit")
        level_name = clean_text(body.get("level_name"), "level_name")
        info = clean_text(body.get("info"), "info", required=False)
        description = clean_text(body.get("description"), "body")
        roles = body.get("roles")
        if not isinstance(roles, list) or not roles or any(r not in ROLES for r in roles):
            raise ApiError(400, "Pick at least one role: " + ", ".join(ROLES))
        level_id = body.get("level_id")
        if level_id is not None and (not isinstance(level_id, int) or level_id <= 0):
            raise ApiError(400, "Bad level ID")
        self.check_words(level_name, info, description)
        image_id = self.own_image(me, body.get("image_id"))
        rid = self.run("INSERT INTO recruit(author, level_name, level_id, info, roles, description, created, image_id) VALUES (?,?,?,?,?,?,?,?)",
                       me, level_name, level_id, info, json.dumps(sorted(set(roles))), description, now(), image_id)
        # Tell the people who are good at / looking for what is needed.
        wanted = {m for r in roles for m in ROLE_MATCH[r]}
        for acc in self.q("SELECT account_id, skills, looking_for FROM accounts WHERE banned=0 AND account_id!=?", me):
            skills = json.loads(acc["skills"])
            match = next((w for w in wanted if skills.get(w, 0) >= 3 or acc["looking_for"] == w), None)
            if match:
                self.notify(acc["account_id"], "request", f"{level_name} needs a {', '.join(roles)} - matches your skill: {match}",
                            rid, pref="requests")
        return {"id": rid}

    def recruit_apply(self, me: int, rid: int, body):
        self.can_write(me)
        self.limit(me, "apply")
        r = self.one("SELECT * FROM recruit WHERE id=? AND closed=0 AND hidden=0 AND created>?", rid, now() - RECRUIT_TTL)
        if not r:
            raise ApiError(404, "This request is closed")
        if r["author"] == me:
            raise ApiError(400, "That's your own request")
        message = clean_text(body.get("message", ""), "message", required=False)
        self.check_words(message)
        roles = json.loads(r["roles"])
        role = body.get("role") or (roles[0] if len(roles) == 1 else "")
        if role and role not in roles:
            raise ApiError(400, "This request doesn't need that role")
        try:
            self.run("INSERT INTO applications(recruit_id, account_id, message, created, role) VALUES (?,?,?,?,?)", rid, me, message, now(), role)
        except sqlite3.IntegrityError:
            raise ApiError(409, "You already applied")
        self.notify(r["author"], "application", f"{self.name_of(me)} applied to {r['level_name']}", rid, pref="applications")
        return {"ok": True}

    def recruit_team(self, r):
        """The team made from this request, while its author still owns it."""
        return self.one("SELECT * FROM teams WHERE id=? AND owner=?", r["team_id"] or 0, r["author"])

    def recruit_applications(self, me: int, rid: int):
        r = self.one("SELECT * FROM recruit WHERE id=?", rid)
        if not r or (r["author"] != me and not self.can(me, "hide")):
            raise ApiError(404, "Request not found")
        team = self.recruit_team(r)
        rows = self.q("SELECT account_id, message, created, role, declined FROM applications WHERE recruit_id=? ORDER BY declined, id", rid)
        return {"team_id": team["id"] if team else 0, "image_id": r["image_id"], "mine": r["author"] == me,
                "applications": [dict(x, username=self.name_of(x["account_id"]), avatar=self.avatar_of(x["account_id"]),
                                      in_team=bool(team and self.member(team["id"], x["account_id"]))) for x in rows]}

    def recruit_answer(self, me: int, rid: int, who: int, body):
        """The author accepts an applicant (into the request's team, made the first time) or declines them."""
        self.can_write(me)
        r = self.one("SELECT * FROM recruit WHERE id=? AND author=?", rid, me)
        a = r and self.one("SELECT * FROM applications WHERE recruit_id=? AND account_id=?", rid, who)
        if not a:
            raise ApiError(404, "Application not found")
        action = body.get("action")
        if action == "decline":
            self.run("UPDATE applications SET declined=1 WHERE id=?", a["id"])
            return self.recruit_applications(me, rid)
        if action != "accept":
            raise ApiError(400, "Bad action")
        self.limit(me, "team_invite")
        acc = self.account(who)
        if not acc or acc["banned"]:
            raise ApiError(404, "This player isn't in the community anymore")
        teams = lambda x: self.one("SELECT COUNT(*) AS n FROM team_members WHERE account_id=? AND joined>0", x)["n"]
        team = self.recruit_team(r)
        if not (team and self.member(team["id"], who)):
            if teams(who) >= TEAMS_PER_ACCOUNT:
                raise ApiError(400, f"They are already in {TEAMS_PER_ACCOUNT} teams")
            if team:
                tid, name = team["id"], team["name"]
                if self.one("SELECT COUNT(*) AS n FROM team_members WHERE team_id=? AND account_id!=?", tid, who)["n"] >= TEAM_MAX:
                    raise ApiError(400, f"A team has {TEAM_MAX} members at most")
            else:
                if teams(me) >= TEAMS_PER_ACCOUNT:
                    raise ApiError(400, f"You can be in {TEAMS_PER_ACCOUNT} teams at most")
                name = r["level_name"][:MAX["team_name"]].strip()
                tid = self.run("INSERT INTO teams(name, owner, created) VALUES (?,?,?)", name, me, now())
                self.run("INSERT INTO team_members(team_id, account_id, role, joined) VALUES (?,?,'',?)", tid, me, now())
                self.run("UPDATE recruit SET team_id=? WHERE id=?", tid, rid)
            # They asked to work on it by applying, so there is no second invite to accept; they can leave any time.
            role = {"decorator": "Decorator", "layout": "Layout builder", "playtester": "Playtester", "verifier": "Verifier"}.get(a["role"], "")
            self.run("""INSERT INTO team_members(team_id, account_id, role, joined, invited_by) VALUES (?,?,?,?,?)
                        ON CONFLICT(team_id, account_id) DO UPDATE SET joined=excluded.joined""", tid, who, role, now(), me)
            self.notify(who, "team", f"{self.name_of(me)} accepted you: you're in the team {name}", tid)
        self.run("UPDATE applications SET declined=0 WHERE id=?", a["id"])
        return self.recruit_applications(me, rid)

    def recruit_close(self, me: int, rid: int):
        r = self.one("SELECT author FROM recruit WHERE id=?", rid)
        if not r or (r["author"] != me and not self.can(me, "hide")):
            raise ApiError(404, "Request not found")
        self.run("UPDATE recruit SET closed=1 WHERE id=?", rid)
        return {"ok": True}

    # -- showcase
    def showcase_list(self, params):
        order = "likes DESC, s.id DESC" if params.get("sort") == "top" else "s.id DESC"
        since = now() - 7 * DAY if params.get("sort") == "top" else 0
        only = "AND s.made_with_nexlevel=1" if params.get("filter") == "nexlevel" else ""
        rows = self.q(f"""SELECT s.*, (SELECT COUNT(*) FROM likes l WHERE l.showcase_id=s.id) AS likes FROM showcase s
                          WHERE s.hidden=0 AND s.created>=? {only} ORDER BY {order} LIMIT 60""", since)
        return {"works": [dict(r, author_name=self.name_of(r["author"]), author_badges=self.badges(r["author"]),
                               author_avatar=self.avatar_of(r["author"])) for r in rows]}

    def showcase_create(self, me: int, body):
        self.can_write(me)
        self.limit(me, "showcase")
        level_name = clean_text(body.get("level_name"), "level_name")
        credits = clean_text(body.get("credits", ""), "credits", required=False)
        difficulty = clean_text(body.get("difficulty", ""), "info", required=False)
        level_id = body.get("level_id")
        if level_id is not None and (not isinstance(level_id, int) or level_id <= 0):
            raise ApiError(400, "Bad level ID")
        self.check_words(level_name, credits, difficulty)
        image_id = self.own_image(me, body.get("image_id"))
        sid = self.run("""INSERT INTO showcase(author, level_name, level_id, difficulty, credits, made_with_nexlevel, created, image_id)
                          VALUES (?,?,?,?,?,?,?,?)""", me, level_name, level_id, difficulty, credits,
                       1 if body.get("made_with_nexlevel") else 0, now(), image_id)
        return {"id": sid}

    def showcase_like(self, me: int, sid: int, like: bool):
        self.limit(me, "like")
        if not self.one("SELECT id FROM showcase WHERE id=? AND hidden=0", sid):
            raise ApiError(404, "Not found")
        if like:
            self.run("INSERT OR IGNORE INTO likes(showcase_id, account_id) VALUES (?,?)", sid, me)
            work = self.one("SELECT author, level_name FROM showcase WHERE id=?", sid)
            others = self.one("SELECT COUNT(*) AS n FROM likes WHERE showcase_id=? AND account_id!=?", sid, work["author"])["n"]
            if others >= 10:
                self.earn(work["author"], "likes", f"likes:{sid}", f"{work['level_name']} got 10 likes in Showcase")
        else:
            self.run("DELETE FROM likes WHERE showcase_id=? AND account_id=?", sid, me)
        return {"likes": self.one("SELECT COUNT(*) AS n FROM likes WHERE showcase_id=?", sid)["n"]}

    # -- forum
    def post_view(self, r, viewer: int = 0):
        replies = self.one("SELECT COUNT(*) AS n FROM posts WHERE parent=? AND hidden=0", r["id"])["n"] if r["parent"] is None else None
        return {"id": r["id"], "author": r["author"], "author_name": self.name_of(r["author"]),
                "author_badges": self.badges(r["author"]), "author_avatar": self.avatar_of(r["author"]), "category": r["category"], "title": r["title"], "body": r["body"],
                "created": r["created"], "pinned": bool(r["pinned"]), "replies": replies, "reply_to": r["reply_to"],
                "likes": self.one("SELECT COUNT(*) AS n FROM post_likes WHERE post_id=?", r["id"])["n"], "helped": bool(r["helped"]),
                "image": self.image_view(r["image_id"], viewer)}

    def forum_list(self, params, headers=None):
        cat = params.get("category")
        search = (params.get("q") or "").strip()[:60]
        sql, args = "SELECT * FROM posts WHERE parent IS NULL AND hidden=0", []
        if cat in CATEGORIES:
            sql += " AND category=?"
            args.append(cat)
        if search:
            sql += " AND (title LIKE ? OR body LIKE ?)"
            args += [f"%{search}%"] * 2
        likes = "(SELECT COUNT(*) FROM post_likes WHERE post_id=posts.id) DESC, " if params.get("sort") == "top" else ""
        sql += f" ORDER BY pinned DESC, {likes}id DESC LIMIT 50"
        liked, viewer = set(), 0
        try:  # which ones the viewer liked (when logged in)
            viewer = self.who(headers or {})
            liked = {r["post_id"] for r in self.q("SELECT post_id FROM post_likes WHERE account_id=?", viewer)}
        except ApiError:
            pass
        return {"posts": [dict(self.post_view(r, viewer), liked=r["id"] in liked) for r in self.q(sql, *args)]}

    def forum_thread(self, pid: int, headers=None):
        root = self.one("SELECT * FROM posts WHERE id=? AND parent IS NULL AND hidden=0", pid)
        if not root:
            raise ApiError(404, "Post not found")
        replies = self.q("SELECT * FROM posts WHERE parent=? AND hidden=0 ORDER BY id LIMIT 200", pid)
        liked, viewer = [], 0
        try:  # which of these the viewer liked (when logged in)
            viewer = self.who(headers or {})
            ids = [pid] + [r["id"] for r in replies]
            liked = [r["post_id"] for r in self.q(f"SELECT post_id FROM post_likes WHERE account_id=? AND post_id IN ({','.join('?' * len(ids))})",
                                                   viewer, *ids)]
        except ApiError:
            pass
        return {"post": self.post_view(root, viewer), "replies": [self.post_view(r, viewer) for r in replies], "liked": liked}

    def forum_like(self, me: int, pid: int, like: bool):
        self.limit(me, "like")
        post = self.one("SELECT id, author, parent, title FROM posts WHERE id=? AND hidden=0", pid)
        if not post:
            raise ApiError(404, "Post not found")
        if like:
            added = not self.one("SELECT 1 FROM post_likes WHERE post_id=? AND account_id=?", pid, me)
            self.run("INSERT OR IGNORE INTO post_likes(post_id, account_id) VALUES (?,?)", pid, me)
            if added and post["author"] != me and post["parent"] is None:
                self.notify(post["author"], "like", f"{self.name_of(me)} liked \"{post['title']}\"", pid, pref="replies")
        else:
            self.run("DELETE FROM post_likes WHERE post_id=? AND account_id=?", pid, me)
        return {"likes": self.one("SELECT COUNT(*) AS n FROM post_likes WHERE post_id=?", pid)["n"]}

    def forum_post(self, me: int, body):
        self.can_write(me)
        self.limit(me, "post")
        cat = body.get("category")
        if cat not in CATEGORIES:
            raise ApiError(400, "Pick a category: " + ", ".join(CATEGORIES))
        title = clean_text(body.get("title"), "title")
        text = clean_text(body.get("body"), "body")
        self.check_words(title, text)
        image = self.attachment(me, body.get("image_id"), "forum")
        pid = self.run("INSERT INTO posts(author, category, title, body, created, image_id) VALUES (?,?,?,?,?,?)", me, cat, title, text, now(), image)
        self.sent_image(image)
        return {"id": pid}

    def forum_reply(self, me: int, pid: int, body):
        self.can_write(me)
        self.limit(me, "reply")
        root = self.one("SELECT * FROM posts WHERE id=? AND parent IS NULL AND hidden=0", pid)
        if not root:
            raise ApiError(404, "Post not found")
        image = self.attachment(me, body.get("image_id"), "forum")
        text = clean_text(body.get("body"), "body", required=image is None)
        self.check_words(text)
        reply_to = body.get("reply_to")
        target = None
        if reply_to is not None:
            target = self.one("SELECT id, author FROM posts WHERE id=? AND parent=? AND hidden=0", reply_to, pid) if isinstance(reply_to, int) else None
            if not target:
                raise ApiError(400, "That reply isn't there anymore")
        rid = self.run("INSERT INTO posts(author, parent, body, created, reply_to, image_id) VALUES (?,?,?,?,?,?)", me, pid, text, now(),
                       target["id"] if target else None, image)
        self.sent_image(image)
        if root["author"] != me:
            self.notify(root["author"], "reply", f"{self.name_of(me)} replied to \"{root['title']}\"", pid, pref="replies")
        if target and target["author"] not in (me, root["author"]):
            self.notify(target["author"], "reply", f"{self.name_of(me)} answered you in \"{root['title']}\"", pid, pref="replies")
        return {"id": rid}

    # -- reports, notifications
    def report(self, me: int, body):
        self.limit(me, "report")
        kind = body.get("kind")
        if kind not in ("post", "recruit", "showcase", "profile", "image", "message", "team_message"):
            raise ApiError(400, "Bad report")
        try:
            target = int(body.get("target"))
        except (TypeError, ValueError):
            raise ApiError(400, "Bad report")
        reason = clean_text(body.get("reason", ""), "reason", required=False)
        if kind == "message":  # only the receiver reports it; the staff sees what was written
            msg = self.one("SELECT from_id, body FROM messages WHERE id=? AND to_id=?", target, me)
            if not msg:
                raise ApiError(404, "Message not found")
            reason = (f'{self.name_of(msg["from_id"])}: "{msg["body"]}" ' + reason)[:MAX["reason"]]
        if kind == "image":
            pic = self.one("SELECT kind, author, status FROM images WHERE id=? AND hidden=0", target)
            if not pic or (pic["kind"] in ("dm", "team") and not self.sees_as(me, target, pic)):
                raise ApiError(404, "Not found")
        if kind == "team_message":
            msg = self.one("SELECT team_id, from_id, body FROM team_messages WHERE id=? AND from_id!=?", target, me)
            if not msg or not self.member(msg["team_id"], me):
                raise ApiError(404, "Message not found")
            reason = (f'{self.name_of(msg["from_id"])}: "{msg["body"]}" ' + reason)[:MAX["reason"]]
        if self.one("SELECT 1 FROM reports WHERE reporter=? AND kind=? AND target=? AND resolved=0", me, kind, target):
            return {"ok": True}  # once is enough: the staff has it
        self.run("INSERT INTO reports(reporter, kind, target, reason, created) VALUES (?,?,?,?,?)", me, kind, target, reason, now())
        return {"ok": True}

    def notifications(self, me: int, params):
        after = int(params.get("after", 0) or 0)
        rows = self.q("SELECT * FROM notifications WHERE account_id=? AND id>? ORDER BY id DESC LIMIT 50", me, after)
        out = []
        for r in rows:
            n = dict(r)
            if r["kind"] == "friend" and r["ref"]:
                n["who"] = self.card(r["ref"])
                n["pending"] = bool(self.one("SELECT 1 FROM friend_requests WHERE from_id=? AND to_id=?", r["ref"], me))
            elif r["kind"] == "team" and r["ref"]:
                n["pending"] = bool(self.one("SELECT 1 FROM team_members WHERE team_id=? AND account_id=? AND joined=0", r["ref"], me))
            out.append(n)
        return {"notifications": out,
                "unread": self.one("SELECT COUNT(*) AS n FROM notifications WHERE account_id=? AND read=0", me)["n"]}

    def notifications_read(self, me: int):
        self.run("UPDATE notifications SET read=1 WHERE account_id=?", me)
        return {"ok": True}

    # -- staff actions (the owner's account in NEXLEVEL_ADMINS, and who they added)
    AUTHOR = {"posts": "author", "recruit": "author", "showcase": "author", "images": "author", "messages": "from_id", "team_messages": "from_id"}
    TABLES = {"post": "posts", "recruit": "recruit", "showcase": "showcase", "image": "images", "message": "messages", "team_message": "team_messages"}

    def admin_reports(self, me: int):
        self.need(me, "reports")
        out = []
        for r in self.q("SELECT * FROM reports WHERE resolved=0 ORDER BY id DESC LIMIT 100"):
            d = dict(r, reporter_name=self.name_of(r["reporter"]), about=0, about_name="")
            table = self.TABLES.get(r["kind"])
            row = self.one(f"SELECT {self.AUTHOR[table]} AS a FROM {table} WHERE id=?", r["target"]) if table else None
            who = row["a"] if row else r["target"] if r["kind"] == "profile" else 0
            if who:
                d["about"], d["about_name"], d["about_avatar"] = who, self.name_of(who), self.avatar_of(who)
            if r["kind"] == "image" and row:
                size = self.one("SELECT substr(data, 17, 8) AS size FROM images WHERE id=?", r["target"])["size"]
                d["w"], d["h"] = struct.unpack(">II", bytes(size))
            out.append(d)
        return {"reports": out}

    def admin_hide(self, me: int, body):
        self.need(me, "hide")
        kind = body.get("kind")
        table = self.TABLES.get(kind)
        if not table:
            raise ApiError(400, "Bad kind")
        target = int(body.get("target"))
        row = self.one(f"SELECT {self.AUTHOR[table]} AS a FROM {table} WHERE id=?", target)
        if not row:
            raise ApiError(404, "Not found")
        if row["a"] != me:
            self.above(me, row["a"])
        hidden = 1 if body.get("hidden", True) else 0
        self.run(f"UPDATE {table} SET hidden=? WHERE id=?", hidden, target)
        if hidden:
            self.run("UPDATE reports SET resolved=1, outcome='right', closed=?, closed_by=? WHERE kind=? AND target=? AND resolved=0", now(), me, kind, target)
        self.log(me, "hide" if hidden else "show", row["a"], f"{kind} #{target}")
        return {"ok": True}

    def admin_pin(self, me: int, body):
        self.need(me, "pin")
        pinned = 1 if body.get("pinned", True) else 0
        self.run("UPDATE posts SET pinned=? WHERE id=? AND parent IS NULL", pinned, int(body.get("target")))
        self.log(me, "pin" if pinned else "unpin", None, f"post #{int(body.get('target'))}")
        return {"ok": True}

    def admin_ban(self, me: int, body):
        """hours: 0 or missing = for good (also hides what they posted; an unban brings it back)."""
        self.need(me, "ban")
        target = int(body.get("account_id"))
        self.above(me, target)
        if not self.account(target):
            raise ApiError(404, "No such account")
        if not body.get("banned", True):
            self.unban(target)
            self.log(me, "unban", target)
            return {"ok": True}
        if target == me:
            raise ApiError(400, "That's you")
        hours = max(0, min(int(body.get("hours", 0) or 0), 24 * 365))
        self.run("UPDATE accounts SET banned=1, banned_until=? WHERE account_id=?", now() + hours * 3600 if hours else 0, target)
        self.run("DELETE FROM sessions WHERE account_id=?", target)
        self.presence.pop(target, None)
        if not hours:
            for table in ("posts", "recruit", "showcase"):
                self.run(f"UPDATE {table} SET hidden=2 WHERE author=? AND hidden=0", target)
        self.log(me, "ban", target, f"{hours} h" if hours else "for good")
        return {"ok": True}

    def admin_user(self, me: int, target: int):
        """Everything the staff needs about one player."""
        self.staff_only(me)
        acc = self.account(target)
        if not acc:
            raise ApiError(404, "No such account")
        warns = self.q("SELECT * FROM warnings WHERE account_id=? ORDER BY id DESC LIMIT 10", target)
        return dict(self.staff_card(acc), creator="creator" in self.frames_of(acc), about=acc["about"], note=acc["staff_note"],
                    can_act=target not in self.admins and target != me and self.rank(target) < self.rank(me),
                    warnings=[{"reason": w["reason"], "by": self.name_of(w["staff"]), "created": w["created"]} for w in warns])

    def admin_user_action(self, me: int, target: int, body):
        action = body.get("action")
        perm = {"warn": "mute", "mute": "mute", "unmute": "mute", "note": "mute", "clear_bio": "hide", "hide_posts": "hide",
                "logout": "ban", "creator_on": "ban", "creator_off": "ban"}.get(action)
        if not perm:
            raise ApiError(400, "Bad action")
        if action in ("creator_on", "creator_off"):  # the owner gives it, also to the staff and to themselves
            self.owner_only(me)
            if not self.account(target):
                raise ApiError(404, "No such account")
            on = action == "creator_on"
            if on and "creator" not in self.frames_of(self.account(target)):
                self.notify(target, "frame", "You got the Creator frame: put it on in Edit profile")
            self.give_frame(target, "creator", on)
            self.log(me, action, target)
            return self.admin_user(me, target)
        self.need(me, perm)
        self.above(me, target)
        if not self.account(target):
            raise ApiError(404, "No such account")
        detail = ""
        if action == "warn":
            detail = clean_text(body.get("reason"), "reason")
            self.run("INSERT INTO warnings(account_id, staff, reason, created) VALUES (?,?,?,?)", target, me, detail, now())
            self.notify(target, "warning", f"Warning from the NexLevel staff: {detail}")
        elif action == "mute":
            hours = max(1, min(int(body.get("hours", 1)), 24 * 30))
            detail = f"{hours} h"
            self.run("UPDATE accounts SET muted_until=? WHERE account_id=?", now() + hours * 3600, target)
            self.notify(target, "warning", f"The staff muted you for {hours} hours" if hours > 1 else "The staff muted you for 1 hour")
        elif action == "unmute":
            self.run("UPDATE accounts SET muted_until=0 WHERE account_id=?", target)
        elif action == "note":
            self.run("UPDATE accounts SET staff_note=? WHERE account_id=?", clean_text(body.get("text", ""), "note", required=False), target)
        elif action == "clear_bio":
            self.run("UPDATE accounts SET about='' WHERE account_id=?", target)
        elif action == "hide_posts":
            for table in ("posts", "recruit", "showcase"):
                self.run(f"UPDATE {table} SET hidden=1 WHERE author=? AND hidden=0", target)
        elif action == "logout":
            self.run("DELETE FROM sessions WHERE account_id=?", target)
        self.log(me, action, target, detail)
        return self.admin_user(me, target)

    def admin_content(self, me: int, params):
        """Newest posts, requests and works, hidden ones included."""
        self.need(me, "hide")
        kind = params.get("kind", "post")
        table = {"post": "posts", "recruit": "recruit", "showcase": "showcase"}.get(kind)
        if not table:
            raise ApiError(400, "Bad kind")
        out = []
        for r in self.q(f"SELECT * FROM {table} ORDER BY id DESC LIMIT 60"):
            text = (r["title"] or r["body"] or "(picture)") if kind == "post" else r["level_name"]
            out.append({"kind": kind, "id": r["id"], "author": r["author"], "author_name": self.name_of(r["author"]), "author_avatar": self.avatar_of(r["author"]), "text": text[:80],
                        "created": r["created"], "hidden": bool(r["hidden"]), "pinned": bool(r["pinned"]) if kind == "post" else False,
                        "reply": kind == "post" and r["parent"] is not None})
        return {"content": out}

    def admin_log(self, me: int):
        self.need(me, "log")
        return {"log": [{"id": r["id"], "staff": self.name_of(r["staff"]), "action": r["action"], "target": r["target"],
                         "target_name": self.name_of(r["target"]) if r["target"] else "", "detail": r["detail"], "created": r["created"]}
                        for r in self.q("SELECT * FROM staff_log ORDER BY id DESC LIMIT 100")]}

    def staff_only(self, me: int):
        if not self.staff_role(me):
            raise ApiError(403, "Staff only")

    def staff_list(self, me: int):
        self.staff_only(me)
        out = [dict(self.card(a), role="owner", perms=list(PERMS), since=0) for a in sorted(self.admins) if self.account(a)]
        for r in self.q("SELECT * FROM staff ORDER BY since"):
            if r["account_id"] not in self.admins:
                out.append(dict(self.card(r["account_id"]), role=r["role"], perms=self.staff_perms(r["account_id"]), since=r["since"]))
        out.sort(key=lambda s: -STAFF_RANK[s["role"]])
        return {"staff": out, "me": {"role": self.staff_role(me), "perms": self.staff_perms(me)}, "roles": STAFF_ROLES}

    def owner_only(self, me: int):
        if me not in self.admins:
            raise ApiError(403, "Only the owner changes the staff")

    def staff_set(self, me: int, body):
        """Add someone or change their role: account_id or the exact username, role, perms (optional)."""
        self.owner_only(me)
        if body.get("account_id") is not None:
            acc = self.account(int(body["account_id"]))
        else:
            acc = self.one("SELECT * FROM accounts WHERE username=? COLLATE NOCASE", str(body.get("username") or "").strip())
        if not acc:
            raise ApiError(404, "They need to open NexLevel once first")
        target = acc["account_id"]
        if target in self.admins:
            raise ApiError(400, "That's the owner")
        if acc["banned"]:
            raise ApiError(400, "This player is banned")
        role = body.get("role", "helper")
        if role not in STAFF_ROLES:
            raise ApiError(400, "Pick a role: " + ", ".join(STAFF_ROLES))
        perms = body.get("perms", list(STAFF_ROLES[role]))
        if not isinstance(perms, list) or any(x not in PERMS for x in perms):
            raise ApiError(400, "Bad permissions")
        is_new = not self.staff_role(target)
        self.run("""INSERT INTO staff(account_id, role, perms, added_by, since) VALUES (?,?,?,?,?)
                    ON CONFLICT(account_id) DO UPDATE SET role=excluded.role, perms=excluded.perms""",
                 target, role, json.dumps(sorted(set(perms))), me, now())
        if is_new:
            self.notify(target, "staff", f"You are now NexLevel staff ({role})")
        self.log(me, "staff added" if is_new else "staff changed", target, f"{role}: {', '.join(perms)}")
        return self.staff_list(me)

    def staff_remove(self, me: int, target: int):
        self.owner_only(me)
        self.run("DELETE FROM staff WHERE account_id=?", target)
        self.log(me, "staff removed", target)
        return self.staff_list(me)

    # -- the Creators column next to the menu
    def creators(self):
        r = self.one("SELECT value FROM settings WHERE key='creators'")
        saved = json.loads(r["value"]) if r else CREATORS
        out = []
        for c in saved["creators"]:
            face = self.avatar_of(c["account"]) if c["account"] else {}  # their NexLevel picture, once approved
            out.append({"name": c["name"], "handle": c["handle"], "gd": self.name_of(c["account"]) if c["account"] else "", "pic": c["pic"],
                        "image_id": c["pic"] or (face.get("image_id", 0) if face.get("type") == "image" else 0)})
        return {"line": saved["line"], "invite": saved["invite"], "discord": saved["discord"], "creators": out,
                "site": SITE_URL if self.site_settings()["open"] else ""}  # the mod offers room links only while the site is on

    def creators_set(self, me: int, body):
        """The whole column at once."""
        self.owner_only(me)
        items = body.get("creators")
        if not isinstance(items, list) or len(items) > 50 or any(not isinstance(c, dict) for c in items):
            raise ApiError(400, "Bad list")
        out = []
        for c in items:
            name = clean_text(c.get("name"), "creator")
            link = str(c.get("handle") or "").strip()
            m = re.fullmatch(r"(?:https?://)?(?:www\.|m\.)?tiktok\.com/@([A-Za-z0-9_.]{2,32})(?:[/?#].*)?", link) or re.fullmatch(r"@?([A-Za-z0-9_.]{2,32})", link)
            if not m or m[1].lower().endswith("tiktok.com"):
                raise ApiError(400, f"{name}: write their TikTok like @name, or paste the link of their profile")
            handle = m[1]
            if any(x["handle"].lower() == handle.lower() for x in out):
                raise ApiError(400, f"@{handle} is already in the list")
            account, gd = 0, str(c.get("gd") or "").strip()
            if gd:
                acc = self.one("SELECT account_id FROM accounts WHERE username=? COLLATE NOCASE", gd)
                if not acc:
                    raise ApiError(400, f"Nobody on NexLevel is called {gd[:20]}")
                account = acc["account_id"]
            pic = c.get("pic") or 0
            if pic and (not isinstance(pic, int) or not self.one("SELECT 1 FROM images WHERE id=? AND kind='creator'", pic)):
                raise ApiError(400, "Bad picture")
            out.append({"name": name, "handle": handle, "account": account, "pic": pic})
        link = clean_text(body.get("discord", ""), "link", required=False)
        if link and not re.fullmatch(r"https://(discord\.gg|discord\.com/invite)/[A-Za-z0-9-]{2,32}", link):
            raise ApiError(400, "The Discord link must look like https://discord.gg/name")
        saved = {"line": clean_text(body.get("line", ""), "line", required=False) or CREATORS["line"], "invite": bool(body.get("invite")), "discord": link, "creators": out}
        self.run("INSERT INTO settings(key, value) VALUES ('creators', ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value", json.dumps(saved))
        used = {c["pic"] for c in out}
        for r in self.q("SELECT id FROM images WHERE kind='creator' AND created<?", now() - DAY):  # replaced ones
            if r["id"] not in used:
                self.run("DELETE FROM images WHERE id=?", r["id"])
        self.log(me, "creators changed", None, ", ".join(c["name"] for c in out))
        return self.creators()

    def creators_picture(self, me: int, body):
        self.owner_only(me)
        data = clean_png(body.get("png"), 256, 256, 200 * 1024)
        return {"id": self.run("INSERT INTO images(author, data, created, kind) VALUES (?,?,?,'creator')", me, data, now())}

    # -- the website: static pages (community/site) that ask here what to show
    def site_settings(self):
        r = self.one("SELECT value FROM settings WHERE key='site'")
        return dict(SITE, **(json.loads(r["value"]) if r else {}))

    def site(self):
        """Everything the website shows. Public: only what anyone may see."""
        s = self.site_settings()
        out = {k: s[k] for k in SITE}
        if not s["open"]:
            return {"open": False}
        c = self.creators()
        out["creators"] = [{"name": x["name"], "handle": x["handle"], "image_id": x["image_id"]} for x in c["creators"]]
        out["creators_line"], out["creators_invite"], out["discord"] = c["line"], c["invite"], c["discord"]
        out["online"] = sum(1 for a in list(self.presence) if self.online(a)) if s["online"] else None
        out["levels"] = []
        if s["levels"]:  # the most liked ones with a picture
            rows = self.q("""SELECT s.*, (SELECT COUNT(*) FROM likes l WHERE l.showcase_id=s.id) AS likes FROM showcase s
                             JOIN images i ON i.id=s.image_id AND i.hidden=0 JOIN accounts a ON a.account_id=s.author AND a.banned=0 AND a.rules>=2
                             WHERE s.hidden=0 ORDER BY likes DESC, s.id DESC LIMIT 6""")  # by who accepted the rules that say so
            out["levels"] = [{"name": r["level_name"], "level_id": r["level_id"], "difficulty": r["difficulty"], "credits": r["credits"],
                              "author": self.name_of(r["author"]), "likes": r["likes"], "image_id": r["image_id"]} for r in rows]
        return out

    def site_edit(self, me: int):
        self.owner_only(me)
        return {"site": self.site_settings(), "url": SITE_URL}

    def site_set(self, me: int, body):
        self.owner_only(me)
        old = self.site_settings()
        new = {k: bool(body.get(k, old[k])) for k in ("open", "online", "levels")}
        new["title"] = clean_text(body.get("title", old["title"]), "site_title", required=False) or SITE["title"]
        new["line"] = clean_text(body.get("line", old["line"]), "site_line", required=False) or SITE["line"]
        new["banner"] = clean_text(body.get("banner", old["banner"]), "banner", required=False)
        link = clean_text(body.get("video", old["video"]), "video", required=False)
        m = re.fullmatch(r"https?://(?:www\.|m\.)?(?:youtube\.com/(?:watch\?(?:[^#]*&)?v=|shorts/)|youtu\.be/)([A-Za-z0-9_-]{11})(?:[?&#/].*)?", link)
        if link and not m:
            raise ApiError(400, "The video must be a YouTube link")
        new["video"] = f"https://youtu.be/{m[1]}" if m else ""
        self.run("INSERT INTO settings(key, value) VALUES ('site', ?) ON CONFLICT(key) DO UPDATE SET value=excluded.value", json.dumps(new))
        self.log(me, "website changed", None, "on" if new["open"] else "off")
        return self.site_edit(me)

    # -- level pictures (taken by the mod in the editor): small PNGs
    def image_upload(self, me: int, body):
        self.limit(me, "image")
        data = clean_png(body.get("png"), 640, 400, MAX_IMAGE)
        return {"id": self.run("INSERT INTO images(author, data, created) VALUES (?,?,?)", me, data, now())}

    def image_get(self, iid: int, headers):
        r = self.one("SELECT data, kind, author, status FROM images WHERE id=? AND hidden=0", iid)
        if not r:
            raise ApiError(404, "Not found")
        if r["kind"] == "avatar" and not self.one("SELECT 1 FROM accounts WHERE pic_id=? AND pic_status='approved'", iid):
            # not approved yet: only its owner and the staff see it
            try:
                viewer = self.who(headers)
            except ApiError:
                raise ApiError(404, "Not found")
            if viewer != r["author"] and not self.can(viewer, "pictures"):
                raise ApiError(404, "Not found")
        if r["kind"] in ("dm", "team", "forum") and not self.sees_image(iid, r, headers):
            raise ApiError(404, "Not found")
        if r["kind"] == "level" and not self.one("""SELECT 1 FROM recruit WHERE image_id=?1 AND hidden=0
                                                    UNION SELECT 1 FROM showcase WHERE image_id=?1 AND hidden=0""", iid):
            # not in a post (or in one the staff hid): not a place to store pictures for everybody
            viewer = self.viewer()
            if viewer != r["author"] and not (viewer and (self.can(viewer, "hide") or self.can(viewer, "reports"))):
                raise ApiError(404, "Not found")
        return {RAW: (bytes(r["data"]), "image/png")}

    # -- pictures sent in chats and the forum: the staff approves each one before the others see it
    def sees_image(self, iid: int, r, headers) -> bool:
        if r["kind"] == "forum" and r["status"] == "approved":
            return True
        try:
            viewer = self.who(headers)
        except ApiError:
            return False
        return self.sees_as(viewer, iid, r)

    def sees_as(self, viewer: int, iid: int, r) -> bool:
        if viewer == r["author"] or (r["kind"] == "forum" and r["status"] == "approved"):
            return True
        if self.can(viewer, "reports") and self.one("SELECT 1 FROM reports WHERE kind='image' AND target=? AND resolved=0", iid):
            return True  # someone in that chat reported it
        if r["status"] != "approved":  # waiting: the staff only (a draft that wasn't sent: nobody)
            return r["status"] == "pending" and self.can(viewer, "pictures")
        # approved chat pictures: only the people in that chat
        if r["kind"] == "dm":
            return bool(self.one("SELECT 1 FROM messages WHERE image_id=? AND to_id=? AND hidden=0", iid, viewer))
        msg = self.one("SELECT team_id FROM team_messages WHERE image_id=? AND hidden=0", iid)
        return bool(msg and self.member(msg["team_id"], viewer))

    def attachment_upload(self, me: int, body):
        """A picture for a message or a post: uploaded first, sent with its id."""
        self.can_write(me)
        if self.account(me)["pic_blocked"]:
            raise ApiError(403, "You can't send pictures")
        kind = body.get("for")
        if kind not in ("dm", "team", "forum"):
            raise ApiError(400, "Bad picture")
        self.limit(me, "attachment")
        data = clean_png(body.get("png"), 640, 640, MAX_IMAGE)
        self.run("DELETE FROM images WHERE (status='draft' AND created<?) OR (status='rejected' AND created<?)", now() - DAY, now() - 30 * DAY)
        return {"id": self.run("INSERT INTO images(author, data, created, kind, status) VALUES (?,?,?,?,'draft')", me, data, now(), kind)}

    def attachment(self, me: int, image_id, kind: str):
        """Checks the picture of a message before it is sent: mine, for this kind of place, not used yet."""
        if image_id is None:
            return None
        if not isinstance(image_id, int) or not self.one("SELECT 1 FROM images WHERE id=? AND author=? AND kind=? AND status='draft'", image_id, me, kind):
            raise ApiError(400, "Bad picture")
        return image_id

    def sent_image(self, image_id):
        if image_id is not None:
            self.run("UPDATE images SET status='pending' WHERE id=?", image_id)

    def image_view(self, image_id, viewer: int = 0):
        """What the mod shows: the id only to who can open it; the others see that one is waiting."""
        r = self.one("SELECT author, status, hidden, data FROM images WHERE id=?", image_id) if image_id else None
        if not image_id:
            return None
        if not r or r["hidden"] or r["status"] == "rejected":
            return {"status": "removed"}
        width, height = struct.unpack(">II", bytes(r["data"][16:24]))
        out = {"status": r["status"], "w": width, "h": height}
        if r["status"] == "approved" or viewer == r["author"]:
            out["id"] = image_id
        return out

    def admin_images(self, me: int):
        """Pictures waiting for a yes. The staff sees the picture and who sent it, never the chat around it."""
        self.need(me, "pictures")
        out = []
        for r in self.q("SELECT id, author, kind, created, substr(data, 17, 8) AS size FROM images WHERE status='pending' AND hidden=0 ORDER BY id LIMIT 40"):
            title = ""
            if r["kind"] == "forum":
                post = self.one("SELECT COALESCE(p.title, t.title, '') AS title FROM posts p LEFT JOIN posts t ON t.id=p.parent WHERE p.image_id=?", r["id"])
                title = post["title"] if post else ""
            width, height = struct.unpack(">II", bytes(r["size"]))
            out.append(dict(self.card(r["author"]), w=width, h=height, id=r["id"], kind=r["kind"], created=r["created"], title=title, mine=r["author"] == me))
        return {"images": out}

    def admin_image(self, me: int, body):
        self.need(me, "pictures")
        iid, action = int(body.get("id")), body.get("action")
        r = self.one("SELECT author, kind, status FROM images WHERE id=? AND kind IN ('dm', 'team', 'forum')", iid)
        if not r or r["status"] in ("draft", "rejected"):
            raise ApiError(404, "This picture was already checked")
        if r["author"] == me and me not in self.admins:
            raise ApiError(403, "Someone else has to check your own pictures")
        if action not in ("approve", "reject"):
            raise ApiError(400, "Bad action")
        self.run("UPDATE images SET status=? WHERE id=?", "approved" if action == "approve" else "rejected", iid)
        where = {"dm": "a private chat", "team": "a team chat", "forum": "the forum"}[r["kind"]]
        if action == "reject":
            self.notify(r["author"], "picture", f"The staff didn't approve your picture in {where}")
        self.log(me, f"image {action}", r["author"], where)
        return {"ok": True}

    # -- rules
    def rules(self):
        return {"version": RULES_VERSION, "rules": [{"title": t, "text": x} for t, x in RULES]}

    def rules_accept(self, me: int, body):
        if body.get("version") != RULES_VERSION:
            raise ApiError(409, "The rules changed, read them again")
        self.run("UPDATE accounts SET rules=? WHERE account_id=?", RULES_VERSION, me)
        return {"ok": True}

    def picture_upload(self, me: int, body):
        acc = self.account(me)
        if acc["pic_blocked"]:
            raise ApiError(403, "You can't upload profile pictures")
        self.limit(me, "image")
        data = clean_png(body.get("png"), 256, 256, 200 * 1024)
        if acc["pic_id"]:
            self.run("UPDATE images SET hidden=1 WHERE id=?", acc["pic_id"])
        iid = self.run("INSERT INTO images(author, data, created, kind) VALUES (?,?,?,'avatar')", me, data, now())
        self.run("UPDATE accounts SET pic_id=?, pic_status='pending', avatar=? WHERE account_id=?", iid, json.dumps({"type": "image"}), me)
        return {"id": iid, "status": "pending"}

    def me(self, me: int):
        acc = self.account(me)
        if self.mod_version() >= (2, 4, 0) and now() < NEW_YEAR_UNTIL and "2027" not in self.frames_of(acc):
            self.give_frame(me, "2027")
            acc = self.account(me)
        return dict(self.profile(me), frames=self.frames_of(acc), coins=acc["coins"], muted_until=acc["muted_until"] if acc["muted_until"] > now() else 0,
                    name_color=acc["name_color"], pointer=acc["pointer"], picture={"image_id": acc["pic_id"], "status": acc["pic_status"], "blocked": bool(acc["pic_blocked"])},
                    staff={"role": self.staff_role(me), "perms": self.staff_perms(me)}, rules_accepted=acc["rules"] >= RULES_VERSION)

    # -- staff
    def admin_stats(self, me: int):
        self.staff_only(me)
        count = lambda sql: self.one(sql)["n"]
        return {"accounts": count("SELECT COUNT(*) AS n FROM accounts"),
                "banned": count("SELECT COUNT(*) AS n FROM accounts WHERE banned=1"),
                "posts": count("SELECT COUNT(*) AS n FROM posts WHERE hidden=0"),
                "requests": count("SELECT COUNT(*) AS n FROM recruit WHERE hidden=0 AND closed=0"),
                "works": count("SELECT COUNT(*) AS n FROM showcase WHERE hidden=0"),
                "reports": count("SELECT COUNT(*) AS n FROM reports WHERE resolved=0"),
                "pictures": count("SELECT COUNT(*) AS n FROM accounts WHERE pic_status='pending'")
                            + count("SELECT COUNT(*) AS n FROM images WHERE status='pending' AND hidden=0"),
                "sent_pictures": count("SELECT COUNT(*) AS n FROM images WHERE status='pending' AND hidden=0"),
                "online": sum(1 for a in list(self.presence) if self.online(a)),
                "appeals": count("SELECT COUNT(*) AS n FROM appeals WHERE status='open'"),
                "crashes": count("SELECT COUNT(DISTINCT sig) AS n FROM crashes WHERE sig NOT IN (SELECT sig FROM crash_state)"),
                "rooms": len(self.rooms()), "report_groups": count("SELECT COUNT(*) AS n FROM (SELECT 1 FROM reports WHERE resolved=0 GROUP BY kind, target)"),
                "me": {"role": self.staff_role(me), "perms": self.staff_perms(me)}}

    def admin_users(self, me: int, params):
        self.staff_only(me)
        q = (params.get("q") or "").strip()[:30]
        offset = max(0, int(params.get("offset", 0) or 0))
        sql, args = "SELECT * FROM accounts", []
        if q:
            sql += " WHERE username LIKE ? OR CAST(account_id AS TEXT)=?"
            args += [f"%{q}%", q]
        rows = self.q(sql + " ORDER BY created DESC LIMIT 20 OFFSET ?", *args, offset)
        out = []
        for a in rows:
            out.append(self.staff_card(a))
        return {"users": out}

    def staff_card(self, a):
        aid = a["account_id"]
        count = lambda sql: self.one(sql, aid)["n"]
        return {"account_id": aid, "username": a["username"], "created": a["created"], "banned": bool(a["banned"]),
                "banned_until": a["banned_until"], "muted_until": a["muted_until"] if a["muted_until"] > now() else 0,
                "admin": aid in self.admins, "role": self.staff_role(aid), "online": bool(self.online(aid)),
                "pic_status": a["pic_status"], "pic_id": a["pic_id"], "pic_blocked": bool(a["pic_blocked"]), "avatar": self.avatar_of(aid),
                "posts": count("SELECT COUNT(*) AS n FROM posts WHERE author=?"),
                "warnings_count": count("SELECT COUNT(*) AS n FROM warnings WHERE account_id=?"),
                "reports": count("""SELECT COUNT(*) AS n FROM reports r WHERE resolved=0 AND ?1 = CASE kind
                    WHEN 'profile' THEN target WHEN 'post' THEN (SELECT author FROM posts WHERE id=target)
                    WHEN 'recruit' THEN (SELECT author FROM recruit WHERE id=target)
                    WHEN 'showcase' THEN (SELECT author FROM showcase WHERE id=target)
                    WHEN 'image' THEN (SELECT author FROM images WHERE id=target)
                    WHEN 'message' THEN (SELECT from_id FROM messages WHERE id=target)
                    WHEN 'team_message' THEN (SELECT from_id FROM team_messages WHERE id=target) END""")}

    def admin_pictures(self, me: int):
        self.need(me, "pictures")
        rows = self.q("SELECT account_id, username, pic_id FROM accounts WHERE pic_status='pending' AND pic_id IS NOT NULL ORDER BY pic_id LIMIT 40")
        return {"pictures": [dict(r) for r in rows]}

    def admin_picture(self, me: int, body):
        self.need(me, "pictures")
        target = int(body.get("account_id"))
        action = body.get("action")
        acc = self.account(target)
        if not acc:
            raise ApiError(404, "No such account")
        if target != me:
            self.above(me, target)
        if action == "approve":
            if not acc["pic_id"]:
                raise ApiError(400, "No picture")
            self.run("UPDATE accounts SET pic_status='approved' WHERE account_id=?", target)
            self.notify(target, "picture", "Your profile picture was approved", None)
        elif action in ("reject", "remove", "block"):
            if acc["pic_id"]:
                self.run("UPDATE images SET hidden=1 WHERE id=?", acc["pic_id"])
            self.run("UPDATE accounts SET pic_status='rejected', avatar=? WHERE account_id=?", json.dumps({"type": "letter"}), target)
            if action == "block":
                self.run("UPDATE accounts SET pic_blocked=1 WHERE account_id=?", target)
            self.notify(target, "picture", "Your profile picture was removed by the staff", None)
        elif action == "unblock":
            self.run("UPDATE accounts SET pic_blocked=0 WHERE account_id=?", target)
        else:
            raise ApiError(400, "Bad action")
        self.log(me, f"picture {action}", target)
        return {"ok": True}

    def admin_resolve(self, me: int, body):
        self.need(me, "reports")
        self.run("UPDATE reports SET resolved=1, closed=?, closed_by=? WHERE id=?", now(), me, int(body.get("report_id")))
        self.log(me, "report dismissed", None, f"#{int(body.get('report_id'))}")
        return {"ok": True}

    def own_image(self, me: int, image_id):
        if image_id is None:
            return None
        if not isinstance(image_id, int) or not self.one("SELECT id FROM images WHERE id=? AND author=? AND kind='level' AND hidden=0", image_id, me):
            raise ApiError(400, "Bad picture")
        return image_id

    # -- people: search, friends (also from GD's friend list), presence, invites, private messages
    def card(self, account_id: int):
        """A player as lists show them."""
        return {"account_id": account_id, "username": self.name_of(account_id), "avatar": self.avatar_of(account_id),
                "badges": self.badges(account_id)}

    def pair(self, x: int, y: int):
        return (x, y) if x < y else (y, x)

    def are_friends(self, x: int, y: int) -> bool:
        return bool(self.one("SELECT 1 FROM friendships WHERE a=? AND b=?", *self.pair(x, y)))

    def can_chat(self, me: int, other: int) -> bool:
        """Friends; or a request's author and who applied to it. The author writes first: applying isn't a way to message anyone."""
        if self.are_friends(me, other):
            return True
        applied = lambda author, who: bool(self.one("""SELECT 1 FROM applications a JOIN recruit r ON r.id=a.recruit_id
            WHERE r.author=? AND a.account_id=? AND a.declined=0 AND r.hidden=0""", author, who))
        return applied(me, other) or (applied(other, me) and bool(self.one("SELECT 1 FROM messages WHERE from_id=? AND to_id=?", other, me)))

    def befriend(self, x: int, y: int):
        self.run("INSERT OR IGNORE INTO friendships(a, b, since) VALUES (?,?,?)", *self.pair(x, y), now())
        self.run("DELETE FROM friend_requests WHERE (from_id=? AND to_id=?) OR (from_id=? AND to_id=?)", x, y, y, x)

    def online(self, account_id: int):
        p = self.presence.get(account_id)
        return p if p and now() - p["at"] < 150 else None

    def users_search(self, me: int, params):
        self.limit(me, "search")
        q = (params.get("q") or "").strip()[:20]
        if len(q) < 2:
            return {"users": []}
        rows = self.q("SELECT account_id FROM accounts WHERE banned=0 AND username LIKE ? ORDER BY username LIMIT 20", f"%{q}%")
        out = []
        for r in rows:
            aid = r["account_id"]
            c = self.card(aid)
            c["friend"] = self.are_friends(me, aid)
            c["requested"] = bool(self.one("SELECT 1 FROM friend_requests WHERE from_id=? AND to_id=?", me, aid))
            c["self"] = aid == me
            out.append(c)
        return {"users": out}

    def friends(self, me: int):
        rows = self.q("SELECT a, b FROM friendships WHERE a=? OR b=?", me, me)
        out = []
        for r in rows:
            other = r["b"] if r["a"] == me else r["a"]
            c = self.card(other)
            p = self.online(other)
            c["online"] = bool(p)
            c["status"] = p["status"] if p else "offline"
            c["level"] = p["level"] if p else ""
            c["room_code"] = p["code"] if p and p["status"] == "room" else ""  # friends only
            out.append(c)
        out.sort(key=lambda c: (not c["online"], c["username"].lower()))
        incoming = [self.card(r["from_id"]) for r in self.q("SELECT from_id FROM friend_requests WHERE to_id=? ORDER BY created DESC", me)]
        outgoing = [self.card(r["to_id"]) for r in self.q("SELECT to_id FROM friend_requests WHERE from_id=? ORDER BY created DESC", me)]
        # GD friends who use NexLevel and aren't friends here yet
        claimed = [r["friend"] for r in self.q("SELECT friend FROM gd_claims WHERE account=?", me)]
        suggest = [self.card(a) for a in claimed if self.account(a) and not self.are_friends(me, a)
                   and not self.one("SELECT 1 FROM friend_requests WHERE from_id=? AND to_id=?", me, a)][:20]
        return {"friends": out, "incoming": incoming, "outgoing": outgoing, "gd_friends": suggest}

    def friend_add(self, me: int, other: int):
        self.limit(me, "friend")
        if other == me or not self.account(other) or self.account(other)["banned"]:
            raise ApiError(404, "No NexLevel profile for this player")
        if self.are_friends(me, other):
            return {"status": "friends"}
        if self.one("SELECT 1 FROM friend_requests WHERE from_id=? AND to_id=?", other, me):  # they asked first: accept
            self.befriend(me, other)
            self.notify(other, "friend", f"{self.name_of(me)} accepted your friend request", me)
            return {"status": "friends"}
        self.run("INSERT OR IGNORE INTO friend_requests(from_id, to_id, created) VALUES (?,?,?)", me, other, now())
        self.notify(other, "friend", f"{self.name_of(me)} wants to be your friend", me)
        return {"status": "requested"}

    def friend_remove(self, me: int, other: int):
        self.run("DELETE FROM friendships WHERE a=? AND b=?", *self.pair(me, other))
        self.run("DELETE FROM friend_requests WHERE (from_id=? AND to_id=?) OR (from_id=? AND to_id=?)", me, other, other, me)
        return {"ok": True}

    def friends_import(self, me: int, body):
        """The player's GD friend list (from GD): kept as claims. Two players who have each other there
        become friends here right away; the others are suggested."""
        ids = body.get("account_ids")
        if not isinstance(ids, list):
            raise ApiError(400, "Bad list")
        ids = [i for i in ids[:500] if isinstance(i, int) and i > 0 and i != me]
        self.run("DELETE FROM gd_claims WHERE account=?", me)
        made = 0
        for i in ids:
            self.run("INSERT OR IGNORE INTO gd_claims(account, friend) VALUES (?,?)", me, i)
            if self.account(i) and self.one("SELECT 1 FROM gd_claims WHERE account=? AND friend=?", i, me) and not self.are_friends(me, i):
                self.befriend(me, i)
                made += 1
        return dict(self.friends(me), linked=made)

    def presence_set(self, me: int, body):
        status = body.get("status")
        if status not in ("menu", "editor", "room", "playing"):
            raise ApiError(400, "Bad status")
        level = str(body.get("level") or "")[:40]
        code = str(body.get("code") or "")[:MAX["code"]] if status == "room" else ""
        self.count_together(me, code)
        self.run("INSERT OR IGNORE INTO daily(day, account_id) VALUES (?,?)", self.day(), me)
        self.presence[me] = {"status": status, "level": level, "code": code, "at": now()}
        return {"ok": True}

    def invite(self, me: int, body):
        self.limit(me, "invite")
        try:
            to = int(body.get("to"))
        except (TypeError, ValueError):
            raise ApiError(400, "Bad player")
        if not self.are_friends(me, to):
            raise ApiError(403, "You can only invite friends")
        code = clean_text(body.get("code"), "code")
        level = clean_text(body.get("level", ""), "level_name", required=False)
        self.run("UPDATE invites SET dismissed=1 WHERE from_id=? AND to_id=?", me, to)
        iid = self.run("INSERT INTO invites(from_id, to_id, code, level, created) VALUES (?,?,?,?,?)", me, to, code, level, now())
        return {"id": iid}

    def invite_dismiss(self, me: int, iid: int):
        self.run("UPDATE invites SET dismissed=1 WHERE id=? AND to_id=?", iid, me)
        return {"ok": True}

    def inbox(self, me: int):
        self.party_reminder(me)
        rows = self.q("SELECT * FROM invites WHERE to_id=? AND dismissed=0 AND created>? ORDER BY id DESC LIMIT 10", me, now() - 15 * 60)
        invites = [dict(self.card(r["from_id"]), id=r["id"], code=r["code"], level=r["level"], created=r["created"]) for r in rows
                   if self.are_friends(me, r["from_id"]) or self.teammates(me, r["from_id"])]
        unread = [dict(self.card(r["from_id"]), n=r["n"], last=r["last"]) for r in
                  self.q("""SELECT from_id, COUNT(*) AS n, MAX(id) AS last FROM messages WHERE to_id=? AND read=0 AND hidden=0
                            GROUP BY from_id""", me)]
        requests = self.one("SELECT COUNT(*) AS n FROM friend_requests WHERE to_id=?", me)["n"]
        return {"invites": invites, "unread": unread, "friend_requests": requests,
                "notifications": self.one("SELECT COUNT(*) AS n FROM notifications WHERE account_id=? AND read=0", me)["n"],
                "teams": [t for t in self.teams(me)["teams"] if t["unread"]],
                "team_invites": self.one("SELECT COUNT(*) AS n FROM team_members WHERE account_id=? AND joined=0", me)["n"]}

    def conversation(self, me: int, other: int, params):
        if not self.can_chat(me, other):
            raise ApiError(403, "Private messages are between friends")
        where, args = "((from_id=? AND to_id=?) OR (from_id=? AND to_id=?))", (me, other, other, me)
        rows = self.chat_page("messages", where, args, params)
        self.run("UPDATE messages SET read=1 WHERE to_id=? AND from_id=? AND read=0", me, other)
        p = self.online(other)
        return {**self.chat_state("messages", where, args, len(rows)),
                "seen": self.one("SELECT COALESCE(MAX(id), 0) AS n FROM messages WHERE from_id=? AND to_id=? AND read=1 AND hidden=0", me, other)["n"],
                "friends": self.are_friends(me, other),
                "other": {"status": p["status"] if p else "offline", "level": p["level"] if p else ""} if self.are_friends(me, other) else None,
                "messages": [{"id": r["id"], "from": r["from_id"], "body": r["body"], "created": r["created"],
                              "image": self.image_view(r["image_id"], me)} for r in reversed(rows)],
                "images": self.recent_images("messages", "((from_id=? AND to_id=?) OR (from_id=? AND to_id=?))", (me, other, other, me), me)}

    # Chats are read in pages: the newest, what came after an id, or what was before one.
    CHAT_PAGE = 60

    def chat_page(self, table: str, where: str, args, params):
        before, after = int(params.get("before", 0) or 0), int(params.get("after", 0) or 0)
        limit = "id<?" if before > 0 else "id>?"
        return self.q(f"SELECT * FROM {table} WHERE hidden=0 AND {limit} AND {where} ORDER BY id DESC LIMIT {self.CHAT_PAGE}",
                      before if before > 0 else after, *args)

    def chat_state(self, table: str, where: str, args, got: int):
        """The newest messages that still exist (an open chat drops the others: they were deleted), and if older ones may be left."""
        ids = [r["id"] for r in self.q(f"SELECT id FROM {table} WHERE hidden=0 AND {where} ORDER BY id DESC LIMIT {self.CHAT_PAGE}", *args)]
        return {"ids": ids, "ids_from": ids[-1] if len(ids) == self.CHAT_PAGE else 0, "more": got == self.CHAT_PAGE}

    def unsend(self, table: str, mid: int, unseen: str, args):
        """Deletes a message only if nobody saw it. The empty row stays, so its id is never given to another message."""
        image = self.one(f"SELECT image_id FROM {table} WHERE id=?", mid)
        self.run(f"UPDATE {table} SET hidden=1, body='', image_id=NULL WHERE id=? AND hidden=0 AND {unseen}", mid, *args)
        if not self.one(f"SELECT 1 FROM {table} WHERE id=? AND hidden=1 AND body='' AND image_id IS NULL", mid):
            raise ApiError(409, "Too late, it was already seen")
        if image and image["image_id"]:
            self.run("UPDATE images SET hidden=1, data=x'' WHERE id=?", image["image_id"])
        return {"ok": True}

    def message_delete(self, me: int, other: int, mid: int):
        if not self.one("SELECT 1 FROM messages WHERE id=? AND from_id=? AND to_id=? AND hidden=0", mid, me, other):
            raise ApiError(404, "This message isn't there anymore")
        return self.unsend("messages", mid, "read=0", ())

    def team_message_delete(self, me: int, tid: int, mid: int):
        self.my_team(me, tid)
        if not self.one("SELECT 1 FROM team_messages WHERE id=? AND from_id=? AND team_id=? AND hidden=0", mid, me, tid):
            raise ApiError(404, "This message isn't there anymore")
        return self.unsend("team_messages", mid, "NOT EXISTS (SELECT 1 FROM team_members WHERE team_id=? AND account_id!=? AND joined>0 AND last_read>=?)",
                           (tid, me, mid))

    def recent_images(self, table: str, where: str, args, me: int):
        """Current state of the newest pictures of a chat, so an open chat shows them once approved."""
        rows = self.q(f"SELECT id, image_id FROM {table} WHERE hidden=0 AND image_id IS NOT NULL AND {where} ORDER BY id DESC LIMIT 20", *args)
        return [{"message": r["id"], "image": self.image_view(r["image_id"], me)} for r in rows]

    def message_send(self, me: int, other: int, body):
        self.can_write(me)
        self.limit(me, "message")
        if not self.can_chat(me, other):
            raise ApiError(403, "Private messages are between friends")
        image = self.attachment(me, body.get("image_id"), "dm")
        text = clean_text(body.get("body", ""), "dm", required=image is None)
        self.check_words(text)
        mid = self.run("INSERT INTO messages(from_id, to_id, body, created, image_id) VALUES (?,?,?,?,?)", me, other, text, now(), image)
        self.sent_image(image)
        return {"id": mid, "created": now()}

    def conversations(self, me: int):
        rows = self.q("""SELECT CASE WHEN from_id=? THEN to_id ELSE from_id END AS other, MAX(id) AS last FROM messages
                         WHERE hidden=0 AND (from_id=? OR to_id=?) GROUP BY other ORDER BY last DESC LIMIT 100""", me, me, me)
        out = []
        for r in rows:
            if not self.can_chat(me, r["other"]):
                continue  # their chat can't be opened
            m = self.one("SELECT body, from_id, created, read FROM messages WHERE id=?", r["last"])
            c = self.card(r["other"])
            friends = self.are_friends(me, r["other"])
            c.update(last=m["body"][:60] or "Picture", last_from_me=m["from_id"] == me, created=m["created"], seen=bool(m["read"]), online=friends and bool(self.online(r["other"])),
                     unread=self.one("SELECT COUNT(*) AS n FROM messages WHERE to_id=? AND from_id=? AND read=0 AND hidden=0", me, r["other"])["n"])
            if c["unread"]:
                c["last"] = ""  # opening the chat is what shows them (and makes them seen)
            out.append(c)
        return {"conversations": out}

    # -- teams: a group chat for the people who build a level together
    def member(self, tid: int, account_id: int):
        return self.one("SELECT * FROM team_members WHERE team_id=? AND account_id=? AND joined>0", tid, account_id)

    def my_team(self, me: int, tid: int, owner: bool = False):
        t = self.one("SELECT * FROM teams WHERE id=?", tid)
        if not t or not self.member(tid, me):
            raise ApiError(404, "Team not found")
        if owner and t["owner"] != me:
            raise ApiError(403, "Only the team's owner can do this")
        return t

    def teammates(self, x: int, y: int) -> bool:
        return bool(self.one("""SELECT 1 FROM team_members a JOIN team_members b ON a.team_id=b.team_id
                                WHERE a.account_id=? AND b.account_id=? AND a.joined>0 AND b.joined>0""", x, y))

    def teams(self, me: int):
        teams, invites = [], []
        for r in self.q("""SELECT t.*, m.joined, m.invited_by, m.last_read FROM teams t JOIN team_members m ON m.team_id=t.id
                           WHERE m.account_id=? ORDER BY t.id DESC""", me):
            t = {"id": r["id"], "name": r["name"], "owner": r["owner"],
                 "members": self.one("SELECT COUNT(*) AS n FROM team_members WHERE team_id=? AND joined>0", r["id"])["n"]}
            if not r["joined"]:
                invites.append(dict(t, by=self.name_of(r["invited_by"])))
                continue
            last = self.one("SELECT id, from_id, body, created FROM team_messages WHERE team_id=? AND hidden=0 ORDER BY id DESC LIMIT 1", r["id"])
            t["last"] = f"{self.name_of(last['from_id'])}: {last['body'][:60] or 'sent a picture'}" if last else ""
            t["last_id"], t["last_at"] = (last["id"], last["created"]) if last else (0, r["created"])
            t["unread"] = self.one("SELECT COUNT(*) AS n FROM team_messages WHERE team_id=? AND hidden=0 AND id>? AND from_id!=?",
                                   r["id"], r["last_read"], me)["n"]
            if t["unread"]:
                t["last"] = ""
            teams.append(t)
        teams.sort(key=lambda t: -t["last_at"])
        return {"teams": teams, "invites": invites}

    def team_create(self, me: int, body):
        self.can_write(me)
        self.limit(me, "team")
        name = clean_text(body.get("name"), "team_name")
        self.check_words(name)
        if self.one("SELECT COUNT(*) AS n FROM team_members WHERE account_id=? AND joined>0", me)["n"] >= TEAMS_PER_ACCOUNT:
            raise ApiError(400, f"You can be in {TEAMS_PER_ACCOUNT} teams at most")
        tid = self.run("INSERT INTO teams(name, owner, created) VALUES (?,?,?)", name, me, now())
        self.run("INSERT INTO team_members(team_id, account_id, role, joined) VALUES (?,?,'',?)", tid, me, now())
        return self.team(me, tid)

    def team(self, me: int, tid: int):
        t = self.my_team(me, tid)
        members = []
        for m in self.q("SELECT * FROM team_members WHERE team_id=? ORDER BY joined=0, joined, account_id", tid):
            on = self.online(m["account_id"]) if m["joined"] else None
            members.append(dict(self.card(m["account_id"]), role=m["role"], owner=m["account_id"] == t["owner"], pending=not m["joined"],
                                status=on["status"] if on else "offline"))
        return {"id": tid, "name": t["name"], "owner": t["owner"], "members": members}

    def team_edit(self, me: int, tid: int, body):
        self.my_team(me, tid, owner=True)
        self.can_write(me)
        if "name" in body:
            name = clean_text(body.get("name"), "team_name")
            self.check_words(name)
            self.run("UPDATE teams SET name=? WHERE id=?", name, tid)
        if "account_id" in body:
            role = clean_text(body.get("role", ""), "team_role", required=False)
            self.check_words(role)
            self.run("UPDATE team_members SET role=? WHERE team_id=? AND account_id=?", role, tid, int(body["account_id"]))
        return self.team(me, tid)

    def team_invite(self, me: int, tid: int, body):
        t = self.my_team(me, tid, owner=True)
        self.can_write(me)
        self.limit(me, "team_invite")
        to = int(body.get("account_id"))
        applied = self.one("SELECT 1 FROM applications a JOIN recruit r ON r.id=a.recruit_id WHERE r.author=? AND a.account_id=?", me, to)
        if to == me or not (self.are_friends(me, to) or applied):
            raise ApiError(403, "You can add friends, or players who applied to your requests")
        if self.one("SELECT 1 FROM team_members WHERE team_id=? AND account_id=?", tid, to):
            raise ApiError(409, "Already in the team or invited")
        if self.one("SELECT COUNT(*) AS n FROM team_members WHERE team_id=?", tid)["n"] >= TEAM_MAX:
            raise ApiError(400, f"A team has {TEAM_MAX} members at most")
        role = clean_text(body.get("role", ""), "team_role", required=False)
        self.check_words(role)
        self.run("INSERT INTO team_members(team_id, account_id, role, invited_by) VALUES (?,?,?,?)", tid, to, role, me)
        self.notify(to, "team", f"{self.name_of(me)} invites you to the team {t['name']}", tid)
        return self.team(me, tid)

    def team_join(self, me: int, tid: int):
        if not self.one("SELECT 1 FROM team_members WHERE team_id=? AND account_id=? AND joined=0", tid, me):
            raise ApiError(404, "This invite isn't there anymore")
        if self.one("SELECT COUNT(*) AS n FROM team_members WHERE account_id=? AND joined>0", me)["n"] >= TEAMS_PER_ACCOUNT:
            raise ApiError(400, f"You can be in {TEAMS_PER_ACCOUNT} teams at most")
        self.run("UPDATE team_members SET joined=? WHERE team_id=? AND account_id=?", now(), tid, me)
        return self.team(me, tid)

    def team_leave(self, me: int, tid: int, target: int):
        """Leave, decline an invite, or (owner) remove someone. The oldest member takes over from an owner who leaves."""
        if target != me:
            self.my_team(me, tid, owner=True)
        self.run("DELETE FROM team_members WHERE team_id=? AND account_id=?", tid, target)
        t = self.one("SELECT owner FROM teams WHERE id=?", tid)
        if t and t["owner"] == target:
            heir = self.one("SELECT account_id FROM team_members WHERE team_id=? AND joined>0 ORDER BY joined, account_id LIMIT 1", tid)
            if heir:
                self.run("UPDATE teams SET owner=? WHERE id=?", heir["account_id"], tid)
            else:
                for sql in ("DELETE FROM team_members WHERE team_id=?", "DELETE FROM team_messages WHERE team_id=?", "DELETE FROM team_tasks WHERE team_id=?",
                            "UPDATE recruit SET team_id=NULL WHERE team_id=?", "DELETE FROM teams WHERE id=?"):
                    self.run(sql, tid)
        return {"ok": True}

    def team_messages(self, me: int, tid: int, params):
        self.my_team(me, tid)
        rows = self.chat_page("team_messages", "team_id=?", (tid,), params)
        if rows:
            self.run("UPDATE team_members SET last_read=MAX(last_read, ?) WHERE team_id=? AND account_id=?", rows[0]["id"], tid, me)
        return {**self.chat_state("team_messages", "team_id=?", (tid,), len(rows)),
                "seen": self.one("SELECT COALESCE(MAX(last_read), 0) AS n FROM team_members WHERE team_id=? AND account_id!=? AND joined>0", tid, me)["n"],
                "messages": [{"id": r["id"], "from": r["from_id"], "name": self.name_of(r["from_id"]), "avatar": self.avatar_of(r["from_id"]),
                              "body": r["body"], "created": r["created"], "image": self.image_view(r["image_id"], me)} for r in reversed(rows)],
                "images": self.recent_images("team_messages", "team_id=?", (tid,), me)}

    def team_send(self, me: int, tid: int, body):
        self.my_team(me, tid)
        self.can_write(me)
        self.limit(me, "team_message")
        image = self.attachment(me, body.get("image_id"), "team")
        text = clean_text(body.get("body", ""), "dm", required=image is None)
        self.check_words(text)
        mid = self.run("INSERT INTO team_messages(team_id, from_id, body, created, image_id) VALUES (?,?,?,?,?)", tid, me, text, now(), image)
        self.sent_image(image)
        return {"id": mid, "created": now()}

    def team_room(self, me: int, tid: int, body):
        """Invite the whole team to the room I'm in (no code to pass around)."""
        self.my_team(me, tid)
        self.limit(me, "invite")
        code = clean_text(body.get("code"), "code")
        level = clean_text(body.get("level", ""), "level_name", required=False)
        others = self.q("SELECT account_id FROM team_members WHERE team_id=? AND joined>0 AND account_id!=?", tid, me)
        for o in others:
            self.run("UPDATE invites SET dismissed=1 WHERE from_id=? AND to_id=?", me, o["account_id"])
            self.run("INSERT INTO invites(from_id, to_id, code, level, created) VALUES (?,?,?,?,?)", me, o["account_id"], code, level, now())
        return {"invited": len(others)}

    # -- coins: earned for things this server sees by itself, spent in the shop, never sold
    def day(self, t=None) -> str:
        return time.strftime("%Y-%m-%d", time.gmtime(t or now()))

    def move_coins(self, account_id: int, amount: int, kind: str, key: str, detail: str = "", staff: int = 0, item: str = "") -> bool:
        """Adds (or takes) coins once per key. False: already done, or not enough coins. With item: also gives it."""
        with self.lock:
            self.db.execute("BEGIN IMMEDIATE")
            try:
                acc = self.db.execute("SELECT coins FROM accounts WHERE account_id=?", (account_id,)).fetchone()
                ok = acc is not None and acc["coins"] + amount >= 0
                if ok:
                    ok = self.db.execute("INSERT OR IGNORE INTO coins(account_id, amount, kind, key, detail, staff, created) VALUES (?,?,?,?,?,?,?)",
                                         (account_id, amount, kind, key, detail[:120], staff, now())).rowcount == 1
                if ok:
                    self.db.execute("UPDATE accounts SET coins=coins+? WHERE account_id=?", (amount, account_id))
                    if item:
                        self.db.execute("INSERT OR IGNORE INTO owned(account_id, item, created) VALUES (?,?,?)", (account_id, item, now()))
                self.db.execute("COMMIT")
                return ok
            except Exception:
                self.db.execute("ROLLBACK")
                raise

    def earn(self, account_id: int, kind: str, key: str, text: str) -> bool:
        acc = self.account(account_id)
        if not acc or acc["banned"] or not self.move_coins(account_id, EARN[kind], kind, key, text):
            return False
        self.notify(account_id, "coins", f"+{EARN[kind]} coins: {text}")
        return True

    def count_together(self, me: int, code: str):
        """Time spent in the same room, counted from what both players' games say every minute."""
        if not code:
            return
        party = self.party_now()
        for other, p in list(self.presence.items()):
            if other == me or p["code"] != code or not self.online(other):
                continue
            a, b = self.pair(me, other)
            with self.lock:
                last = self.pairs.get((a, b), 0)
                self.pairs[(a, b)] = now()
                if len(self.pairs) > 5000:
                    self.pairs = {k: v for k, v in self.pairs.items() if now() - v < 600}
            dt = now() - last
            if dt <= 0 or dt > 150:  # just met, or back after a while
                continue
            self.run("""INSERT INTO together(day, a, b, seconds) VALUES (?,?,?,?)
                        ON CONFLICT(day, a, b) DO UPDATE SET seconds=seconds+excluded.seconds""", self.day(), a, b, dt)
            self.run("UPDATE referrals SET seconds=seconds+? WHERE done=0 AND ((friend=? AND by_id=?) OR (friend=? AND by_id=?))", dt, a, b, b, a)
            self.reward_friend(a, b)
            for who in (a, b):
                self.reward_day(who)
                if party:
                    self.reward_party(party, who, dt)

    def reward_friend(self, a: int, b: int):
        r = self.one("""SELECT * FROM referrals WHERE done=0 AND seconds>=? AND ((friend=? AND by_id=?) OR (friend=? AND by_id=?))""", TOGETHER, a, b, b, a)
        if not r:
            return
        self.run("UPDATE referrals SET done=1 WHERE friend=?", r["friend"])
        for who, other in ((r["friend"], r["by_id"]), (r["by_id"], r["friend"])):
            self.give_frame(who, "duo")
            self.earn(who, "friend", f"friend:{r['friend']}", f"you built 15 minutes with {self.name_of(other)}. You also got the Duo frame")

    def built_days(self, who: int, since: str):
        return [r["day"] for r in self.q("SELECT day FROM together WHERE (a=? OR b=?) AND day>=? GROUP BY day HAVING MAX(seconds)>=? ORDER BY day", who, who, since, TOGETHER)]

    def reward_day(self, who: int):
        today = self.day()
        if self.one("SELECT 1 FROM coins WHERE account_id=? AND key=?", who, f"day:{today}") or today not in self.built_days(who, today):
            return
        self.earn(who, "day", f"day:{today}", "you built 15 minutes with someone today")
        monday = now() - time.gmtime().tm_wday * DAY
        if len(self.built_days(who, self.day(monday))) >= 5:
            self.earn(who, "week", f"week:{self.day(monday)}", "you built on 5 days this week")

    def coins_page(self, me: int):
        """What the Coins and Invite pages show."""
        acc = self.account(me)
        monday = self.day(now() - time.gmtime().tm_wday * DAY)
        today = self.one("SELECT COALESCE(MAX(seconds), 0) AS n FROM together WHERE (a=? OR b=?) AND day=?", me, me, self.day())["n"]
        by = self.one("SELECT by_id FROM referrals WHERE friend=?", me)
        return {"coins": acc["coins"], "earn": EARN, "today": min(today, TOGETHER), "needed": TOGETHER, "week": len(self.built_days(me, monday)),
                "code": self.friend_code(me), "can_use_code": not by and now() - acc["created"] < REFERRAL_DAYS * DAY, "invited_by": self.name_of(by["by_id"]) if by else "",
                "friends": [dict(self.card(r["friend"]), done=bool(r["done"]), minutes=min(r["seconds"], TOGETHER) // 60)
                            for r in self.q("SELECT * FROM referrals WHERE by_id=? ORDER BY created DESC LIMIT 20", me)],
                "history": [{"amount": r["amount"], "text": r["detail"], "created": r["created"]}
                            for r in self.q("SELECT * FROM coins WHERE account_id=? ORDER BY id DESC LIMIT 30", me)]}

    def friend_code(self, me: int) -> str:
        acc = self.account(me)
        if acc["code"]:
            return acc["code"]
        name = re.sub(r"[^A-Z0-9]", "", acc["username"].upper())[:8] or "PLAYER"
        while True:
            code = name + "-" + "".join(secrets.choice("ABCDEFGHJKMNPQRSTUVWXYZ23456789") for _ in range(4))
            if not self.one("SELECT 1 FROM accounts WHERE code=?", code):
                self.run("UPDATE accounts SET code=? WHERE account_id=?", code, me)
                return code

    def use_code(self, me: int, body):
        self.limit(me, "code")
        acc = self.account(me)
        code = str(body.get("code") or "").strip().upper()[:20]
        if self.one("SELECT 1 FROM referrals WHERE friend=?", me):
            raise ApiError(409, "You already used a friend's code")
        if now() - acc["created"] >= REFERRAL_DAYS * DAY:
            raise ApiError(400, f"Codes work in the first {REFERRAL_DAYS} days on NexLevel")
        by = self.one("SELECT account_id, username, created FROM accounts WHERE code=? AND code!='' AND banned=0", code)
        if not by:
            raise ApiError(404, "No player has this code")
        if by["account_id"] == me:
            raise ApiError(400, "That's your own code")
        if self.one("SELECT 1 FROM referrals WHERE friend=? AND by_id=?", by["account_id"], me):
            raise ApiError(400, "You invited them: it only works one way")
        self.run("INSERT OR IGNORE INTO referrals(friend, by_id, created) VALUES (?,?,?)", me, by["account_id"], now())
        self.notify(by["account_id"], "coins", f"{acc['username']} joined with your code: build 15 minutes together and you both get {EARN['friend']} coins and the Duo frame")
        return self.coins_page(me)

    # -- shop
    def owns(self, me: int, item: str, kind: str) -> bool:
        return SHOP.get(item, {}).get("kind") == kind and bool(self.one("SELECT 1 FROM owned WHERE account_id=? AND item=?", me, item))

    def shop(self, me: int):
        acc = self.account(me)
        mine = {r["item"] for r in self.q("SELECT item FROM owned WHERE account_id=?", me)}
        worn = {acc["frame"], acc["name_color"], acc["pointer"]}
        return {"coins": acc["coins"], "items": [dict(v, id=k, owned=k in mine, worn=k in worn and k in mine) for k, v in SHOP.items()]}

    def shop_buy(self, me: int, item: str):
        self.limit(me, "buy")
        if item not in SHOP:
            raise ApiError(404, "This isn't in the shop")
        if self.one("SELECT 1 FROM owned WHERE account_id=? AND item=?", me, item):
            raise ApiError(409, "You already have it")
        if not self.move_coins(me, -SHOP[item]["price"], "shop", f"buy:{item}", item, item=item):
            raise ApiError(400, "You don't have enough coins yet")
        return self.shop(me)

    def reply_helped(self, me: int, rid: int):
        """The author of a question thanks the reply that helped: one per question."""
        r = self.one("SELECT p.id, p.author, t.author AS asker, t.title, t.id AS root FROM posts p JOIN posts t ON t.id=p.parent WHERE p.id=? AND p.hidden=0", rid)
        if not r or r["asker"] != me:
            raise ApiError(403, "Only who asked can choose the answer that helped")
        if r["author"] == me:
            raise ApiError(400, "That's your own reply")
        if self.one("SELECT 1 FROM posts WHERE parent=? AND helped=1", r["root"]):
            raise ApiError(409, "You already chose the answer that helped")
        self.run("UPDATE posts SET helped=1 WHERE id=?", rid)
        # at most 3 a day with coins: two friends can't make a mine of it
        for i in range(3):
            if self.earn(r["author"], "helped", f"helped:{self.day()}:{i}", f"your answer helped in \"{r['title']}\""):
                break
        return {"ok": True}

    # -- Build Party: an hour when everyone builds on the same theme
    def party_now(self):
        return self.one("SELECT * FROM parties WHERE cancelled=0 AND starts<=? AND starts>? ORDER BY starts DESC LIMIT 1", now(), now() - PARTY_MINUTES * 60)

    def party(self, me: int = 0):
        p = self.one("SELECT * FROM parties WHERE cancelled=0 AND starts>? ORDER BY starts LIMIT 1", now() - PARTY_MINUTES * 60)
        if not p:
            return {"party": None}
        going = self.q("SELECT account_id FROM party_going WHERE party_id=?", p["id"])
        return {"party": {"id": p["id"], "theme": p["theme"], "starts": p["starts"], "minutes": PARTY_MINUTES, "now": p["starts"] <= now(), "coins": EARN["party"],
                          "going": len(going), "me": any(g["account_id"] == me for g in going), "faces": [self.card(g["account_id"]) for g in going[:5]]}}

    def party_join(self, me: int, on: bool):
        p = self.party(me)["party"]
        if not p:
            raise ApiError(404, "There is no Build Party planned")
        if on:
            self.run("INSERT OR IGNORE INTO party_going(party_id, account_id) VALUES (?,?)", p["id"], me)
        else:
            self.run("DELETE FROM party_going WHERE party_id=? AND account_id=? AND seconds=0", p["id"], me)
        return self.party(me)

    def party_reminder(self, me: int):
        p = self.one("""SELECT p.* FROM parties p JOIN party_going g ON g.party_id=p.id WHERE g.account_id=? AND g.reminded=0 AND p.cancelled=0
                        AND p.starts BETWEEN ? AND ?""", me, now() - 20 * 60, now() + 10 * 60)
        if p:
            self.run("UPDATE party_going SET reminded=1 WHERE party_id=? AND account_id=?", p["id"], me)
            self.notify(me, "party", f"The Build Party {'has started' if p['starts'] <= now() else 'starts in a few minutes'}: {p['theme']}")

    def reward_party(self, p, who: int, dt: int):
        self.run("INSERT OR IGNORE INTO party_going(party_id, account_id, reminded) VALUES (?,?,1)", p["id"], who)
        self.run("UPDATE party_going SET seconds=seconds+? WHERE party_id=? AND account_id=?", dt, p["id"], who)
        if self.one("SELECT seconds FROM party_going WHERE party_id=? AND account_id=?", p["id"], who)["seconds"] >= TOGETHER:
            self.earn(who, "party", f"party:{p['id']}", "you took part in the Build Party")

    def party_set(self, me: int, body):
        self.need(me, "notice")
        if body.get("cancel"):
            self.run("UPDATE parties SET cancelled=1 WHERE starts>?", now() - PARTY_MINUTES * 60)
            self.log(me, "party cancelled")
            return self.party(me)
        theme = clean_text(body.get("theme"), "theme")
        starts = body.get("starts")
        if not isinstance(starts, int) or not now() - 60 <= starts <= now() + 60 * DAY:
            raise ApiError(400, "Pick a day and a time in the next 60 days")
        p = self.party(me)["party"]
        if p and not p["now"]:  # the next one changes: who was coming stays
            self.run("UPDATE parties SET theme=?, starts=? WHERE id=?", theme, starts, p["id"])
            self.run("UPDATE party_going SET reminded=0 WHERE party_id=?", p["id"])
        elif p:
            raise ApiError(400, "A Build Party is going on right now")
        else:
            self.run("INSERT INTO parties(theme, starts) VALUES (?,?)", theme, starts)
        self.log(me, "party planned", None, f"{theme}, {time.strftime('%d %b %H:%M', time.gmtime(starts))} UTC")
        return self.party(me)

    # -- a team's to-do list
    def tasks(self, me: int, tid: int):
        self.my_team(me, tid)
        return {"tasks": [{"id": r["id"], "text": r["text"], "done": bool(r["done"]), "who": r["who"], "who_name": self.name_of(r["who"]) if r["who"] else "",
                           "by": r["by_id"], "created": r["created"]}
                          for r in self.q("SELECT * FROM team_tasks WHERE team_id=? ORDER BY done, id", tid)]}

    def task_person(self, tid: int, who) -> int:
        if not who:
            return 0
        if not isinstance(who, int) or not self.member(tid, who):
            raise ApiError(400, "They aren't in the team")
        return who

    def task_add(self, me: int, tid: int, body):
        self.my_team(me, tid)
        self.can_write(me)
        self.limit(me, "task")
        text = clean_text(body.get("text"), "task")
        self.check_words(text)
        if self.one("SELECT COUNT(*) AS n FROM team_tasks WHERE team_id=?", tid)["n"] >= MAX_TASKS:
            raise ApiError(400, f"A list has {MAX_TASKS} things at most: remove the done ones")
        self.run("INSERT INTO team_tasks(team_id, text, who, by_id, created) VALUES (?,?,?,?,?)", tid, text, self.task_person(tid, body.get("who")), me, now())
        return self.tasks(me, tid)

    def task_set(self, me: int, tid: int, task: int, body):
        self.my_team(me, tid)
        self.limit(me, "task")
        r = self.one("SELECT * FROM team_tasks WHERE id=? AND team_id=?", task, tid)
        if not r:
            raise ApiError(404, "It isn't in the list anymore")
        who = self.task_person(tid, body["who"]) if "who" in body else r["who"]
        self.run("UPDATE team_tasks SET done=?, who=? WHERE id=?", 1 if body.get("done", bool(r["done"])) else 0, who, task)
        if who and who not in (me, r["who"]):
            self.notify(who, "team", f"{self.name_of(me)} gave you something to do: {r['text']}", tid)
        return self.tasks(me, tid)

    def task_remove(self, me: int, tid: int, task: int):
        self.my_team(me, tid)
        self.run("DELETE FROM team_tasks WHERE id=? AND team_id=?", task, tid)
        return self.tasks(me, tid)

    # -- crash reports: sent by the player after a yes, also without a login (the game may crash before it)
    def crash(self, body):
        address = getattr(self.request, "address", "")
        self.limit(address, "crash")
        text = body.get("text")
        if not isinstance(text, str) or not 40 <= len(text) <= 12000:
            raise ApiError(400, "Bad report")
        text = "".join(ch for ch in text if ch == "\n" or unicodedata.category(ch)[0] != "C")
        text = re.sub(r"(?i)([a-z]:[\\/]+users[\\/]+)[^\\/\n]+", r"\1...", text)  # never the Windows name
        text = re.sub(r"(/home/|/Users/)[^/\n]+", r"\1...", text)
        code = re.search(r"Exception Code: (\w+)", text)
        frames = [m for m in re.findall(r"^- ([\w .\-]+\.(?:dll|exe) \+ 0x[0-9a-f]+)(?: \((.{1,160}?)\))?", text, re.M | re.I)]
        where = frames[0] if frames else ("?", "")
        sig = hashlib.sha256(f"{code[1] if code else '?'} {where[0].lower()}".encode()).hexdigest()[:16]
        nexlevel = 1 if re.search(r"^- forg3studios\.nexlevel\.dll|^Faulty Module: .*forg3studios\.nexlevel", text, re.M) else 0
        title = (where[1] or where[0])[:90]
        version = re.sub(r"[^\w.\-]", "", str(body.get("version") or ""))[:16]
        doing = clean_text(str(body.get("doing") or "")[:80], "info", required=False)
        keep = self.one("SELECT COUNT(*) AS n FROM crashes WHERE sig=?", sig)["n"] < 30  # the first ones in full, then only the count
        self.run("INSERT INTO crashes(sig, title, version, doing, nexlevel, text, account_id, created) VALUES (?,?,?,?,?,?,?,?)",
                 sig, title, version, doing, nexlevel, text if keep else "", self.viewer(), now())
        self.run("DELETE FROM crashes WHERE created<?", now() - 90 * DAY)
        return {"ok": True}

    def admin_crashes(self, me: int):
        self.need(me, "log")
        out = []
        for r in self.q("""SELECT c.sig, COUNT(*) AS n, COUNT(DISTINCT CASE WHEN account_id THEN account_id ELSE -id END) AS players, MAX(c.id) AS last, MIN(created) AS first,
                           MAX(created) AS newest, MAX(nexlevel) AS nexlevel, s.fixed FROM crashes c LEFT JOIN crash_state s ON s.sig=c.sig
                           GROUP BY c.sig ORDER BY s.fixed IS NOT NULL, players DESC, last DESC LIMIT 60"""):
            last = self.one("SELECT title, version, doing FROM crashes WHERE id=?", r["last"])
            versions = [v["version"] for v in self.q("SELECT DISTINCT version FROM crashes WHERE sig=? ORDER BY version DESC LIMIT 4", r["sig"])]
            out.append({"sig": r["sig"], "title": last["title"], "doing": last["doing"], "count": r["n"], "players": r["players"], "first": r["first"], "last": r["newest"],
                        "versions": versions, "nexlevel": bool(r["nexlevel"]), "fixed": bool(r["fixed"])})
        return {"crashes": out}

    def admin_crash(self, me: int, sig: str):
        self.need(me, "log")
        r = self.one("SELECT * FROM crashes WHERE sig=? AND text!='' ORDER BY id DESC LIMIT 1", sig)
        if not r:
            raise ApiError(404, "Not found")
        return {"sig": sig, "text": r["text"], "doing": r["doing"], "version": r["version"]}

    def admin_crash_set(self, me: int, sig: str, body):
        self.need(me, "log")
        if body.get("fixed", True):
            self.run("INSERT OR IGNORE INTO crash_state(sig, fixed) VALUES (?,?)", sig, now())
        else:
            self.run("DELETE FROM crash_state WHERE sig=?", sig)
        self.log(me, "crash fixed" if body.get("fixed", True) else "crash open again", None, sig)
        return self.admin_crashes(me)

    # -- appeals: who is muted can ask the staff to think again
    def appeal(self, me: int, body):
        if self.account(me)["muted_until"] <= now():
            raise ApiError(400, "You aren't muted")
        if self.one("SELECT 1 FROM appeals WHERE account_id=? AND status='open'", me):
            raise ApiError(409, "You already asked: the staff will answer")
        self.limit(me, "appeal")
        self.run("INSERT INTO appeals(account_id, text, created) VALUES (?,?,?)", me, clean_text(body.get("text"), "appeal"), now())
        return {"ok": True}

    def admin_appeals(self, me: int):
        self.need(me, "mute")
        out = []
        for r in self.q("SELECT * FROM appeals ORDER BY status!='open', id DESC LIMIT 40"):
            acc = self.account(r["account_id"])
            last = self.one("SELECT staff, detail, created FROM staff_log WHERE target=? AND action='mute' ORDER BY id DESC LIMIT 1", r["account_id"])
            out.append(dict(self.card(r["account_id"]), id=r["id"], text=r["text"], created=r["created"], status=r["status"], answer=r["answer"],
                            by=self.name_of(r["staff"]) if r["staff"] else "", muted_until=acc["muted_until"] if acc["muted_until"] > now() else 0,
                            muted_by=self.name_of(last["staff"]) if last else "", muted_for=last["detail"] if last else "", muted_by_me=bool(last and last["staff"] == me)))
        return {"appeals": out}

    def admin_appeal(self, me: int, aid: int, body):
        self.need(me, "mute")
        r = self.one("SELECT * FROM appeals WHERE id=? AND status='open'", aid)
        if not r:
            raise ApiError(404, "Someone already answered")
        self.above(me, r["account_id"])
        accept = bool(body.get("accept"))
        answer = clean_text(body.get("answer", ""), "answer", required=False)
        self.run("UPDATE appeals SET status=?, staff=?, answer=?, closed=? WHERE id=?", "accepted" if accept else "refused", me, answer, now(), aid)
        if accept:
            self.run("UPDATE accounts SET muted_until=0 WHERE account_id=?", r["account_id"])
        self.notify(r["account_id"], "warning", ("The staff thought again: you can write" if accept else "The staff read your appeal, the mute stays") + (f". {answer}" if answer else ""))
        self.log(me, "appeal accepted" if accept else "appeal refused", r["account_id"], answer)
        return self.admin_appeals(me)

    # -- the staff panel's big pages
    def rooms(self):
        """Rooms with players who are logged in. Never the code: the staff can't walk into a room unseen."""
        rooms = {}
        for acc, p in list(self.presence.items()):
            if p["code"] and self.online(acc):
                rooms.setdefault(p["code"], []).append((acc, p))
        return rooms

    def admin_rooms(self, me: int):
        self.staff_only(me)
        out = []
        for people in self.rooms().values():
            level = next((p["level"] for _, p in people if p["level"]), "")
            out.append({"level": level, "players": [self.card(a) for a, _ in people[:16]], "count": len(people)})
        out.sort(key=lambda r: -r["count"])
        return {"rooms": out}

    def server_health(self):
        """Processor, memory and disk in %, None where the system doesn't say."""
        out = {"cpu": None, "memory": None, "disk": None}
        try:
            out["cpu"] = min(100, round(os.getloadavg()[0] / (os.cpu_count() or 1) * 100))
            with open("/proc/meminfo", encoding="ascii") as f:
                mem = {line.split(":")[0]: int(line.split()[1]) for line in f}
            out["memory"] = round(100 - mem["MemAvailable"] / mem["MemTotal"] * 100)
            d = os.statvfs("/")
            out["disk"] = round(100 - d.f_bavail / d.f_blocks * 100)
        except (OSError, AttributeError, KeyError, ValueError, IndexError):
            pass
        return out

    def admin_overview(self, me: int):
        self.staff_only(me)
        rooms = self.rooms()
        days = {r["day"]: r["n"] for r in self.q("SELECT day, COUNT(*) AS n FROM daily WHERE day>=? GROUP BY day", self.day(now() - 13 * DAY))}
        self.run("DELETE FROM daily WHERE day<?", self.day(now() - 60 * DAY))
        answer = self.one("SELECT AVG(closed-created) AS n FROM reports WHERE closed>?", now() - 7 * DAY)["n"]
        groups = self.report_groups(me) if self.can(me, "reports") else []
        staff = [a for a in sorted(self.admins) if self.account(a)] + [r["account_id"] for r in self.q("SELECT account_id FROM staff") if r["account_id"] not in self.admins]
        return dict(self.admin_stats(me), people_in_rooms=sum(len(p) for p in rooms.values()), days=[days.get(self.day(now() - i * DAY), 0) for i in range(13, -1, -1)],
                    answer_minutes=round(answer / 60) if answer else 0, urgent=sum(1 for g in groups if g["urgent"]),
                    oldest_report=min((g["created"] for g in groups), default=0), server=self.server_health(),
                    staff=[dict(self.card(a), role=self.staff_role(a), online=bool(self.online(a))) for a in staff])

    def reported(self, kind: str, target: int):
        """(author, hidden) of what was reported; author 0: it isn't there anymore."""
        if kind == "profile":
            return target, 0
        table = self.TABLES.get(kind)
        row = self.one(f"SELECT {self.AUTHOR[table]} AS a, hidden FROM {table} WHERE id=?", target) if table else None
        return (row["a"], row["hidden"]) if row else (0, 0)

    def report_groups(self, me: int, closed: bool = False):
        """Reports about the same thing are one: how many players, who is on it."""
        self.need(me, "reports")
        out = []
        where, order = ("resolved=1", "MAX(closed) DESC") if closed else ("resolved=0", "COUNT(*) DESC, MIN(id)")
        for r in self.q(f"""SELECT kind, target, COUNT(*) AS n, MIN(created) AS created, MAX(claimed) AS claimed, MAX(id) AS last, MAX(outcome) AS outcome,
                            MAX(closed_by) AS closed_by FROM reports WHERE {where} GROUP BY kind, target ORDER BY {order} LIMIT 60"""):
            who, _ = self.reported(r["kind"], r["target"])
            reason = self.one("SELECT reason FROM reports WHERE id=?", r["last"])["reason"]
            out.append({"kind": r["kind"], "target": r["target"], "count": r["n"], "created": r["created"], "reason": reason, "about": who,
                        "about_name": self.name_of(who) if who else "", "about_avatar": self.avatar_of(who) if who else {},
                        "claimed": r["claimed"], "claimed_name": self.name_of(r["claimed"]) if r["claimed"] else "", "outcome": r["outcome"],
                        "closed_by": self.name_of(r["closed_by"]) if r["closed_by"] else "",
                        "urgent": not closed and (r["n"] >= 3 or r["kind"] in ("message", "team_message") or now() - r["created"] > DAY)})
        out.sort(key=lambda g: not g["urgent"])
        return out

    def record_of(self, account_id: int):
        """How often reports against someone were right, and what the staff did before."""
        mine = []
        for r in self.q("SELECT kind, target, MAX(outcome) AS outcome FROM reports GROUP BY kind, target"):
            if self.reported(r["kind"], r["target"])[0] == account_id:
                mine.append(r["outcome"])
        count = lambda sql: self.one(sql, account_id)["n"]
        return {"reports": len(mine), "right": mine.count("right"), "warnings": count("SELECT COUNT(*) AS n FROM warnings WHERE account_id=?"),
                "mutes": count("SELECT COUNT(*) AS n FROM staff_log WHERE target=? AND action='mute'"),
                "bans": count("SELECT COUNT(*) AS n FROM staff_log WHERE target=? AND action='ban'")}

    def report_detail(self, me: int, kind: str, target: int):
        """One report with what was around it. A private chat is only shown because someone in it reported it."""
        self.need(me, "reports")
        rows = self.q("SELECT * FROM reports WHERE kind=? AND target=? ORDER BY id", kind, target)
        if not rows:
            raise ApiError(404, "Report not found")
        who, hidden = self.reported(kind, target)
        line = lambda r, author, text: {"id": r["id"], "name": self.name_of(author), "avatar": self.avatar_of(author), "text": text or "(picture)",
                                        "created": r["created"], "reported": r["id"] == target}
        context, title, size = [], "", {}
        if kind == "post":
            post = self.one("SELECT * FROM posts WHERE id=?", target)
            if post:
                root = post["parent"] or post["id"]
                title = (self.one("SELECT title FROM posts WHERE id=?", root) or {"title": ""})["title"]
                near = self.q("SELECT * FROM posts WHERE (id=?1 OR parent=?1) AND id<=?2 ORDER BY id DESC LIMIT 3", root, target)[::-1] + \
                    self.q("SELECT * FROM posts WHERE parent=? AND id>? ORDER BY id LIMIT 2", root, target)
                context = [line(r, r["author"], r["body"]) for r in near]
        elif kind in ("message", "team_message"):
            table = self.TABLES[kind]
            msg = self.one(f"SELECT * FROM {table} WHERE id=?", target)
            if msg:
                where, args = ("team_id=?", (msg["team_id"],)) if kind == "team_message" else \
                    ("((from_id=? AND to_id=?) OR (from_id=? AND to_id=?))", (msg["from_id"], msg["to_id"], msg["to_id"], msg["from_id"]))
                near = self.q(f"SELECT * FROM {table} WHERE {where} AND id<=? ORDER BY id DESC LIMIT 4", *args, target)[::-1] + \
                    self.q(f"SELECT * FROM {table} WHERE {where} AND id>? ORDER BY id LIMIT 2", *args, target)
                context = [line(r, r["from_id"], r["body"]) for r in near]
                if not self.one("SELECT 1 FROM staff_log WHERE staff=? AND action='read a reported chat' AND detail=? AND created>?", me, f"{kind} #{target}", now() - 3600):
                    self.log(me, "read a reported chat", who, f"{kind} #{target}")
        elif kind in ("recruit", "showcase"):
            r = self.one(f"SELECT * FROM {self.TABLES[kind]} WHERE id=?", target)
            if r:
                title = r["level_name"]
                context = [line(r, r["author"], r["description"] if kind == "recruit" else f"{r['level_name']}. Credits: {r['credits'] or 'nobody'}")]
        elif kind == "profile" and self.account(target):
            acc = self.account(target)
            context = [{"id": target, "name": acc["username"], "avatar": self.avatar_of(target), "text": acc["about"] or "(nothing written)", "created": acc["created"], "reported": True}]
        elif kind == "image":
            r = self.one("SELECT substr(data, 17, 8) AS size FROM images WHERE id=?", target)
            if r:
                size["w"], size["h"] = struct.unpack(">II", bytes(r["size"]))
        reporters = []
        for r in rows:
            past = self.one("SELECT COUNT(*) AS n, SUM(outcome='right') AS ok FROM reports WHERE reporter=? AND outcome!=''", r["reporter"])
            reporters.append(dict(self.card(r["reporter"]), reason=r["reason"], created=r["created"], judged=past["n"], right=past["ok"] or 0))
        acc = self.account(who) if who else None
        return {"kind": kind, "target": target, "title": title, "hidden": bool(hidden), "context": context, "reporters": reporters, "about": dict(
                    self.card(who), created=acc["created"], note=acc["staff_note"], can_act=who not in self.admins and who != me and self.rank(who) < self.rank(me),
                    muted=acc["muted_until"] > now(), banned=bool(acc["banned"]), **self.record_of(who)) if acc else None,
                "claimed": max(r["claimed"] for r in rows), "claimed_name": self.name_of(max(r["claimed"] for r in rows)) if any(r["claimed"] for r in rows) else "",
                "open": any(not r["resolved"] for r in rows), **size}

    def report_act(self, me: int, kind: str, target: int, body):
        """claim / leave it, answer who reported or who was reported, close it as right or wrong."""
        self.need(me, "reports")
        rows = self.q("SELECT * FROM reports WHERE kind=? AND target=? AND resolved=0", kind, target)
        action = body.get("action")
        if action in ("claim", "leave"):
            taken = max((r["claimed"] for r in rows), default=0)
            if action == "claim" and taken and taken != me:
                raise ApiError(409, f"{self.name_of(taken)} is already on it")
            self.run("UPDATE reports SET claimed=? WHERE kind=? AND target=? AND resolved=0", me if action == "claim" else 0, kind, target)
        elif action == "answer":
            text = clean_text(body.get("text"), "answer")
            who, _ = self.reported(kind, target)
            to = [who] if body.get("to") == "player" and who else sorted({r["reporter"] for r in self.q("SELECT reporter FROM reports WHERE kind=? AND target=?", kind, target)})
            for a in to:
                self.notify(a, "staff", f"From the NexLevel staff: {text}")
            self.log(me, "answered a report", who or None, text)
        elif action == "close":
            outcome = body.get("outcome")
            if outcome not in ("right", "wrong"):
                raise ApiError(400, "Was the report right or wrong?")
            self.run("UPDATE reports SET resolved=1, outcome=?, closed=?, closed_by=? WHERE kind=? AND target=? AND resolved=0", outcome, now(), me, kind, target)
            self.log(me, f"report {outcome}", self.reported(kind, target)[0] or None, f"{kind} #{target}")
        else:
            raise ApiError(400, "Bad action")
        return {"ok": True}

    def admin_file(self, me: int, target: int):
        """Everything about one player in order of time. Opening it is written in the log."""
        out = self.admin_user(me, target)
        acc, can_log = self.account(target), self.can(me, "log")
        events = [{"kind": "joined", "text": "First time on NexLevel", "detail": "", "created": acc["created"]}]
        if can_log:
            for r in self.q("SELECT * FROM staff_log WHERE target=? AND action NOT IN ('opened the file') ORDER BY id DESC LIMIT 40", target):
                events.append({"kind": "staff", "text": f"{r['action']} by {self.name_of(r['staff'])}", "detail": r["detail"], "created": r["created"]})
        for r in self.q("SELECT kind, target, COUNT(*) AS n, MAX(created) AS created, MAX(outcome) AS outcome, MAX(reason) AS reason FROM reports GROUP BY kind, target"):
            if self.reported(r["kind"], r["target"])[0] == target:
                how = {"right": ", it was right", "wrong": ", nothing wrong found"}.get(r["outcome"], "")
                events.append({"kind": "report", "text": f"Reported by {r['n']} player{'s' if r['n'] > 1 else ''}{how}", "detail": f"{r['kind']}: {r['reason']}"[:120], "created": r["created"]})
        for r in self.q("SELECT title, body, parent, created FROM posts WHERE author=? ORDER BY id DESC LIMIT 15", target):
            events.append({"kind": "post", "text": "Replied in the Forum" if r["parent"] else "Posted in the Forum", "detail": (r["title"] or r["body"])[:100], "created": r["created"]})
        for r in self.q("SELECT level_name, created FROM showcase WHERE author=? ORDER BY id DESC LIMIT 8", target):
            events.append({"kind": "post", "text": "Showed a level", "detail": r["level_name"], "created": r["created"]})
        for r in self.q("SELECT text, status, created FROM appeals WHERE account_id=? ORDER BY id DESC LIMIT 5", target):
            events.append({"kind": "appeal", "text": f"Appeal {r['status']}", "detail": r["text"][:100], "created": r["created"]})
        events.sort(key=lambda e: -e["created"])
        friends = self.one("SELECT COUNT(*) AS n FROM friendships WHERE a=? OR b=?", target, target)["n"]
        hours = self.one("SELECT COALESCE(SUM(seconds), 0) AS n FROM together WHERE a=? OR b=?", target, target)["n"] // 3600
        if target != me and not self.one("SELECT 1 FROM staff_log WHERE staff=? AND target=? AND action='opened the file' AND created>?", me, target, now() - 3600):
            self.log(me, "opened the file", target)
        return dict(out, events=events[:60], record=self.record_of(target), coins=acc["coins"] if me in self.admins else None,
                    facts={"hours": hours, "objects": acc["objects_placed"], "friends": friends, "rooms": acc["rooms_hosted"],
                           "reports_made": self.one("SELECT COUNT(*) AS n FROM reports WHERE reporter=?", target)["n"]})

    def admin_shop(self, me: int):
        self.owner_only(me)
        n = lambda sql, *a: self.one(sql, *a)["n"] or 0
        today = now() - now() % DAY
        return {"circulation": n("SELECT SUM(coins) AS n FROM accounts"), "today": n("SELECT SUM(amount) AS n FROM coins WHERE amount>0 AND created>=?", today),
                "friends": n("SELECT COUNT(*) AS n FROM referrals WHERE done=1 AND created>?", now() - 7 * DAY), "sold": n("SELECT COUNT(*) AS n FROM owned"),
                "moves": [dict(self.card(r["account_id"]), amount=r["amount"], text=r["detail"] if r["kind"] != "shop" else f"got {r['detail']}",
                               by=self.name_of(r["staff"]) if r["staff"] else "", created=r["created"]) for r in self.q("SELECT * FROM coins ORDER BY id DESC LIMIT 60")],
                "loved": [{"id": r["item"], "count": r["n"]} for r in self.q("SELECT item, COUNT(*) AS n FROM owned GROUP BY item ORDER BY n DESC, item LIMIT 8")]}

    def admin_coins(self, me: int, body):
        self.owner_only(me)
        name = str(body.get("username") or "").strip()
        acc = self.one("SELECT account_id FROM accounts WHERE username=? COLLATE NOCASE OR CAST(account_id AS TEXT)=?", name, name)
        if not acc:
            raise ApiError(404, "No player with this name")
        amount = body.get("amount")
        if not isinstance(amount, int) or not amount or abs(amount) > 5000:
            raise ApiError(400, "From 1 to 5000 coins")
        reason = clean_text(body.get("reason"), "info")
        if not self.move_coins(acc["account_id"], amount, "staff", f"staff:{secrets.token_hex(8)}", reason, staff=me):
            raise ApiError(400, "They don't have that many coins")
        self.notify(acc["account_id"], "coins", f"{'+' if amount > 0 else ''}{amount} coins from the staff: {reason}")
        self.log(me, "coins", acc["account_id"], f"{amount:+d}: {reason}")
        return self.admin_shop(me)

    # -- system notices (e.g. "server restart in 10 minutes"): shown to everyone running the mod
    def notice(self):
        if self.build_keys and self.request.shows_rules and self.mod_version() < LOCKED_SINCE:
            # An old or copied mod: it shows this once a day (each notice id is shown once).
            return {"notice": {"id": 2_000_000_000 + now() // DAY, "text": BLOCKED, "created": now(), "expires": now() + DAY}}
        r = self.one("SELECT id, text, created, expires FROM notices WHERE expires>? ORDER BY id DESC LIMIT 1", now())
        return {"notice": dict(r) if r else None}

    def notice_set(self, me: int, body):
        self.need(me, "notice")
        text = clean_text(body.get("text"), "notice")
        try:
            minutes = int(body.get("minutes", 30))
        except (TypeError, ValueError):
            raise ApiError(400, "Bad duration")
        minutes = max(1, min(minutes, 7 * 24 * 60))
        nid = self.run("INSERT INTO notices(text, created, expires) VALUES (?,?,?)", text, now(), now() + minutes * 60)
        self.log(me, "notice", None, text)
        return {"id": nid}

    def notice_clear(self, me: int):
        self.need(me, "notice")
        self.run("UPDATE notices SET expires=? WHERE expires>?", now(), now())
        return {"ok": True}

    # -- routing: (method, regex) -> handler(me, match, body, params, headers)
    def routes(self):
        need = self.who
        return [
            ("POST", r"/v1/auth", lambda m, b, p, h: self.auth(b)),
            ("GET", r"/v1/me", lambda m, b, p, h: self.me(need(h))),
            ("POST", r"/v1/me/picture", lambda m, b, p, h: self.picture_upload(need(h), b)),
            ("PUT", r"/v1/me", lambda m, b, p, h: self.update_profile(need(h), b)),
            ("POST", r"/v1/me/activity", lambda m, b, p, h: self.activity(need(h), b)),
            ("GET", r"/v1/profile/(\d+)", lambda m, b, p, h: self.profile_for(int(m[1]), h)),
            ("GET", r"/v1/creators", lambda m, b, p, h: self.creators()),
            ("PUT", r"/v1/admin/creators", lambda m, b, p, h: self.creators_set(need(h), b)),
            ("POST", r"/v1/admin/creators/picture", lambda m, b, p, h: self.creators_picture(need(h), b)),
            ("GET", r"/v1/site", lambda m, b, p, h: self.site()),
            ("GET", r"/v1/admin/site", lambda m, b, p, h: self.site_edit(need(h))),
            ("PUT", r"/v1/admin/site", lambda m, b, p, h: self.site_set(need(h), b)),
            ("GET", r"/v1/account", lambda m, b, p, h: self.account_named(p)),
            ("GET", r"/v1/recruit", lambda m, b, p, h: self.recruit_list(p, h)),
            ("POST", r"/v1/recruit", lambda m, b, p, h: self.recruit_create(need(h), b)),
            ("POST", r"/v1/recruit/(\d+)/apply", lambda m, b, p, h: self.recruit_apply(need(h), int(m[1]), b)),
            ("GET", r"/v1/recruit/(\d+)/applications", lambda m, b, p, h: self.recruit_applications(need(h), int(m[1]))),
            ("POST", r"/v1/recruit/(\d+)/applications/(\d+)", lambda m, b, p, h: self.recruit_answer(need(h), int(m[1]), int(m[2]), b)),
            ("POST", r"/v1/recruit/(\d+)/close", lambda m, b, p, h: self.recruit_close(need(h), int(m[1]))),
            ("GET", r"/v1/showcase", lambda m, b, p, h: self.showcase_list(p)),
            ("POST", r"/v1/showcase", lambda m, b, p, h: self.showcase_create(need(h), b)),
            ("POST", r"/v1/showcase/(\d+)/like", lambda m, b, p, h: self.showcase_like(need(h), int(m[1]), True)),
            ("DELETE", r"/v1/showcase/(\d+)/like", lambda m, b, p, h: self.showcase_like(need(h), int(m[1]), False)),
            ("GET", r"/v1/forum", lambda m, b, p, h: self.forum_list(p, h)),
            ("POST", r"/v1/forum", lambda m, b, p, h: self.forum_post(need(h), b)),
            ("GET", r"/v1/forum/(\d+)", lambda m, b, p, h: self.forum_thread(int(m[1]), h)),
            ("POST", r"/v1/forum/(\d+)/like", lambda m, b, p, h: self.forum_like(need(h), int(m[1]), True)),
            ("DELETE", r"/v1/forum/(\d+)/like", lambda m, b, p, h: self.forum_like(need(h), int(m[1]), False)),
            ("POST", r"/v1/forum/(\d+)/reply", lambda m, b, p, h: self.forum_reply(need(h), int(m[1]), b)),
            ("POST", r"/v1/report", lambda m, b, p, h: self.report(need(h), b)),
            ("GET", r"/v1/notifications", lambda m, b, p, h: self.notifications(need(h), p)),
            ("POST", r"/v1/notifications/read", lambda m, b, p, h: self.notifications_read(need(h))),
            ("GET", r"/v1/admin/reports", lambda m, b, p, h: self.admin_reports(need(h))),
            ("POST", r"/v1/admin/hide", lambda m, b, p, h: self.admin_hide(need(h), b)),
            ("POST", r"/v1/admin/pin", lambda m, b, p, h: self.admin_pin(need(h), b)),
            ("POST", r"/v1/admin/ban", lambda m, b, p, h: self.admin_ban(need(h), b)),
            ("POST", r"/v1/image", lambda m, b, p, h: self.image_upload(need(h), b)),
            ("GET", r"/v1/image/(\d+)", lambda m, b, p, h: self.image_get(int(m[1]), h)),
            ("POST", r"/v1/attachment", lambda m, b, p, h: self.attachment_upload(need(h), b)),
            ("GET", r"/v1/admin/images", lambda m, b, p, h: self.admin_images(need(h))),
            ("POST", r"/v1/admin/image", lambda m, b, p, h: self.admin_image(need(h), b)),
            ("GET", r"/v1/rules", lambda m, b, p, h: self.rules()),
            ("POST", r"/v1/me/rules", lambda m, b, p, h: self.rules_accept(need(h), b)),
            ("GET", r"/v1/admin/stats", lambda m, b, p, h: self.admin_stats(need(h))),
            ("GET", r"/v1/admin/users", lambda m, b, p, h: self.admin_users(need(h), p)),
            ("GET", r"/v1/admin/pictures", lambda m, b, p, h: self.admin_pictures(need(h))),
            ("POST", r"/v1/admin/picture", lambda m, b, p, h: self.admin_picture(need(h), b)),
            ("POST", r"/v1/admin/resolve", lambda m, b, p, h: self.admin_resolve(need(h), b)),
            ("GET", r"/v1/users", lambda m, b, p, h: self.users_search(need(h), p)),
            ("GET", r"/v1/friends", lambda m, b, p, h: self.friends(need(h))),
            ("POST", r"/v1/friends/import", lambda m, b, p, h: self.friends_import(need(h), b)),
            ("POST", r"/v1/friends/(\d+)", lambda m, b, p, h: self.friend_add(need(h), int(m[1]))),
            ("DELETE", r"/v1/friends/(\d+)", lambda m, b, p, h: self.friend_remove(need(h), int(m[1]))),
            ("POST", r"/v1/me/presence", lambda m, b, p, h: self.presence_set(need(h), b)),
            ("POST", r"/v1/invites", lambda m, b, p, h: self.invite(need(h), b)),
            ("DELETE", r"/v1/invites/(\d+)", lambda m, b, p, h: self.invite_dismiss(need(h), int(m[1]))),
            ("GET", r"/v1/inbox", lambda m, b, p, h: self.inbox(need(h))),
            ("GET", r"/v1/messages", lambda m, b, p, h: self.conversations(need(h))),
            ("GET", r"/v1/messages/(\d+)", lambda m, b, p, h: self.conversation(need(h), int(m[1]), p)),
            ("DELETE", r"/v1/messages/(\d+)/(\d+)", lambda m, b, p, h: self.message_delete(need(h), int(m[1]), int(m[2]))),
            ("DELETE", r"/v1/teams/(\d+)/messages/(\d+)", lambda m, b, p, h: self.team_message_delete(need(h), int(m[1]), int(m[2]))),
            ("POST", r"/v1/messages/(\d+)", lambda m, b, p, h: self.message_send(need(h), int(m[1]), b)),
            ("GET", r"/v1/admin/user/(\d+)", lambda m, b, p, h: self.admin_user(need(h), int(m[1]))),
            ("POST", r"/v1/admin/user/(\d+)", lambda m, b, p, h: self.admin_user_action(need(h), int(m[1]), b)),
            ("GET", r"/v1/admin/content", lambda m, b, p, h: self.admin_content(need(h), p)),
            ("GET", r"/v1/admin/log", lambda m, b, p, h: self.admin_log(need(h))),
            ("GET", r"/v1/admin/staff", lambda m, b, p, h: self.staff_list(need(h))),
            ("POST", r"/v1/admin/staff", lambda m, b, p, h: self.staff_set(need(h), b)),
            ("DELETE", r"/v1/admin/staff/(\d+)", lambda m, b, p, h: self.staff_remove(need(h), int(m[1]))),
            ("GET", r"/v1/teams", lambda m, b, p, h: self.teams(need(h))),
            ("POST", r"/v1/teams", lambda m, b, p, h: self.team_create(need(h), b)),
            ("GET", r"/v1/teams/(\d+)", lambda m, b, p, h: self.team(need(h), int(m[1]))),
            ("PUT", r"/v1/teams/(\d+)", lambda m, b, p, h: self.team_edit(need(h), int(m[1]), b)),
            ("POST", r"/v1/teams/(\d+)/invite", lambda m, b, p, h: self.team_invite(need(h), int(m[1]), b)),
            ("POST", r"/v1/teams/(\d+)/join", lambda m, b, p, h: self.team_join(need(h), int(m[1]))),
            ("DELETE", r"/v1/teams/(\d+)/members/(\d+)", lambda m, b, p, h: self.team_leave(need(h), int(m[1]), int(m[2]))),
            ("GET", r"/v1/teams/(\d+)/messages", lambda m, b, p, h: self.team_messages(need(h), int(m[1]), p)),
            ("POST", r"/v1/teams/(\d+)/messages", lambda m, b, p, h: self.team_send(need(h), int(m[1]), b)),
            ("POST", r"/v1/teams/(\d+)/room", lambda m, b, p, h: self.team_room(need(h), int(m[1]), b)),
            ("GET", r"/v1/notice", lambda m, b, p, h: self.notice()),
            ("POST", r"/v1/admin/notice", lambda m, b, p, h: self.notice_set(need(h), b)),
            ("DELETE", r"/v1/admin/notice", lambda m, b, p, h: self.notice_clear(need(h))),
            ("GET", r"/v1/coins", lambda m, b, p, h: self.coins_page(need(h))),
            ("POST", r"/v1/coins/code", lambda m, b, p, h: self.use_code(need(h), b)),
            ("GET", r"/v1/shop", lambda m, b, p, h: self.shop(need(h))),
            ("POST", r"/v1/shop/([a-z0-9-]+)", lambda m, b, p, h: self.shop_buy(need(h), m[1])),
            ("POST", r"/v1/forum/(\d+)/helped", lambda m, b, p, h: self.reply_helped(need(h), int(m[1]))),
            ("GET", r"/v1/party", lambda m, b, p, h: self.party(self.viewer())),
            ("POST", r"/v1/party/going", lambda m, b, p, h: self.party_join(need(h), True)),
            ("DELETE", r"/v1/party/going", lambda m, b, p, h: self.party_join(need(h), False)),
            ("POST", r"/v1/admin/party", lambda m, b, p, h: self.party_set(need(h), b)),
            ("GET", r"/v1/teams/(\d+)/tasks", lambda m, b, p, h: self.tasks(need(h), int(m[1]))),
            ("POST", r"/v1/teams/(\d+)/tasks", lambda m, b, p, h: self.task_add(need(h), int(m[1]), b)),
            ("PUT", r"/v1/teams/(\d+)/tasks/(\d+)", lambda m, b, p, h: self.task_set(need(h), int(m[1]), int(m[2]), b)),
            ("DELETE", r"/v1/teams/(\d+)/tasks/(\d+)", lambda m, b, p, h: self.task_remove(need(h), int(m[1]), int(m[2]))),
            ("POST", r"/v1/crash", lambda m, b, p, h: self.crash(b)),
            ("POST", r"/v1/appeal", lambda m, b, p, h: self.appeal(need(h), b)),
            ("GET", r"/v1/admin/overview", lambda m, b, p, h: self.admin_overview(need(h))),
            ("GET", r"/v1/admin/appeals", lambda m, b, p, h: self.admin_appeals(need(h))),
            ("POST", r"/v1/admin/appeals/(\d+)", lambda m, b, p, h: self.admin_appeal(need(h), int(m[1]), b)),
            ("GET", r"/v1/admin/rooms", lambda m, b, p, h: self.admin_rooms(need(h))),
            ("GET", r"/v1/admin/crashes", lambda m, b, p, h: self.admin_crashes(need(h))),
            ("GET", r"/v1/admin/crashes/([0-9a-f]{16})", lambda m, b, p, h: self.admin_crash(need(h), m[1])),
            ("POST", r"/v1/admin/crashes/([0-9a-f]{16})", lambda m, b, p, h: self.admin_crash_set(need(h), m[1], b)),
            ("GET", r"/v1/admin/reported", lambda m, b, p, h: {"reports": self.report_groups(need(h), p.get("closed") == "1")}),
            ("GET", r"/v1/admin/reported/([a-z_]+)/(\d+)", lambda m, b, p, h: self.report_detail(need(h), m[1], int(m[2]))),
            ("POST", r"/v1/admin/reported/([a-z_]+)/(\d+)", lambda m, b, p, h: self.report_act(need(h), m[1], int(m[2]), b)),
            ("GET", r"/v1/admin/file/(\d+)", lambda m, b, p, h: self.admin_file(need(h), int(m[1]))),
            ("GET", r"/v1/admin/shop", lambda m, b, p, h: self.admin_shop(need(h))),
            ("POST", r"/v1/admin/coins", lambda m, b, p, h: self.admin_coins(need(h), b)),
            ("GET", r"/v1/challenge", lambda m, b, p, h: self.challenge()),
            ("GET", r"/v1/health", lambda m, b, p, h: {"ok": True}),
        ]

    def handle(self, method: str, path: str, headers, raw_body: bytes, address: str = ""):
        """Returns (status, json-able dict). Never raises."""
        self.request.address = address
        self.request.headers, self.request.viewer, self.request.fresh = headers, None, False
        self.request.shows_rules = str(headers.get("User-Agent") or "").startswith("NexLevel-mod/")  # 2.2.0+ add their version
        try:
            url = urllib.parse.urlsplit(path)
            self.limit(self.viewer() or address, "requests", REQUESTS)
            if url.path == "/v1/auth":
                self.limit(address, "auth", AUTH_PER_ADDRESS)
            if url.path.startswith("/v1/admin/"):
                self.staff_gate(method, url.path, headers)
            params = {k: v[0] for k, v in urllib.parse.parse_qs(url.query).items()}
            body = {}
            if raw_body:
                try:
                    body = json.loads(raw_body.decode("utf-8"))
                except (UnicodeDecodeError, json.JSONDecodeError):
                    raise ApiError(400, "Bad JSON")
                if not isinstance(body, dict):
                    raise ApiError(400, "Bad JSON")
            for verb, pattern, fn in self.routes():
                m = re.fullmatch(pattern, url.path)
                if m and verb == method:
                    return 200, fn(m, body, params, headers)
            raise ApiError(404, "Not found")
        except ApiError as e:
            return e.status, {"error": e.message, "code": e.code} if e.code else {"error": e.message}
        except (ValueError, KeyError, TypeError):
            return 400, {"error": "Bad request"}
        except Exception as e:  # never leak details to clients
            print("internal error:", repr(e), flush=True)
            return 500, {"error": "Server error"}


# ---------------------------------------------------------------- HTTP

MAX_BODY = 16 * 1024
MAX_IMAGE_BODY = 600 * 1024  # POST /v1/image only (a base64 PNG)


def read_build_keys(path: str):
    """One key (64 hex digits) per line; # starts a comment. No file or no keys: open to any mod. A wrong line stops the server."""
    if not path or not os.path.exists(path):
        return []
    keys = []
    with open(path, encoding="ascii", errors="replace") as f:
        for n, line in enumerate(f, 1):
            line = line.strip()
            if not line or line.startswith("#"):
                continue
            if not re.fullmatch(r"[0-9a-fA-F]{64}", line):
                raise SystemExit(f"{path}: line {n} is not a key (64 hex digits)")
            keys.append(bytes.fromhex(line))
    return keys


def make_handler(service: Community):
    class Handler(BaseHTTPRequestHandler):
        server_version = "NexLevelCommunity/1"
        timeout = 30  # a connection that sends nothing doesn't keep a thread

        def _serve(self, method):
            length = self.headers.get("Content-Length") or "0"
            length = int(length) if length.isascii() and length.isdigit() else MAX_IMAGE_BODY + 1
            # Caddy adds the address it saw as the last one; what the client wrote before it isn't trusted
            address = (self.headers.get("X-Forwarded-For") or self.client_address[0]).split(",")[-1].strip()
            limit = MAX_IMAGE_BODY if self.path in ("/v1/image", "/v1/me/picture", "/v1/attachment", "/v1/admin/creators/picture") else MAX_BODY
            if length > limit:
                status, data = 413, {"error": "Too big"}
            else:
                raw = self.rfile.read(length) if length else b""
                status, data = service.handle(method, self.path, self.headers, raw, address)
            if isinstance(data, dict) and RAW in data:  # a picture, not JSON
                out, ctype = data[RAW]
                self.send_response(status)
                self.send_header("Content-Type", ctype)
                self.send_header("Cache-Control", "private, max-age=86400")  # some pictures are for a few people only
                self.send_header("Content-Length", str(len(out)))
                self.end_headers()
                self.wfile.write(out)
                return
            out = json.dumps(data).encode()
            self.send_response(status)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(out)))
            self.end_headers()
            self.wfile.write(out)

        def do_GET(self):
            self._serve("GET")

        def do_POST(self):
            self._serve("POST")

        def do_PUT(self):
            self._serve("PUT")

        def do_DELETE(self):
            self._serve("DELETE")

        def log_message(self, fmt, *args):  # no IPs or tokens in the log
            pass

    return Handler


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="127.0.0.1")
    ap.add_argument("--port", type=int, default=8090)
    args = ap.parse_args()
    admins = [a for a in os.environ.get("NEXLEVEL_ADMINS", "").split(",") if a.strip()]
    words = WordFilter.from_file(os.environ.get("NEXLEVEL_WORDS", "")).words
    service = Community(os.environ.get("NEXLEVEL_DB", "community.db"), admins=admins, words=words,
                        build_keys=read_build_keys(os.environ.get("NEXLEVEL_BUILD_KEYS", "")))
    httpd = ThreadingHTTPServer((args.host, args.port), make_handler(service))
    print(f"NexLevel community server on {args.host}:{args.port} ({'official builds only' if service.build_keys else 'open to any mod'})", flush=True)
    httpd.serve_forever()


if __name__ == "__main__":
    main()
