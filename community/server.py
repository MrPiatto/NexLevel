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
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

DAY = 86400
RAW = "__raw__"  # handler result key: (bytes, content type) sent as is
MAX_IMAGE = 400 * 1024
SESSION_TTL = 30 * DAY
RECRUIT_TTL = 14 * DAY
ROLES = ("decorator", "layout", "playtester")
LOOKING_FOR = ("building", "deco", "layout", "playtesting", "nothing")
SKILLS = ("layout", "deco", "effects", "gameplay", "playtesting")
CATEGORIES = ("help", "feedback", "showoff", "offtopic")
FREE_FRAMES = ("none", "violet", "neon")
# Which skill or "looking for" a recruit role is for (notifications).
ROLE_MATCH = {"decorator": ("deco",), "layout": ("layout",), "playtester": ("playtesting",)}
# Actions per account and window (seconds): anti-spam.
LIMITS = {
    "post": (5, 600), "reply": (20, 600), "recruit": (3, DAY), "apply": (20, DAY),
    "showcase": (5, DAY), "report": (20, DAY), "friend": (60, DAY), "message": (60, 600), "invite": (40, 3600), "search": (120, 3600), "image": (30, DAY), "room": (30, DAY), "objects": (120, 3600), "like": (120, 3600), "profile": (30, 3600), "auth": (10, 600),
}
MAX = {"dm": 500, "code": 24, "notice": 140, "title": 80, "body": 2000, "about": 300, "level_name": 40, "info": 80, "credits": 120, "message": 300, "reason": 300}

SCHEMA = """
PRAGMA journal_mode=WAL;
CREATE TABLE IF NOT EXISTS accounts (
    account_id INTEGER PRIMARY KEY, user_id INTEGER, username TEXT NOT NULL, created INTEGER NOT NULL,
    banned INTEGER NOT NULL DEFAULT 0, about TEXT NOT NULL DEFAULT '', looking_for TEXT NOT NULL DEFAULT 'nothing',
    skills TEXT NOT NULL DEFAULT '{}', frame TEXT NOT NULL DEFAULT 'none',
    notify TEXT NOT NULL DEFAULT '{"requests":true,"replies":true,"applications":true}',
    rooms_hosted INTEGER NOT NULL DEFAULT 0, objects_placed INTEGER NOT NULL DEFAULT 0, collabs INTEGER NOT NULL DEFAULT 0);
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
CREATE INDEX IF NOT EXISTS idx_posts_parent ON posts(parent, id);
CREATE INDEX IF NOT EXISTS idx_notif_account ON notifications(account_id, id);
"""


class ApiError(Exception):
    def __init__(self, status: int, message: str):
        super().__init__(message)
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
    def __init__(self, db_path: str, admins=(), words=(), verify=argon_check):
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
                    "ALTER TABLE posts ADD COLUMN reply_to INTEGER"):
            try:
                self.db.execute(sql)
            except sqlite3.OperationalError:
                pass
        self.lock = threading.Lock()
        self.admins = {int(a) for a in admins}
        self.filter = WordFilter(words)
        self.verify = verify
        self.hits: dict[tuple[int, str], list[float]] = {}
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

    def limit(self, account_id: int, action: str):
        count, window = LIMITS[action]
        key = (account_id, action)
        t = time.time()
        with self.lock:
            recent = [x for x in self.hits.get(key, []) if t - x < window]
            if len(recent) >= count:
                raise ApiError(429, "Slow down a little and try again later")
            recent.append(t)
            self.hits[key] = recent

    def check_words(self, *texts):
        if self.filter.blocked(*texts):
            raise ApiError(400, "Your text contains words that aren't allowed")

    def account(self, account_id: int):
        return self.one("SELECT * FROM accounts WHERE account_id=?", account_id)

    def badges(self, account_id: int):
        return ["dev"] if account_id in self.admins else []

    def avatar_of(self, account_id: int):
        """What others see: the letter, the GD icon, or the uploaded picture once staff approved it."""
        r = self.one("SELECT avatar, pic_id, pic_status FROM accounts WHERE account_id=?", account_id)
        if not r:
            return {}
        try:
            avatar = json.loads(r["avatar"] or "{}")
        except (TypeError, ValueError):
            avatar = {}
        if avatar.get("type") == "image":
            if r["pic_status"] == "approved" and r["pic_id"]:
                return {"type": "image", "image_id": r["pic_id"]}
            return {"type": "letter"}
        return avatar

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
    def auth(self, body):
        try:
            account_id, user_id = int(body["account_id"]), int(body["user_id"])
            username, token = str(body["username"])[:20], str(body["argon_token"])
        except (KeyError, ValueError, TypeError):
            raise ApiError(400, "Missing account data")
        if account_id <= 0:
            raise ApiError(400, "Log in to your Geometry Dash account first")
        self.limit(account_id, "auth")
        checked = self.verify(account_id, user_id, username, token)
        if not checked:
            raise ApiError(401, "Your Geometry Dash account could not be verified")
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
        self.run("INSERT INTO sessions(token_hash, account_id, expires) VALUES (?,?,?)",
                 hash_token(session), account_id, now() + SESSION_TTL)
        self.run("DELETE FROM sessions WHERE expires < ?", now())
        return {"session": session, "expires_in": SESSION_TTL, "profile": self.profile(account_id)}

    def who(self, headers) -> int:
        auth = headers.get("Authorization", "")
        if not auth.startswith("Bearer "):
            raise ApiError(401, "Log in first")
        row = self.one("SELECT account_id, expires FROM sessions WHERE token_hash=?", hash_token(auth[7:].strip()))
        if not row or row["expires"] < now():
            raise ApiError(401, "Session expired, log in again")
        acc = self.account(row["account_id"])
        if not acc or acc["banned"]:
            raise ApiError(403, "This account is banned from the NexLevel community")
        return row["account_id"]

    # -- profiles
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
            "stats": {"rooms_hosted": acc["rooms_hosted"], "objects_placed": acc["objects_placed"], "collabs": acc["collabs"]},
            "works": [dict(w) for w in works],
        }

    def update_profile(self, me: int, body):
        self.limit(me, "profile")
        acc = self.account(me)
        about = clean_text(body.get("about", acc["about"]), "about", required=False)
        self.check_words(about)
        looking = body.get("looking_for", acc["looking_for"])
        if looking not in LOOKING_FOR:
            raise ApiError(400, "Unknown 'looking for' value")
        skills = body.get("skills", json.loads(acc["skills"]))
        if not isinstance(skills, dict) or any(k not in SKILLS or not isinstance(v, int) or not 0 <= v <= 5 for k, v in skills.items()):
            raise ApiError(400, "Skills are a level from 0 to 5 for: " + ", ".join(SKILLS))
        frame = body.get("frame", acc["frame"])
        if frame not in FREE_FRAMES:
            raise ApiError(403, "This frame isn't available yet")
        avatar = body.get("avatar", json.loads(acc["avatar"] or "{}"))
        avatar = clean_avatar(avatar)
        notify = body.get("notify", json.loads(acc["notify"]))
        if not isinstance(notify, dict) or any(k not in ("requests", "replies", "applications") or not isinstance(v, bool) for k, v in notify.items()):
            raise ApiError(400, "Bad notification settings")
        self.run("UPDATE accounts SET about=?, looking_for=?, skills=?, frame=?, notify=?, avatar=? WHERE account_id=?",
                 about, looking, json.dumps({k: v for k, v in skills.items() if v > 0}), frame, json.dumps(notify), json.dumps(avatar), me)
        return self.profile(me)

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
    def recruit_list(self, params):
        role = params.get("role")
        rows = self.q("SELECT * FROM recruit WHERE closed=0 AND hidden=0 AND created>? ORDER BY id DESC LIMIT 50",
                      now() - RECRUIT_TTL)
        out = []
        for r in rows:
            roles = json.loads(r["roles"])
            if role and role not in roles:
                continue
            n = self.one("SELECT COUNT(*) AS n FROM applications WHERE recruit_id=?", r["id"])["n"]
            out.append({"id": r["id"], "author": r["author"], "author_name": self.name_of(r["author"]),
                        "author_badges": self.badges(r["author"]), "author_avatar": self.avatar_of(r["author"]), "level_name": r["level_name"], "level_id": r["level_id"],
                        "info": r["info"], "roles": roles, "description": r["description"], "created": r["created"],
                        "image_id": r["image_id"],
                        "applied": n})
        return {"requests": out}

    def recruit_create(self, me: int, body):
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
        self.limit(me, "apply")
        r = self.one("SELECT * FROM recruit WHERE id=? AND closed=0 AND hidden=0 AND created>?", rid, now() - RECRUIT_TTL)
        if not r:
            raise ApiError(404, "This request is closed")
        if r["author"] == me:
            raise ApiError(400, "That's your own request")
        message = clean_text(body.get("message", ""), "message", required=False)
        self.check_words(message)
        try:
            self.run("INSERT INTO applications(recruit_id, account_id, message, created) VALUES (?,?,?,?)", rid, me, message, now())
        except sqlite3.IntegrityError:
            raise ApiError(409, "You already applied")
        self.notify(r["author"], "application", f"{self.name_of(me)} applied to {r['level_name']}", rid, pref="applications")
        return {"ok": True}

    def recruit_applications(self, me: int, rid: int):
        r = self.one("SELECT author FROM recruit WHERE id=?", rid)
        if not r or (r["author"] != me and me not in self.admins):
            raise ApiError(404, "Request not found")
        rows = self.q("SELECT account_id, message, created FROM applications WHERE recruit_id=? ORDER BY id", rid)
        return {"applications": [dict(x, username=self.name_of(x["account_id"])) for x in rows]}

    def recruit_close(self, me: int, rid: int):
        r = self.one("SELECT author FROM recruit WHERE id=?", rid)
        if not r or (r["author"] != me and me not in self.admins):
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
        else:
            self.run("DELETE FROM likes WHERE showcase_id=? AND account_id=?", sid, me)
        return {"likes": self.one("SELECT COUNT(*) AS n FROM likes WHERE showcase_id=?", sid)["n"]}

    # -- forum
    def post_view(self, r):
        replies = self.one("SELECT COUNT(*) AS n FROM posts WHERE parent=? AND hidden=0", r["id"])["n"] if r["parent"] is None else None
        return {"id": r["id"], "author": r["author"], "author_name": self.name_of(r["author"]),
                "author_badges": self.badges(r["author"]), "author_avatar": self.avatar_of(r["author"]), "category": r["category"], "title": r["title"], "body": r["body"],
                "created": r["created"], "pinned": bool(r["pinned"]), "replies": replies, "reply_to": r["reply_to"],
                "likes": self.one("SELECT COUNT(*) AS n FROM post_likes WHERE post_id=?", r["id"])["n"]}

    def forum_list(self, params):
        cat = params.get("category")
        search = (params.get("q") or "").strip()[:60]
        sql, args = "SELECT * FROM posts WHERE parent IS NULL AND hidden=0", []
        if cat in CATEGORIES:
            sql += " AND category=?"
            args.append(cat)
        if search:
            sql += " AND (title LIKE ? OR body LIKE ?)"
            args += [f"%{search}%"] * 2
        sql += " ORDER BY pinned DESC, id DESC LIMIT 50"
        return {"posts": [self.post_view(r) for r in self.q(sql, *args)]}

    def forum_thread(self, pid: int, headers=None):
        root = self.one("SELECT * FROM posts WHERE id=? AND parent IS NULL AND hidden=0", pid)
        if not root:
            raise ApiError(404, "Post not found")
        replies = self.q("SELECT * FROM posts WHERE parent=? AND hidden=0 ORDER BY id LIMIT 200", pid)
        liked = []
        try:  # which of these the viewer liked (when logged in)
            viewer = self.who(headers or {})
            ids = [pid] + [r["id"] for r in replies]
            liked = [r["post_id"] for r in self.q(f"SELECT post_id FROM post_likes WHERE account_id=? AND post_id IN ({','.join('?' * len(ids))})",
                                                   viewer, *ids)]
        except ApiError:
            pass
        return {"post": self.post_view(root), "replies": [self.post_view(r) for r in replies], "liked": liked}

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
        self.limit(me, "post")
        cat = body.get("category")
        if cat not in CATEGORIES:
            raise ApiError(400, "Pick a category: " + ", ".join(CATEGORIES))
        title = clean_text(body.get("title"), "title")
        text = clean_text(body.get("body"), "body")
        self.check_words(title, text)
        return {"id": self.run("INSERT INTO posts(author, category, title, body, created) VALUES (?,?,?,?,?)", me, cat, title, text, now())}

    def forum_reply(self, me: int, pid: int, body):
        self.limit(me, "reply")
        root = self.one("SELECT * FROM posts WHERE id=? AND parent IS NULL AND hidden=0", pid)
        if not root:
            raise ApiError(404, "Post not found")
        text = clean_text(body.get("body"), "body")
        self.check_words(text)
        reply_to = body.get("reply_to")
        target = None
        if reply_to is not None:
            target = self.one("SELECT id, author FROM posts WHERE id=? AND parent=? AND hidden=0", reply_to, pid) if isinstance(reply_to, int) else None
            if not target:
                raise ApiError(400, "That reply isn't there anymore")
        rid = self.run("INSERT INTO posts(author, parent, body, created, reply_to) VALUES (?,?,?,?,?)", me, pid, text, now(),
                       target["id"] if target else None)
        if root["author"] != me:
            self.notify(root["author"], "reply", f"{self.name_of(me)} replied to \"{root['title']}\"", pid, pref="replies")
        if target and target["author"] not in (me, root["author"]):
            self.notify(target["author"], "reply", f"{self.name_of(me)} answered you in \"{root['title']}\"", pid, pref="replies")
        return {"id": rid}

    # -- reports, notifications
    def report(self, me: int, body):
        self.limit(me, "report")
        kind = body.get("kind")
        if kind not in ("post", "recruit", "showcase", "profile", "image", "message"):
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
        self.run("INSERT INTO reports(reporter, kind, target, reason, created) VALUES (?,?,?,?,?)", me, kind, target, reason, now())
        return {"ok": True}

    def notifications(self, me: int, params):
        after = int(params.get("after", 0) or 0)
        rows = self.q("SELECT * FROM notifications WHERE account_id=? AND id>? ORDER BY id DESC LIMIT 50", me, after)
        return {"notifications": [dict(r) for r in rows],
                "unread": self.one("SELECT COUNT(*) AS n FROM notifications WHERE account_id=? AND read=0", me)["n"]}

    def notifications_read(self, me: int):
        self.run("UPDATE notifications SET read=1 WHERE account_id=?", me)
        return {"ok": True}

    # -- admin (the developer's account and the ones in NEXLEVEL_ADMINS)
    def admin_only(self, me: int):
        if me not in self.admins:
            raise ApiError(403, "Admins only")

    def admin_reports(self, me: int):
        self.admin_only(me)
        return {"reports": [dict(r) for r in self.q("SELECT * FROM reports WHERE resolved=0 ORDER BY id DESC LIMIT 100")]}

    def admin_hide(self, me: int, body):
        self.admin_only(me)
        table = {"post": "posts", "recruit": "recruit", "showcase": "showcase", "image": "images", "message": "messages"}.get(body.get("kind"))
        if not table:
            raise ApiError(400, "Bad kind")
        target = int(body.get("target"))
        self.run(f"UPDATE {table} SET hidden=1 WHERE id=?", target)
        self.run("UPDATE reports SET resolved=1 WHERE kind=? AND target=?", body["kind"], target)
        return {"ok": True}

    def admin_pin(self, me: int, body):
        self.admin_only(me)
        self.run("UPDATE posts SET pinned=? WHERE id=? AND parent IS NULL", 1 if body.get("pinned", True) else 0, int(body.get("target")))
        return {"ok": True}

    def admin_ban(self, me: int, body):
        self.admin_only(me)
        target = int(body.get("account_id"))
        if target in self.admins:
            raise ApiError(400, "Admins can't be banned")
        banned = 1 if body.get("banned", True) else 0
        self.run("UPDATE accounts SET banned=? WHERE account_id=?", banned, target)
        if banned:
            self.run("DELETE FROM sessions WHERE account_id=?", target)
            for table in ("posts", "recruit", "showcase"):
                self.run(f"UPDATE {table} SET hidden=1 WHERE author=?", target)
        return {"ok": True}

    # -- level pictures (taken by the mod in the editor): small PNGs
    def image_upload(self, me: int, body):
        self.limit(me, "image")
        try:
            data = base64.b64decode(body.get("png", ""), validate=True)
        except (ValueError, TypeError):
            raise ApiError(400, "Bad picture")
        if len(data) > MAX_IMAGE or len(data) < 33 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
            raise ApiError(400, "Bad picture")
        width, height = struct.unpack(">II", data[16:24])
        if not (16 <= width <= 640 and 16 <= height <= 400):
            raise ApiError(400, "Picture too big")
        return {"id": self.run("INSERT INTO images(author, data, created) VALUES (?,?,?)", me, data, now())}

    def image_get(self, iid: int, headers):
        r = self.one("SELECT data, kind, author FROM images WHERE id=? AND hidden=0", iid)
        if not r:
            raise ApiError(404, "Not found")
        if r["kind"] == "avatar" and not self.one("SELECT 1 FROM accounts WHERE pic_id=? AND pic_status='approved'", iid):
            # not approved yet: only its owner and the staff see it
            try:
                viewer = self.who(headers)
            except ApiError:
                raise ApiError(404, "Not found")
            if viewer != r["author"] and viewer not in self.admins:
                raise ApiError(404, "Not found")
        return {RAW: (bytes(r["data"]), "image/png")}

    def picture_upload(self, me: int, body):
        acc = self.account(me)
        if acc["pic_blocked"]:
            raise ApiError(403, "You can't upload profile pictures")
        self.limit(me, "image")
        try:
            data = base64.b64decode(body.get("png", ""), validate=True)
        except (ValueError, TypeError):
            raise ApiError(400, "Bad picture")
        if len(data) > 200 * 1024 or len(data) < 33 or data[:8] != b"\x89PNG\r\n\x1a\n" or data[12:16] != b"IHDR":
            raise ApiError(400, "Bad picture")
        width, height = struct.unpack(">II", data[16:24])
        if not (16 <= width <= 256 and 16 <= height <= 256):
            raise ApiError(400, "Picture too big")
        if acc["pic_id"]:
            self.run("UPDATE images SET hidden=1 WHERE id=?", acc["pic_id"])
        iid = self.run("INSERT INTO images(author, data, created, kind) VALUES (?,?,?,'avatar')", me, data, now())
        self.run("UPDATE accounts SET pic_id=?, pic_status='pending', avatar=? WHERE account_id=?", iid, json.dumps({"type": "image"}), me)
        return {"id": iid, "status": "pending"}

    def me(self, me: int):
        acc = self.account(me)
        return dict(self.profile(me), picture={"image_id": acc["pic_id"], "status": acc["pic_status"], "blocked": bool(acc["pic_blocked"])})

    # -- staff
    def admin_stats(self, me: int):
        self.admin_only(me)
        count = lambda sql: self.one(sql)["n"]
        return {"accounts": count("SELECT COUNT(*) AS n FROM accounts"),
                "banned": count("SELECT COUNT(*) AS n FROM accounts WHERE banned=1"),
                "posts": count("SELECT COUNT(*) AS n FROM posts WHERE hidden=0"),
                "requests": count("SELECT COUNT(*) AS n FROM recruit WHERE hidden=0 AND closed=0"),
                "works": count("SELECT COUNT(*) AS n FROM showcase WHERE hidden=0"),
                "reports": count("SELECT COUNT(*) AS n FROM reports WHERE resolved=0"),
                "pictures": count("SELECT COUNT(*) AS n FROM accounts WHERE pic_status='pending'")}

    def admin_users(self, me: int, params):
        self.admin_only(me)
        q = (params.get("q") or "").strip()[:30]
        offset = max(0, int(params.get("offset", 0) or 0))
        sql, args = "SELECT * FROM accounts", []
        if q:
            sql += " WHERE username LIKE ? OR CAST(account_id AS TEXT)=?"
            args += [f"%{q}%", q]
        rows = self.q(sql + " ORDER BY created DESC LIMIT 20 OFFSET ?", *args, offset)
        out = []
        for a in rows:
            aid = a["account_id"]
            out.append({"account_id": aid, "username": a["username"], "created": a["created"], "banned": bool(a["banned"]),
                        "admin": aid in self.admins, "pic_status": a["pic_status"], "pic_id": a["pic_id"],
                        "pic_blocked": bool(a["pic_blocked"]), "avatar": self.avatar_of(aid),
                        "posts": self.one("SELECT COUNT(*) AS n FROM posts WHERE author=?", aid)["n"],
                        "reports": self.one("SELECT COUNT(*) AS n FROM reports WHERE kind='profile' AND target=? AND resolved=0", aid)["n"]})
        return {"users": out}

    def admin_pictures(self, me: int):
        self.admin_only(me)
        rows = self.q("SELECT account_id, username, pic_id FROM accounts WHERE pic_status='pending' AND pic_id IS NOT NULL ORDER BY pic_id LIMIT 40")
        return {"pictures": [dict(r) for r in rows]}

    def admin_picture(self, me: int, body):
        self.admin_only(me)
        target = int(body.get("account_id"))
        action = body.get("action")
        acc = self.account(target)
        if not acc:
            raise ApiError(404, "No such account")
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
        return {"ok": True}

    def admin_resolve(self, me: int, body):
        self.admin_only(me)
        self.run("UPDATE reports SET resolved=1 WHERE id=?", int(body.get("report_id")))
        return {"ok": True}

    def own_image(self, me: int, image_id):
        if image_id is None:
            return None
        if not isinstance(image_id, int) or not self.one("SELECT id FROM images WHERE id=? AND author=?", image_id, me):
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
        rows = self.q("SELECT * FROM invites WHERE to_id=? AND dismissed=0 AND created>? ORDER BY id DESC LIMIT 10", me, now() - 15 * 60)
        invites = [dict(self.card(r["from_id"]), id=r["id"], code=r["code"], level=r["level"], created=r["created"]) for r in rows
                   if self.are_friends(me, r["from_id"])]
        unread = [dict(self.card(r["from_id"]), n=r["n"], last=r["last"]) for r in
                  self.q("""SELECT from_id, COUNT(*) AS n, MAX(id) AS last FROM messages WHERE to_id=? AND read=0 AND hidden=0
                            GROUP BY from_id""", me)]
        requests = self.one("SELECT COUNT(*) AS n FROM friend_requests WHERE to_id=?", me)["n"]
        return {"invites": invites, "unread": unread, "friend_requests": requests}

    def conversation(self, me: int, other: int, params):
        if not self.are_friends(me, other):
            raise ApiError(403, "Private messages are between friends")
        after = int(params.get("after", 0) or 0)
        rows = self.q("""SELECT * FROM messages WHERE hidden=0 AND id>? AND ((from_id=? AND to_id=?) OR (from_id=? AND to_id=?))
                         ORDER BY id DESC LIMIT 60""", after, me, other, other, me)
        self.run("UPDATE messages SET read=1 WHERE to_id=? AND from_id=? AND read=0", me, other)
        return {"messages": [{"id": r["id"], "from": r["from_id"], "body": r["body"], "created": r["created"]} for r in reversed(rows)]}

    def message_send(self, me: int, other: int, body):
        self.limit(me, "message")
        if not self.are_friends(me, other):
            raise ApiError(403, "Private messages are between friends")
        text = clean_text(body.get("body"), "dm")
        self.check_words(text)
        mid = self.run("INSERT INTO messages(from_id, to_id, body, created) VALUES (?,?,?,?)", me, other, text, now())
        return {"id": mid, "created": now()}

    def conversations(self, me: int):
        rows = self.q("""SELECT CASE WHEN from_id=? THEN to_id ELSE from_id END AS other, MAX(id) AS last FROM messages
                         WHERE hidden=0 AND (from_id=? OR to_id=?) GROUP BY other ORDER BY last DESC LIMIT 30""", me, me, me)
        out = []
        for r in rows:
            m = self.one("SELECT body, from_id, created FROM messages WHERE id=?", r["last"])
            c = self.card(r["other"])
            c.update(last=m["body"][:60], last_from_me=m["from_id"] == me, created=m["created"],
                     unread=self.one("SELECT COUNT(*) AS n FROM messages WHERE to_id=? AND from_id=? AND read=0", me, r["other"])["n"])
            out.append(c)
        return {"conversations": out}

    # -- system notices (e.g. "server restart in 10 minutes"): shown to everyone running the mod
    def notice(self):
        r = self.one("SELECT id, text, created, expires FROM notices WHERE expires>? ORDER BY id DESC LIMIT 1", now())
        return {"notice": dict(r) if r else None}

    def notice_set(self, me: int, body):
        self.admin_only(me)
        text = clean_text(body.get("text"), "notice")
        try:
            minutes = int(body.get("minutes", 30))
        except (TypeError, ValueError):
            raise ApiError(400, "Bad duration")
        minutes = max(1, min(minutes, 7 * 24 * 60))
        nid = self.run("INSERT INTO notices(text, created, expires) VALUES (?,?,?)", text, now(), now() + minutes * 60)
        return {"id": nid}

    def notice_clear(self, me: int):
        self.admin_only(me)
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
            ("GET", r"/v1/profile/(\d+)", lambda m, b, p, h: self.profile(int(m[1]))),
            ("GET", r"/v1/recruit", lambda m, b, p, h: self.recruit_list(p)),
            ("POST", r"/v1/recruit", lambda m, b, p, h: self.recruit_create(need(h), b)),
            ("POST", r"/v1/recruit/(\d+)/apply", lambda m, b, p, h: self.recruit_apply(need(h), int(m[1]), b)),
            ("GET", r"/v1/recruit/(\d+)/applications", lambda m, b, p, h: self.recruit_applications(need(h), int(m[1]))),
            ("POST", r"/v1/recruit/(\d+)/close", lambda m, b, p, h: self.recruit_close(need(h), int(m[1]))),
            ("GET", r"/v1/showcase", lambda m, b, p, h: self.showcase_list(p)),
            ("POST", r"/v1/showcase", lambda m, b, p, h: self.showcase_create(need(h), b)),
            ("POST", r"/v1/showcase/(\d+)/like", lambda m, b, p, h: self.showcase_like(need(h), int(m[1]), True)),
            ("DELETE", r"/v1/showcase/(\d+)/like", lambda m, b, p, h: self.showcase_like(need(h), int(m[1]), False)),
            ("GET", r"/v1/forum", lambda m, b, p, h: self.forum_list(p)),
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
            ("POST", r"/v1/messages/(\d+)", lambda m, b, p, h: self.message_send(need(h), int(m[1]), b)),
            ("GET", r"/v1/notice", lambda m, b, p, h: self.notice()),
            ("POST", r"/v1/admin/notice", lambda m, b, p, h: self.notice_set(need(h), b)),
            ("DELETE", r"/v1/admin/notice", lambda m, b, p, h: self.notice_clear(need(h))),
            ("GET", r"/v1/health", lambda m, b, p, h: {"ok": True}),
        ]

    def handle(self, method: str, path: str, headers, raw_body: bytes):
        """Returns (status, json-able dict). Never raises."""
        try:
            url = urllib.parse.urlsplit(path)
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
            return e.status, {"error": e.message}
        except (ValueError, KeyError, TypeError):
            return 400, {"error": "Bad request"}
        except Exception as e:  # never leak details to clients
            print("internal error:", repr(e), flush=True)
            return 500, {"error": "Server error"}


# ---------------------------------------------------------------- HTTP

MAX_BODY = 16 * 1024
MAX_IMAGE_BODY = 600 * 1024  # POST /v1/image only (a base64 PNG)


def make_handler(service: Community):
    class Handler(BaseHTTPRequestHandler):
        server_version = "NexLevelCommunity/1"

        def _serve(self, method):
            length = int(self.headers.get("Content-Length") or 0)
            limit = MAX_IMAGE_BODY if self.path in ("/v1/image", "/v1/me/picture") else MAX_BODY
            if length > limit:
                status, data = 413, {"error": "Too big"}
            else:
                raw = self.rfile.read(length) if length else b""
                status, data = service.handle(method, self.path, self.headers, raw)
            if isinstance(data, dict) and RAW in data:  # a picture, not JSON
                out, ctype = data[RAW]
                self.send_response(status)
                self.send_header("Content-Type", ctype)
                self.send_header("Cache-Control", "public, max-age=86400")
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
    service = Community(os.environ.get("NEXLEVEL_DB", "community.db"), admins=admins, words=words)
    httpd = ThreadingHTTPServer((args.host, args.port), make_handler(service))
    print(f"NexLevel community server on {args.host}:{args.port}", flush=True)
    httpd.serve_forever()


if __name__ == "__main__":
    main()
