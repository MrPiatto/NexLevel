import hashlib
import json
import threading
import time
import unittest
import urllib.request

import server
from server import Community, make_handler


def fake_verify(account_id, user_id, username, token):
    return token == f"ok-{account_id}"


class Client:
    def __init__(self, svc):
        self.svc = svc
        self.session = None
        self.agent = "NexLevel-mod/v2.2.0"

    def call(self, method, path, body=None, token=None):
        headers = {"User-Agent": self.agent}
        if token or self.session:
            headers["Authorization"] = "Bearer " + (token or self.session)
        raw = json.dumps(body).encode() if body is not None else b""
        return self.svc.handle(method, path, headers, raw)

    def login(self, account_id, name, rules=True):
        status, data = self.call("POST", "/v1/auth", {"account_id": account_id, "user_id": account_id + 1000,
                                                      "username": name, "argon_token": f"ok-{account_id}"})
        assert status == 200, data
        self.session = data["session"]
        if rules:
            assert self.call("POST", "/v1/me/rules", {"version": server.RULES_VERSION})[0] == 200
        return data


class CommunityTest(unittest.TestCase):
    def setUp(self):
        server.RULES_REQUIRED = True
        self.svc = Community(":memory:", admins=[1], words=["badword"], verify=fake_verify)
        self.dev, self.a, self.b = Client(self.svc), Client(self.svc), Client(self.svc)
        self.dev.login(1, "MrPiatto")
        self.a.login(2, "Ktusy")
        self.b.login(3, "spotyguys")

    def test_auth(self):
        c = Client(self.svc)
        status, data = c.call("POST", "/v1/auth", {"account_id": 9, "user_id": 1, "username": "x", "argon_token": "nope"})
        self.assertEqual(status, 401)
        status, _ = c.call("GET", "/v1/me")
        self.assertEqual(status, 401)
        status, _ = c.call("GET", "/v1/me", token="made-up")
        self.assertEqual(status, 401)
        status, data = c.call("POST", "/v1/auth", {"account_id": 0, "user_id": 1, "username": "x", "argon_token": "ok-0"})
        self.assertEqual(status, 400)

    def test_official_builds_only(self):
        key = bytes(range(32))
        old = self.a.session  # from before the lock
        self.svc.build_keys = (bytes(32), key)

        def login(nonce, proof):
            return Client(self.svc).call("POST", "/v1/auth", {"account_id": 2, "user_id": 1002, "username": "Ktusy",
                                                              "argon_token": "ok-2", "nonce": nonce, "proof": proof})

        def prove(nonce, k=key):
            return hashlib.blake2b(b"nexlevel-login-1\0" + bytes.fromhex(nonce) + b"2:ok-2", key=k, digest_size=16).hexdigest()

        self.assertEqual(prove("00112233445566778899aabbccddeeff"), "4684b14492fd3c6681bcdefc5175ad87")  # as in core/tests/test_relay.cpp
        self.assertEqual(self.a.call("GET", "/v1/me")[0], 401)
        status, data = Client(self.svc).call("POST", "/v1/auth", {"account_id": 2, "user_id": 1002, "username": "Ktusy", "argon_token": "ok-2"})
        self.assertEqual((status, data["code"]), (403, "update"))
        self.assertEqual(login(self.a.call("GET", "/v1/challenge")[1]["nonce"], "ab" * 16)[1]["code"], "denied")
        seen = self.svc.q("SELECT forged, tries FROM intruders WHERE account_id=2 ORDER BY forged")
        self.assertEqual([tuple(r) for r in seen], [(0, 1), (1, 1)])
        # Old and copied mods are told in the game; the official one and the website are not.
        n = Client(self.svc)  # v2.2.0
        self.assertEqual(n.call("GET", "/v1/notice")[1]["notice"]["text"], server.BLOCKED)
        for agent in ("NexLevel-mod/v2.4.1", "Mozilla/5.0"):
            n.agent = agent
            self.assertIsNone(n.call("GET", "/v1/notice")[1]["notice"])
        ask = lambda: self.a.call("GET", "/v1/challenge")[1]["nonce"]
        n = ask()
        self.assertEqual(login(n, prove(n, b"x" * 32))[0], 403)  # wrong key
        self.assertEqual(login(n, prove(n))[0], 403)  # that question is used up
        self.assertEqual(login("00" * 16, prove("00" * 16))[0], 403)  # a question never asked
        self.assertEqual(login("zz", "\u00e8")[0], 403)
        n = ask()
        status, data = login(n, prove(n))
        self.assertEqual(status, 200, data)
        self.assertEqual(login(n, prove(n))[0], 403)  # recorded and sent again
        self.assertEqual(self.a.call("GET", "/v1/me", token=data["session"])[0], 200)
        self.assertEqual(self.a.call("GET", "/v1/me", token=old)[0], 401)

    def test_forum_likes_and_reply_to(self):
        _, p = self.a.call("POST", "/v1/forum", {"category": "help", "title": "Glow?", "body": "how"})
        pid = p["id"]
        _, r1 = self.b.call("POST", f"/v1/forum/{pid}/reply", {"body": "like this"})
        status, r2 = self.dev.call("POST", f"/v1/forum/{pid}/reply", {"body": "agree", "reply_to": r1["id"]})
        self.assertEqual(status, 200, r2)
        status, _ = self.dev.call("POST", f"/v1/forum/{pid}/reply", {"body": "x", "reply_to": 99999})
        self.assertEqual(status, 400)
        _, n = self.b.call("GET", "/v1/notifications")
        self.assertTrue(any("answered you" in x["text"] for x in n["notifications"]))
        _, l = self.b.call("POST", f"/v1/forum/{pid}/like")
        self.assertEqual(l["likes"], 1)
        self.b.call("POST", f"/v1/forum/{pid}/like")
        _, t = self.b.call("GET", f"/v1/forum/{pid}")
        self.assertEqual(t["post"]["likes"], 1)
        self.assertEqual(t["liked"], [pid])
        self.assertEqual(t["replies"][1]["reply_to"], r1["id"])
        _, l = self.b.call("DELETE", f"/v1/forum/{pid}/like")
        self.assertEqual(l["likes"], 0)

    def test_friends_invites_messages(self):
        status, data = self.a.call("GET", "/v1/users?q=spo")
        self.assertEqual(data["users"][0]["account_id"], 3)
        status, _ = self.a.call("POST", "/v1/messages/3", {"body": "hi"})
        self.assertEqual(status, 403)  # not friends yet
        _, r = self.a.call("POST", "/v1/friends/3")
        self.assertEqual(r["status"], "requested")
        _, f = self.b.call("GET", "/v1/friends")
        self.assertEqual(f["incoming"][0]["account_id"], 2)
        _, n = self.b.call("GET", "/v1/notifications")
        self.assertEqual((n["notifications"][0]["who"]["account_id"], n["notifications"][0]["pending"]), (2, True))
        self.assertEqual(self.b.call("GET", "/v1/inbox")[1]["notifications"], 1)
        self.b.call("POST", "/v1/notifications/read")
        self.assertEqual(self.b.call("GET", "/v1/inbox")[1]["notifications"], 0)
        _, r = self.b.call("POST", "/v1/friends/2")
        self.assertEqual(r["status"], "friends")
        self.b.call("POST", "/v1/me/presence", {"status": "room", "level": "BloodLimit", "code": "ABCDE-12345"})
        _, f = self.a.call("GET", "/v1/friends")
        self.assertTrue(f["friends"][0]["online"])
        self.assertEqual(f["friends"][0]["room_code"], "ABCDE-12345")
        _, i = self.b.call("POST", "/v1/invites", {"to": 2, "code": "ABCDE-12345", "level": "BloodLimit"})
        _, box = self.a.call("GET", "/v1/inbox")
        self.assertEqual(box["invites"][0]["code"], "ABCDE-12345")
        status, _ = self.b.call("POST", "/v1/invites", {"to": 1, "code": "X", "level": ""})
        self.assertEqual(status, 403)
        _, m = self.a.call("POST", "/v1/messages/3", {"body": "hello friend"})
        _, box = self.b.call("GET", "/v1/inbox")
        self.assertEqual([(u["account_id"], u["n"]) for u in box["unread"]], [(2, 1)])
        self.assertNotIn("hello friend", json.dumps(box))  # the text only comes with the chat
        _, conv = self.b.call("GET", "/v1/messages/2")
        self.assertEqual(conv["messages"][0]["body"], "hello friend")
        _, box = self.b.call("GET", "/v1/inbox")
        self.assertEqual(box["unread"], [])
        status, _ = self.b.call("POST", "/v1/report", {"kind": "message", "target": m["id"]})
        self.assertEqual(status, 200)
        _, reps = self.dev.call("GET", "/v1/admin/reports")
        self.assertIn("hello friend", reps["reports"][0]["reason"])
        # GD friends: both have each other -> friends right away
        self.dev.call("POST", "/v1/friends/import", {"account_ids": [2, 999]})
        _, f = self.a.call("POST", "/v1/friends/import", {"account_ids": [1]})
        self.assertEqual(f["linked"], 1)
        self.a.call("DELETE", "/v1/friends/3")
        status, _ = self.a.call("POST", "/v1/messages/3", {"body": "x"})
        self.assertEqual(status, 403)

    def test_avatar(self):
        _, me = self.a.call("GET", "/v1/me")
        self.assertEqual(me["avatar"], {})
        status, me = self.a.call("PUT", "/v1/me", {"avatar": {"type": "icon", "icon": 42, "c1": 5, "c2": 12, "glow": -1}})
        self.assertEqual(status, 200, me)
        self.assertEqual(me["avatar"]["icon"], 42)
        status, _ = self.a.call("PUT", "/v1/me", {"avatar": {"type": "icon", "icon": "x"}})
        self.assertEqual(status, 400)
        self.a.call("POST", "/v1/forum", {"category": "help", "title": "t", "body": "b"})
        _, data = self.b.call("GET", "/v1/forum")
        self.assertEqual(data["posts"][0]["author_avatar"]["icon"], 42)

    def test_notice(self):
        _, data = self.a.call("GET", "/v1/notice")
        self.assertIsNone(data["notice"])
        status, _ = self.a.call("POST", "/v1/admin/notice", {"text": "hi"})
        self.assertEqual(status, 403)
        status, _ = self.dev.call("POST", "/v1/admin/notice", {"text": "Server restart in 10 minutes", "minutes": 15})
        self.assertEqual(status, 200)
        _, data = Client(self.svc).call("GET", "/v1/notice")
        self.assertEqual(data["notice"]["text"], "Server restart in 10 minutes")
        self.dev.call("DELETE", "/v1/admin/notice")
        _, data = self.a.call("GET", "/v1/notice")
        self.assertIsNone(data["notice"])

    def test_profile_picture_and_staff(self):
        import base64, struct, zlib
        def png(w, h):
            raw = b"".join(b"\x00" + b"\x00\x00\x00" * w for _ in range(h))
            def chunk(t, d):
                return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
            return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
        status, data = self.a.call("POST", "/v1/me/picture", {"png": base64.b64encode(png(128, 128)).decode()})
        self.assertEqual(status, 200, data)
        iid = data["id"]
        _, me = self.a.call("GET", "/v1/me")
        self.assertEqual(me["picture"]["status"], "pending")
        _, other = self.b.call("GET", "/v1/profile/2")
        self.assertEqual(other["avatar"], {"type": "letter"})  # not approved yet
        self.assertEqual(self.a.call("GET", "/v1/profile/2")[1]["avatar"], {"type": "image", "image_id": iid})  # their own: at once
        self.assertEqual(Client(self.svc).call("GET", "/v1/profile/2")[1]["avatar"], {"type": "letter"})
        self.assertEqual(self.b.call("GET", "/v1/account?name=ktusy")[1], {"account_id": 2})
        self.assertEqual(self.b.call("GET", "/v1/account?name=nobody")[0], 404)
        status, _ = self.b.call("GET", f"/v1/image/{iid}")
        self.assertEqual(status, 404)  # only the owner and staff see it
        status, _ = self.a.call("GET", f"/v1/image/{iid}")
        self.assertEqual(status, 200)
        status, _ = self.a.call("GET", "/v1/admin/pictures")
        self.assertEqual(status, 403)
        _, data = self.dev.call("GET", "/v1/admin/pictures")
        self.assertEqual(data["pictures"][0]["pic_id"], iid)
        self.dev.call("POST", "/v1/admin/picture", {"account_id": 2, "action": "approve"})
        _, other = self.b.call("GET", "/v1/profile/2")
        self.assertEqual(other["avatar"], {"type": "image", "image_id": iid})
        status, _ = self.b.call("GET", f"/v1/image/{iid}")
        self.assertEqual(status, 200)
        self.dev.call("POST", "/v1/admin/picture", {"account_id": 2, "action": "block"})
        _, other = self.b.call("GET", "/v1/profile/2")
        self.assertEqual(other["avatar"], {"type": "letter"})
        status, _ = self.a.call("POST", "/v1/me/picture", {"png": base64.b64encode(png(64, 64)).decode()})
        self.assertEqual(status, 403)
        _, users = self.dev.call("GET", "/v1/admin/users?q=Ktu")
        self.assertEqual(users["users"][0]["account_id"], 2)
        self.assertTrue(users["users"][0]["pic_blocked"])
        _, st = self.dev.call("GET", "/v1/admin/stats")
        self.assertEqual(st["accounts"], 3)
        self.dev.call("POST", "/v1/admin/ban", {"account_id": 2, "banned": False})

    def test_images(self):
        import base64, struct, zlib
        def png(w, h):
            raw = b"".join(b"\x00" + b"\x00\x00\x00" * w for _ in range(h))
            def chunk(t, d):
                return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
            return b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + chunk(b"IDAT", zlib.compress(raw)) + chunk(b"IEND", b"")
        status, data = self.a.call("POST", "/v1/image", {"png": base64.b64encode(png(320, 180)).decode()})
        self.assertEqual(status, 200, data)
        iid = data["id"]
        status, data = self.a.call("POST", "/v1/image", {"png": base64.b64encode(png(2000, 180)).decode()})
        self.assertEqual(status, 400)
        status, data = self.a.call("POST", "/v1/image", {"png": base64.b64encode(b"GIF89a....").decode()})
        self.assertEqual(status, 400)
        self.assertEqual(Client(self.svc).call("GET", f"/v1/image/{iid}")[0], 404)  # not in a post yet
        status, data = self.a.call("GET", f"/v1/image/{iid}")
        self.assertEqual(status, 200)
        self.assertTrue(data[server.RAW][0].startswith(b"\x89PNG"))
        # used by a request (only your own pictures)
        status, _ = self.b.call("POST", "/v1/recruit", {"level_name": "X", "description": "y", "roles": ["layout"], "image_id": iid})
        self.assertEqual(status, 400)
        status, _ = self.a.call("POST", "/v1/recruit", {"level_name": "X", "description": "y", "roles": ["layout"], "image_id": iid})
        self.assertEqual(status, 200)
        _, data = self.b.call("GET", "/v1/recruit")
        self.assertEqual(data["requests"][0]["image_id"], iid)
        self.dev.call("POST", "/v1/admin/hide", {"kind": "image", "target": iid})
        status, _ = self.b.call("GET", f"/v1/image/{iid}")
        self.assertEqual(status, 404)

    def test_activity(self):
        self.a.call("POST", "/v1/me/activity", {"kind": "room_hosted"})
        self.a.call("POST", "/v1/me/activity", {"kind": "collab"})
        self.a.call("POST", "/v1/me/activity", {"kind": "objects", "count": 999999})
        status, _ = self.a.call("POST", "/v1/me/activity", {"kind": "nope"})
        self.assertEqual(status, 400)
        _, me = self.a.call("GET", "/v1/me")
        self.assertEqual(me["stats"], {"rooms_hosted": 1, "objects_placed": 5000, "collabs": 1, "likes": 0})

    def test_dev_badge(self):
        _, me = self.dev.call("GET", "/v1/me")
        self.assertEqual(me["badges"], ["dev"])
        _, other = self.a.call("GET", "/v1/profile/2")
        self.assertEqual(other["badges"], [])

    def test_profile_update_and_validation(self):
        status, p = self.a.call("PUT", "/v1/me", {"about": "Deco main", "looking_for": "building",
                                                   "skills": {"deco": 5, "layout": 2}, "frame": "neon"})
        self.assertEqual(status, 200, p)
        self.assertEqual(p["skills"], {"deco": 5, "layout": 2})
        self.assertEqual(self.a.call("PUT", "/v1/me", {"frame": "gold"})[0], 403)  # paid frame: not yet
        self.assertEqual(self.a.call("PUT", "/v1/me", {"skills": {"deco": 9}})[0], 400)
        self.assertEqual(self.a.call("PUT", "/v1/me", {"looking_for": "money"})[0], 400)
        self.assertEqual(self.a.call("PUT", "/v1/me", {"about": "b a d w o r d"})[0], 400)
        self.assertEqual(self.a.call("PUT", "/v1/me", {"about": "x" * 301})[0], 400)

    def test_recruit_notifies_matching_players(self):
        self.b.call("PUT", "/v1/me", {"skills": {"deco": 4}})
        self.dev.call("PUT", "/v1/me", {"skills": {"layout": 5}})
        status, r = self.a.call("POST", "/v1/recruit", {"level_name": "Neon Abyss", "info": "Extreme Demon",
                                                         "roles": ["decorator"], "description": "Need deco 60-85%"})
        self.assertEqual(status, 200, r)
        _, nb = self.b.call("GET", "/v1/notifications")
        self.assertEqual(nb["unread"], 1)
        self.assertIn("matches your skill: deco", nb["notifications"][0]["text"])
        _, nd = self.dev.call("GET", "/v1/notifications")
        self.assertEqual(nd["unread"], 0)  # layout is not what was asked
        # notifications off: nothing
        self.b.call("PUT", "/v1/me", {"notify": {"requests": False}})
        self.a.call("POST", "/v1/recruit", {"level_name": "Other", "roles": ["decorator"], "description": "x"})
        self.assertEqual(self.b.call("GET", "/v1/notifications")[1]["unread"], 1)

    def test_forum_order_and_liked(self):
        first = self.a.call("POST", "/v1/forum", {"category": "help", "title": "one", "body": "x"})[1]["id"]
        self.a.call("POST", "/v1/forum", {"category": "help", "title": "two", "body": "x"})
        self.b.call("POST", f"/v1/forum/{first}/like")
        titles = lambda who, q: [(p["title"], p["liked"]) for p in who.call("GET", "/v1/forum" + q)[1]["posts"]]
        self.assertEqual(titles(self.b, ""), [("two", False), ("one", True)])
        self.assertEqual(titles(self.b, "?category=help&sort=top"), [("one", True), ("two", False)])
        self.assertEqual(titles(self.a, "?sort=top"), [("one", False), ("two", False)])

    def test_chat_seen_delete_and_older(self):
        self.a.call("POST", "/v1/friends/3")
        self.b.call("POST", "/v1/friends/2")
        send = lambda text: self.a.call("POST", "/v1/messages/3", {"body": text})[1]["id"]
        first, second = send("one"), send("two")
        view = self.a.call("GET", "/v1/messages/3")[1]
        self.assertEqual((view["seen"], view["ids"], view["more"]), (0, [second, first], False))
        self.assertEqual(self.b.call("DELETE", f"/v1/messages/2/{second}")[0], 404)  # not theirs
        self.assertEqual(self.a.call("DELETE", f"/v1/messages/3/{second}")[0], 200)
        self.assertEqual(self.a.call("GET", f"/v1/messages/3?after={second}")[1]["ids"], [first])
        self.assertIsNone(self.svc.one("SELECT 1 FROM messages WHERE body='two'"))
        chats = self.b.call("GET", "/v1/messages")[1]["conversations"]
        self.assertEqual((chats[0]["unread"], chats[0]["last"]), (1, ""))
        self.assertEqual([m["body"] for m in self.b.call("GET", "/v1/messages/2")[1]["messages"]], ["one"])  # opened: seen
        self.assertEqual(self.a.call("GET", "/v1/messages/3")[1]["seen"], first)
        self.assertEqual(self.a.call("DELETE", f"/v1/messages/3/{first}")[0], 409)
        self.assertTrue(self.a.call("GET", "/v1/messages")[1]["conversations"][0]["seen"])
        third = send("three")
        self.assertGreater(third, second)  # a deleted message's id is never used again
        for i in range(130):
            self.svc.run("INSERT INTO messages(from_id, to_id, body, created) VALUES (2, 3, ?, ?)", f"m{i}", server.now())
        page = self.a.call("GET", "/v1/messages/3")[1]
        seen = [m["body"] for m in page["messages"]]
        while page["more"]:
            page = self.a.call("GET", f"/v1/messages/3?before={page['messages'][0]['id']}")[1]
            seen = [m["body"] for m in page["messages"]] + seen
        self.assertEqual(seen, ["one", "three"] + [f"m{i}" for i in range(130)])

    def test_team_message_delete(self):
        self.a.call("POST", "/v1/friends/3")
        self.b.call("POST", "/v1/friends/2")
        url = f"/v1/teams/{self.a.call('POST', '/v1/teams', {'name': 'Wave'})[1]['id']}"
        self.a.call("POST", url + "/invite", {"account_id": 3})
        self.b.call("POST", url + "/join")
        gone, kept = (self.a.call("POST", url + "/messages", {"body": t})[1]["id"] for t in ("oops", "hello"))
        self.assertEqual(self.b.call("DELETE", f"{url}/messages/{gone}")[0], 404)
        self.assertEqual(self.a.call("DELETE", f"{url}/messages/{gone}")[0], 200)
        self.assertEqual([m["body"] for m in self.b.call("GET", url + "/messages")[1]["messages"]], ["hello"])
        self.assertEqual(self.a.call("DELETE", f"{url}/messages/{kept}")[0], 409)
        self.assertEqual(self.a.call("GET", url + "/messages")[1]["seen"], kept)

    def test_website(self):
        guest = Client(self.svc)
        self.assertEqual(guest.call("GET", "/v1/site")[1], {"open": False})  # off until the owner turns it on
        self.assertEqual(guest.call("GET", "/v1/creators")[1]["site"], "")
        self.dev.call("POST", "/v1/admin/staff", {"account_id": 3, "role": "admin"})
        self.assertEqual(self.b.call("PUT", "/v1/admin/site", {"open": True})[0], 403)  # the owner only
        self.assertEqual(self.b.call("GET", "/v1/admin/site")[0], 403)
        img = self.a.call("POST", "/v1/image", {"png": self.png(64, 40)})[1]["id"]
        work = self.a.call("POST", "/v1/showcase", {"level_name": "Castle", "image_id": img})[1]["id"]
        self.a.call("POST", "/v1/showcase", {"level_name": "No picture"})
        self.assertEqual(self.dev.call("PUT", "/v1/admin/site", {"open": True, "video": "https://www.youtube.com/watch?v=abcdefghijk&t=3", "banner": "Build Battle!"})[0], 200)
        got = guest.call("GET", "/v1/site")[1]
        self.assertEqual((got["open"], got["video"], got["banner"], got["levels"]), (True, "https://youtu.be/abcdefghijk", "Build Battle!", []))
        self.assertEqual(guest.call("GET", "/v1/creators")[1]["site"], server.SITE_URL)
        self.assertEqual(self.dev.call("PUT", "/v1/admin/site", {"levels": True, "online": False})[0], 200)  # the rest stays
        got = guest.call("GET", "/v1/site")[1]
        self.assertEqual((got["banner"], got["online"], [w["name"] for w in got["levels"]]), ("Build Battle!", None, ["Castle"]))
        self.dev.call("POST", "/v1/admin/hide", {"kind": "showcase", "target": work})
        self.assertEqual(guest.call("GET", "/v1/site")[1]["levels"], [])  # hidden by the staff: gone from the site too
        for bad in ("https://evil.example/watch?v=abcdefghijk", "javascript:alert(1)", "https://youtube.com.evil.example/watch?v=abcdefghijk"):
            self.assertEqual(self.dev.call("PUT", "/v1/admin/site", {"video": bad})[0], 400, bad)
        self.assertEqual(self.dev.call("PUT", "/v1/admin/site", {"title": "x" * 61})[0], 400)
        self.assertEqual(guest.call("GET", "/v1/site")[1]["video"], "https://youtu.be/abcdefghijk")

    def test_every_staff_route_refuses_the_others(self):
        guest = Client(self.svc)
        found = 0
        for verb, pattern, _ in self.svc.routes():
            if "/admin/" not in pattern:
                continue
            found += 1
            path = pattern.replace(r"(\d+)", "2")
            body = {"account_id": 2, "role": "admin", "perms": list(server.PERMS), "staff": {"role": "owner"}, "badges": ["dev"]} if verb != "GET" else None
            self.assertEqual(guest.call(verb, path, body)[0], 401, path)
            self.assertEqual(self.a.call(verb, path, body)[0], 403, path)
        self.assertGreater(found, 15)
        # nor by writing it in one's own profile
        self.a.call("PUT", "/v1/me", {"badges": ["dev"], "role": "owner", "staff": {"role": "owner"}, "account_id": 1})
        me = self.a.call("GET", "/v1/me")[1]
        self.assertEqual((me["account_id"], me["badges"], me["staff"]["role"], me["staff"]["perms"]), (2, [], "", []))
        log = self.dev.call("GET", "/v1/admin/log")[1]["log"]
        self.assertEqual([(e["staff"], e["action"]) for e in log], [("Ktusy", "refused")])  # noted once a day

    def test_staff_session_is_short_and_single(self):
        stolen = self.dev.session
        self.svc.run("UPDATE sessions SET created=created-?", server.STAFF_SESSION + 5)
        self.assertEqual(self.dev.call("GET", "/v1/me")[0], 200)  # still logged in...
        self.assertEqual(self.dev.call("GET", "/v1/admin/stats")[0], 401)  # ...without staff powers
        self.assertEqual(self.a.call("GET", "/v1/me")[0], 200)
        self.dev.login(1, "MrPiatto")
        self.assertEqual(self.dev.call("GET", "/v1/admin/stats")[0], 200)
        self.assertEqual(self.dev.call("GET", "/v1/me", token=stolen)[0], 401)
        # nobody can use up the owner's logins with a wrong token
        for _ in range(20):
            self.a.call("POST", "/v1/auth", {"account_id": 1, "user_id": 1, "username": "x", "argon_token": "nope"})
        self.dev.login(1, "MrPiatto")

    def test_pictures_are_real_and_clean(self):
        up = lambda png: self.a.call("POST", "/v1/image", {"png": png})
        status, d = up(self.png(extra=[(b"tEXt", b"Comment\0my address")]))
        self.assertEqual(status, 200, d)
        self.assertNotIn(b"my address", self.a.call("GET", f"/v1/image/{d['id']}")[1][server.RAW][0])
        for bad in (self.png(rows=20), self.png(rows=5000), self.png(extra=[(b"EVIL", b"x")]), self.png()[:-30], 5, None):
            self.assertEqual(up(bad)[0], 400)
        dm = self.a.call("POST", "/v1/attachment", {"png": self.png(), "for": "forum"})[1]["id"]
        self.assertEqual(self.a.call("POST", "/v1/showcase", {"level_name": "X", "image_id": dm})[0], 400)  # goes through the staff

    def test_too_many_requests(self):
        answers = [self.a.call("GET", "/v1/notice")[0] for _ in range(server.REQUESTS[0] + 1)]
        self.assertEqual((answers[0], answers[-1]), (200, 429))
        self.assertEqual(self.b.call("GET", "/v1/me")[0], 200)

    def test_creators(self):
        view = Client(self.svc).call("GET", "/v1/creators")[1]
        self.assertEqual([c["handle"] for c in view["creators"]], ["kingzac6374"])
        self.dev.call("POST", "/v1/admin/staff", {"account_id": 3, "role": "admin"})
        self.assertEqual(self.b.call("PUT", "/v1/admin/creators", view)[0], 403)  # the owner only
        pid = self.dev.call("POST", "/v1/admin/creators/picture", {"png": self.png(64, 64)})[1]["id"]
        self.assertEqual(Client(self.svc).call("GET", f"/v1/image/{pid}")[0], 200)
        new = {"line": "Watch them!", "invite": False, "discord": "https://discord.gg/nexlevel", "creators": [
            {"name": "Ktusy", "handle": "https://www.tiktok.com/@ktusy.gd?lang=it", "gd": "ktusy"}, dict(view["creators"][0], pic=pid)]}
        status, saved = self.dev.call("PUT", "/v1/admin/creators", new)
        self.assertEqual(status, 200, saved)
        got = Client(self.svc).call("GET", "/v1/creators")[1]
        self.assertEqual(got, saved)
        self.assertEqual([(c["name"], c["handle"], c["gd"], c["image_id"]) for c in got["creators"]], [("Ktusy", "ktusy.gd", "Ktusy", 0), ("KingZac", "kingzac6374", "", pid)])
        mine = self.a.call("POST", "/v1/me/picture", {"png": self.png(64, 64)})[1]["id"]
        self.assertEqual(self.a.call("GET", "/v1/creators")[1]["creators"][0]["image_id"], mine)  # waiting: only they see it
        self.assertEqual(self.b.call("GET", "/v1/creators")[1]["creators"][0]["image_id"], 0)
        self.dev.call("POST", "/v1/admin/picture", {"account_id": 2, "action": "approve"})
        self.assertEqual(self.b.call("GET", "/v1/creators")[1]["creators"][0]["image_id"], mine)
        for bad in ({"discord": "https://evil.example/x"}, {"creators": [{"name": "X", "handle": "https://evil.example/@x"}]}, {"creators": [{"name": "", "handle": "x1"}]},
                    {"creators": [{"name": "X", "handle": "same"}, {"name": "Y", "handle": "@Same"}]}, {"creators": [{"name": "X", "handle": "x1", "gd": "nobody"}]},
                    {"creators": [{"name": "X", "handle": "x1", "pic": mine}]}, {"creators": "x"}):
            self.assertEqual(self.dev.call("PUT", "/v1/admin/creators", dict(new, **bad))[0], 400, bad)
        self.assertEqual(self.dev.call("GET", "/v1/creators")[1]["line"], "Watch them!")  # a refused change changes nothing

    def test_verifier(self):
        self.assertEqual(self.b.call("PUT", "/v1/me", {"skills": {"verifying": 4}})[0], 200)
        self.assertEqual(self.a.call("POST", "/v1/recruit", {"level_name": "Hard one", "roles": ["verifier"], "description": "d"})[0], 200)
        self.assertEqual(len(self.b.call("GET", "/v1/recruit?role=verifier")[1]["requests"]), 1)
        self.assertIn("verifier", self.b.call("GET", "/v1/notifications")[1]["notifications"][0]["text"])

    def test_recruit_apply_flow(self):
        _, r = self.a.call("POST", "/v1/recruit", {"level_name": "Sky", "roles": ["layout", "playtester"], "description": "d"})
        rid = r["id"]
        self.assertEqual(self.a.call("POST", f"/v1/recruit/{rid}/apply", {})[0], 400)  # own request
        self.assertFalse(self.b.call("GET", "/v1/recruit")[1]["requests"][0]["me_applied"])
        self.assertEqual(self.b.call("POST", f"/v1/recruit/{rid}/apply", {"message": "me!"})[0], 200)
        self.assertTrue(self.b.call("GET", "/v1/recruit")[1]["requests"][0]["me_applied"])
        self.assertFalse(self.a.call("GET", "/v1/recruit")[1]["requests"][0]["me_applied"])
        self.assertEqual(self.b.call("POST", f"/v1/recruit/{rid}/apply", {})[0], 409)
        _, apps = self.a.call("GET", f"/v1/recruit/{rid}/applications")
        self.assertEqual(apps["applications"][0]["username"], "spotyguys")
        self.assertIn("avatar", apps["applications"][0])
        self.assertEqual(self.b.call("GET", f"/v1/recruit/{rid}/applications")[0], 404)  # not the author
        _, na = self.a.call("GET", "/v1/notifications")
        self.assertIn("spotyguys applied", na["notifications"][0]["text"])
        _, lst = self.b.call("GET", "/v1/recruit?role=layout")
        self.assertEqual(lst["requests"][0]["applied"], 1)
        self.assertEqual(self.b.call("GET", "/v1/recruit?role=decorator")[1]["requests"], [])
        self.a.call("POST", f"/v1/recruit/{rid}/close")
        self.assertEqual(self.b.call("GET", "/v1/recruit")[1]["requests"], [])
        self.assertEqual(self.a.call("POST", "/v1/recruit", {"level_name": "x", "roles": ["boss"], "description": "d"})[0], 400)

    def test_recruit_expires_after_14_days(self):
        _, r = self.a.call("POST", "/v1/recruit", {"level_name": "Old", "roles": ["layout"], "description": "d"})
        self.svc.run("UPDATE recruit SET created=? WHERE id=?", int(time.time()) - 15 * 86400, r["id"])
        self.assertEqual(self.b.call("GET", "/v1/recruit")[1]["requests"], [])
        self.assertEqual(self.b.call("POST", f"/v1/recruit/{r['id']}/apply", {})[0], 404)

    def test_showcase_and_likes(self):
        _, s = self.a.call("POST", "/v1/showcase", {"level_name": "BloodLimit", "level_id": 128403551, "difficulty": "Hard",
                                                     "credits": "MrPiatto + spotyguys", "made_with_nexlevel": True})
        self.assertEqual(self.b.call("POST", f"/v1/showcase/{s['id']}/like")[1]["likes"], 1)
        self.assertEqual(self.b.call("POST", f"/v1/showcase/{s['id']}/like")[1]["likes"], 1)  # once per account
        self.assertEqual(self.dev.call("POST", f"/v1/showcase/{s['id']}/like")[1]["likes"], 2)
        self.assertEqual(self.b.call("DELETE", f"/v1/showcase/{s['id']}/like")[1]["likes"], 1)
        _, lst = self.b.call("GET", "/v1/showcase?filter=nexlevel")
        self.assertEqual(lst["works"][0]["likes"], 1)
        self.assertEqual(self.a.call("POST", "/v1/showcase", {"level_name": "x", "level_id": -4})[0], 400)
        _, prof = self.b.call("GET", "/v1/profile/2")
        self.assertEqual(prof["works"][0]["level_name"], "BloodLimit")

    def test_forum(self):
        status, p = self.a.call("POST", "/v1/forum", {"category": "help", "title": "Glow?", "body": "How do I glow"})
        self.assertEqual(status, 200)
        self.b.call("POST", f"/v1/forum/{p['id']}/reply", {"body": "Use additive blending"})
        _, t = self.b.call("GET", f"/v1/forum/{p['id']}")
        self.assertEqual(len(t["replies"]), 1)
        self.assertEqual(t["post"]["replies"], 1)
        self.assertIn("replied", self.a.call("GET", "/v1/notifications")[1]["notifications"][0]["text"])
        self.assertEqual(self.b.call("GET", "/v1/forum?q=glow")[1]["posts"][0]["id"], p["id"])
        self.assertEqual(self.b.call("GET", "/v1/forum?category=feedback")[1]["posts"], [])
        self.assertEqual(self.a.call("POST", "/v1/forum", {"category": "spam", "title": "x", "body": "y"})[0], 400)
        self.assertEqual(self.a.call("POST", "/v1/forum", {"category": "help", "title": "B4DW0RD", "body": "y"})[0], 400)
        # pinned first
        _, p2 = self.dev.call("POST", "/v1/forum", {"category": "feedback", "title": "v1.1.4 out", "body": "fixed"})
        self.assertEqual(self.a.call("POST", "/v1/admin/pin", {"target": p["id"]})[0], 403)
        self.dev.call("POST", "/v1/admin/pin", {"target": p["id"]})
        self.assertEqual(self.b.call("GET", "/v1/forum")[1]["posts"][0]["id"], p["id"])

    def test_rate_limit(self):
        codes = [self.a.call("POST", "/v1/forum", {"category": "help", "title": f"t{i}", "body": "b"})[0] for i in range(7)]
        self.assertEqual(codes[:5], [200] * 5)
        self.assertEqual(codes[5], 429)

    def test_reports_and_moderation(self):
        _, p = self.b.call("POST", "/v1/forum", {"category": "offtopic", "title": "spam", "body": "buy stuff"})
        self.assertEqual(self.a.call("POST", "/v1/report", {"kind": "post", "target": p["id"], "reason": "spam"})[0], 200)
        self.assertEqual(self.a.call("GET", "/v1/admin/reports")[0], 403)
        _, reps = self.dev.call("GET", "/v1/admin/reports")
        self.assertEqual(reps["reports"][0]["target"], p["id"])
        self.dev.call("POST", "/v1/admin/hide", {"kind": "post", "target": p["id"]})
        self.assertEqual(self.a.call("GET", "/v1/forum")[1]["posts"], [])
        self.assertEqual(self.dev.call("GET", "/v1/admin/reports")[1]["reports"], [])

    def test_staff_roles(self):
        add = lambda who, **b: who.call("POST", "/v1/admin/staff", b)
        self.assertEqual(add(self.a, account_id=3, role="admin")[0], 403)
        self.assertEqual(add(self.dev, username="nobody")[0], 404)
        self.assertEqual(add(self.dev, account_id=1)[0], 400)
        self.assertEqual(add(self.dev, username="ktusy", role="moderator")[0], 200)
        self.assertEqual(self.a.call("GET", "/v1/me")[1]["staff"]["role"], "moderator")
        self.assertEqual(self.a.call("GET", "/v1/profile/2")[1]["badges"], ["staff"])
        # permissions: a moderator mutes but doesn't ban, and never adds staff
        self.assertEqual(self.a.call("POST", "/v1/admin/user/3", {"action": "mute", "hours": 24})[0], 200)
        status, d = self.b.call("POST", "/v1/forum", {"category": "help", "title": "x", "body": "y"})
        self.assertEqual(status, 403)
        self.assertIn("muted", d["error"])
        self.assertEqual(self.b.call("PUT", "/v1/me", {"frame": "neon"})[0], 200)  # the rest still works
        self.a.call("POST", "/v1/admin/user/3", {"action": "unmute"})
        _, p = self.b.call("POST", "/v1/forum", {"category": "help", "title": "x", "body": "y"})
        self.assertIn("id", p)
        self.assertEqual(self.a.call("POST", "/v1/admin/ban", {"account_id": 3})[0], 403)
        self.assertEqual(add(self.a, account_id=3)[0], 403)
        # nobody touches the owner or an equal
        self.assertEqual(self.a.call("POST", "/v1/admin/user/1", {"action": "mute"})[0], 400)
        add(self.dev, account_id=3, role="moderator")
        self.assertEqual(self.a.call("POST", "/v1/admin/user/3", {"action": "warn", "reason": "x"})[0], 403)
        self.assertEqual(self.a.call("POST", "/v1/admin/hide", {"kind": "post", "target": p["id"]})[0], 403)
        self.dev.call("DELETE", "/v1/admin/staff/3")
        self.assertEqual(self.b.call("GET", "/v1/admin/users")[0], 403)
        _, u = self.a.call("POST", "/v1/admin/user/3", {"action": "warn", "reason": "no links"})
        self.assertEqual(u["warnings"][0]["reason"], "no links")
        self.assertTrue(any("no links" in n["text"] for n in self.b.call("GET", "/v1/notifications")[1]["notifications"]))
        # custom permissions, content tab, log
        add(self.dev, account_id=2, role="moderator", perms=["ban", "hide", "log"])
        self.assertEqual(self.a.call("GET", "/v1/admin/reports")[0], 403)
        self.a.call("POST", "/v1/admin/hide", {"kind": "post", "target": p["id"]})
        self.assertTrue(self.a.call("GET", "/v1/admin/content?kind=post")[1]["content"][0]["hidden"])
        self.a.call("POST", "/v1/admin/hide", {"kind": "post", "target": p["id"], "hidden": False})
        self.assertEqual(len(self.b.call("GET", "/v1/forum")[1]["posts"]), 1)
        self.assertEqual(self.a.call("GET", "/v1/admin/log")[1]["log"][0]["action"], "show")

    def test_temporary_ban(self):
        self.b.call("POST", "/v1/forum", {"category": "help", "title": "hi", "body": "x"})
        self.dev.call("POST", "/v1/admin/ban", {"account_id": 3, "hours": 24})
        self.assertEqual(self.b.call("GET", "/v1/me")[0], 401)
        self.assertEqual(len(self.a.call("GET", "/v1/forum")[1]["posts"]), 1)
        self.svc.run("UPDATE accounts SET banned_until=? WHERE account_id=3", int(time.time()) - 5)
        self.b.login(3, "spotyguys")  # over by itself
        self.dev.call("POST", "/v1/admin/ban", {"account_id": 3})
        self.assertEqual(self.a.call("GET", "/v1/forum")[1]["posts"], [])
        self.dev.call("POST", "/v1/admin/ban", {"account_id": 3, "banned": False})
        self.assertEqual(len(self.a.call("GET", "/v1/forum")[1]["posts"]), 1)

    def png(self, w=64, h=48, rows=0, extra=()):
        import base64, struct, zlib
        def chunk(t, d):
            return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
        return base64.b64encode(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) + b"".join(chunk(*c) for c in extra)
                                + chunk(b"IDAT", zlib.compress(b"\x00" * (rows or h) * (w * 4 + 1))) + chunk(b"IEND", b"")).decode()

    def test_rules(self):
        c = Client(self.svc)
        c.login(9, "newbie", rules=False)
        self.assertFalse(c.call("GET", "/v1/me")[1]["rules_accepted"])
        status, d = c.call("POST", "/v1/forum", {"category": "help", "title": "x", "body": "y"})
        self.assertEqual((status, d["code"]), (403, "rules"))
        c.agent = "NexLevel-mod"  # up to v2.1.0: no screen to accept them, never locked out
        self.assertEqual(c.call("POST", "/v1/forum", {"category": "help", "title": "old version", "body": "y"})[0], 200)
        c.agent = "NexLevel-mod/v2.2.0"
        _, r = c.call("GET", "/v1/rules")
        self.assertGreater(len(r["rules"]), 5)
        self.assertEqual(c.call("POST", "/v1/me/rules", {"version": 999})[0], 409)
        c.call("POST", "/v1/me/rules", {"version": r["version"]})
        self.assertEqual(c.call("POST", "/v1/forum", {"category": "help", "title": "x", "body": "y"})[0], 200)

    def test_pictures_in_chats_and_forum(self):
        up = lambda who, where: who.call("POST", "/v1/attachment", {"png": self.png(), "for": where})[1]["id"]
        self.a.call("POST", "/v1/friends/3")
        self.b.call("POST", "/v1/friends/2")
        stranger, helper = Client(self.svc), Client(self.svc)
        stranger.login(5, "stranger")
        helper.login(6, "helper")
        self.dev.call("POST", "/v1/admin/staff", {"account_id": 6, "role": "helper"})
        # private chat: text at once, the picture only after the staff's yes
        i = up(self.a, "dm")
        self.assertEqual(self.dev.call("GET", "/v1/admin/images")[1]["images"], [])  # not sent yet
        self.assertEqual(self.dev.call("GET", f"/v1/image/{i}")[0], 404)
        self.assertEqual(self.b.call("POST", "/v1/messages/2", {"body": "x", "image_id": i})[0], 400)  # not theirs
        self.assertEqual(self.a.call("POST", "/v1/messages/3", {"image_id": i})[0], 200)
        self.assertEqual(self.a.call("POST", "/v1/messages/3", {"image_id": i})[0], 400)  # once
        got = self.b.call("GET", "/v1/messages/2")[1]["messages"][0]["image"]
        self.assertEqual((got["status"], got["w"], "id" in got), ("pending", 64, False))
        self.assertEqual(self.a.call("GET", "/v1/messages/3")[1]["messages"][0]["image"]["id"], i)
        self.assertEqual([c.call("GET", f"/v1/image/{i}")[0] for c in (self.a, self.b, stranger, helper)], [200, 404, 404, 200])
        _, w = helper.call("GET", "/v1/admin/images")
        self.assertEqual((w["images"][0]["username"], "body" in w["images"][0]), ("Ktusy", False))
        self.assertEqual(stranger.call("POST", "/v1/admin/image", {"id": i, "action": "approve"})[0], 403)
        self.assertEqual(helper.call("POST", "/v1/admin/image", {"id": i, "action": "approve"})[0], 200)
        after = self.b.call("GET", "/v1/messages/2?after=99")[1]
        self.assertEqual((after["messages"], after["images"][0]["image"]["id"]), ([], i))  # an open chat learns it
        # once approved: the two of them, nobody else (not even the staff)
        self.assertEqual([c.call("GET", f"/v1/image/{i}")[0] for c in (self.a, self.b, stranger, helper)], [200, 200, 404, 404])
        self.assertEqual(stranger.call("POST", "/v1/report", {"kind": "image", "target": i})[0], 404)
        self.assertEqual(self.b.call("POST", "/v1/report", {"kind": "image", "target": i})[0], 200)
        self.assertEqual(helper.call("GET", f"/v1/image/{i}")[0], 200)  # reported: the staff can look again
        # forum: everyone after the yes; a no removes it and tells the author
        i = up(self.a, "forum")
        _, p = self.a.call("POST", "/v1/forum", {"category": "showoff", "title": "Look", "body": "my level", "image_id": i})
        self.assertNotIn("id", Client(self.svc).call("GET", f"/v1/forum/{p['id']}")[1]["post"]["image"])
        self.assertEqual(self.dev.call("GET", "/v1/admin/images")[1]["images"][0]["title"], "Look")
        self.dev.call("POST", "/v1/admin/image", {"id": i, "action": "approve"})
        self.assertEqual(Client(self.svc).call("GET", f"/v1/image/{i}")[0], 200)
        i = up(self.b, "forum")
        self.b.call("POST", f"/v1/forum/{p['id']}/reply", {"image_id": i})
        self.dev.call("POST", "/v1/admin/image", {"id": i, "action": "reject"})
        self.assertEqual(self.a.call("GET", f"/v1/forum/{p['id']}")[1]["replies"][0]["image"], {"status": "removed"})
        self.assertTrue(any("didn't approve" in n["text"] for n in self.b.call("GET", "/v1/notifications")[1]["notifications"]))
        # staff can't approve their own; blocked players can't send any
        i = up(helper, "forum")
        helper.call("POST", f"/v1/forum/{p['id']}/reply", {"image_id": i})
        self.assertEqual(helper.call("POST", "/v1/admin/image", {"id": i, "action": "approve"})[0], 403)
        self.dev.call("POST", "/v1/admin/picture", {"account_id": 3, "action": "block"})
        self.assertEqual(self.b.call("POST", "/v1/attachment", {"png": self.png(), "for": "forum"})[0], 403)

    def test_accepting_makes_the_team(self):
        _, r = self.a.call("POST", "/v1/recruit", {"level_name": "Wave Chambers", "roles": ["layout", "decorator"], "description": "d"})
        rid = r["id"]
        base = f"/v1/recruit/{rid}/applications"
        self.assertEqual(self.b.call("POST", f"/v1/recruit/{rid}/apply", {"message": "me", "role": "verifier"})[0], 400)
        self.assertEqual(self.b.call("POST", f"/v1/recruit/{rid}/apply", {"message": "me", "role": "decorator"})[0], 200)
        self.assertEqual(self.dev.call("POST", f"/v1/recruit/{rid}/apply", {})[0], 200)  # older mods send no role
        # private chat: the author writes first
        self.assertEqual(self.b.call("POST", "/v1/messages/2", {"body": "hi"})[0], 403)
        self.assertEqual(self.a.call("POST", "/v1/messages/3", {"body": "hi"})[0], 200)
        self.assertEqual(self.b.call("POST", "/v1/messages/2", {"body": "hello"})[0], 200)
        _, c = self.a.call("GET", "/v1/messages/3")
        self.assertFalse(c["friends"])
        self.assertIsNone(c["other"])  # only friends see who is online
        self.assertEqual(len(self.b.call("GET", "/v1/messages")[1]["conversations"]), 1)
        # accepting
        self.assertEqual(self.b.call("POST", base + "/3", {"action": "accept"})[0], 404)
        self.assertEqual(self.a.call("POST", base + "/99", {"action": "accept"})[0], 404)
        self.assertEqual(self.a.call("POST", base + "/3", {"action": "x"})[0], 400)
        status, d = self.a.call("POST", base + "/3", {"action": "accept"})
        self.assertEqual(status, 200, d)
        tid = d["team_id"]
        self.assertTrue(tid and d["applications"][0]["in_team"])
        self.assertEqual(self.a.call("POST", base + "/3", {"action": "accept"})[1]["team_id"], tid)
        self.assertEqual(self.a.call("POST", base + "/1", {"action": "accept"})[1]["team_id"], tid)
        _, team = self.b.call("GET", f"/v1/teams/{tid}")
        self.assertEqual((team["name"], len(team["members"])), ("Wave Chambers", 3))
        self.assertEqual([m["role"] for m in team["members"] if m["account_id"] == 3], ["Decorator"])
        self.assertEqual(sum(n["kind"] == "team" for n in self.b.call("GET", "/v1/notifications")[1]["notifications"]), 1)
        # declined: no chat anymore
        self.b.call("DELETE", f"/v1/teams/{tid}/members/3")
        _, d = self.a.call("POST", base + "/3", {"action": "decline"})
        self.assertEqual(self.a.call("GET", "/v1/recruit")[1]["requests"][0]["applied"], 1)
        self.assertEqual(self.b.call("POST", "/v1/messages/2", {"body": "why"})[0], 403)
        # the team is gone: accepting makes a new one, never someone else's with the same number
        self.dev.call("DELETE", f"/v1/teams/{tid}/members/1")
        self.a.call("DELETE", f"/v1/teams/{tid}/members/2")
        _, other = self.dev.call("POST", "/v1/teams", {"name": "Other"})
        _, d = self.a.call("POST", base + "/3", {"action": "accept"})
        self.assertNotEqual(d["team_id"], other["id"])

    def test_frames(self):
        late, server.NEW_YEAR_UNTIL = server.NEW_YEAR_UNTIL, time.time() + 99
        try:
            self.assertEqual(self.a.call("GET", "/v1/me")[1]["frames"], [])  # an older mod
            self.assertEqual(self.a.call("PUT", "/v1/me", {"frame": "2027"})[0], 403)
            self.a.agent = "NexLevel-mod/v2.4.0"
            self.assertEqual(self.a.call("GET", "/v1/me")[1]["frames"], ["2027"])
            server.NEW_YEAR_UNTIL = 0
            self.b.agent = self.a.agent
            self.assertEqual(self.b.call("GET", "/v1/me")[1]["frames"], [])
        finally:
            server.NEW_YEAR_UNTIL = late
        self.assertEqual(self.a.call("PUT", "/v1/me", {"frame": "2027"})[1]["frame"], "2027")
        self.assertEqual(self.a.call("PUT", "/v1/me", {"frame": "creator"})[0], 403)
        self.assertIn(self.a.call("POST", "/v1/admin/user/2", {"action": "creator_on"})[0], (403, 404))
        status, u = self.dev.call("POST", "/v1/admin/user/2", {"action": "creator_on"})
        self.assertTrue(status == 200 and u["creator"], u)
        self.assertEqual(self.a.call("PUT", "/v1/me", {"frame": "creator"})[1]["frame"], "creator")
        self.dev.call("POST", "/v1/admin/user/2", {"action": "creator_off"})
        me = self.a.call("GET", "/v1/me")[1]
        self.assertEqual((me["frame"], me["frames"]), ("none", ["2027"]))

    def test_teams(self):
        _, t = self.a.call("POST", "/v1/teams", {"name": "Wave Chambers"})
        url = f"/v1/teams/{t['id']}"
        self.assertEqual(self.a.call("POST", url + "/invite", {"account_id": 3})[0], 403)  # not friends
        self.a.call("POST", "/v1/friends/3")
        self.b.call("POST", "/v1/friends/2")
        self.assertEqual(self.a.call("POST", url + "/invite", {"account_id": 3, "role": "Deco"})[0], 200)
        self.assertEqual(self.b.call("GET", url + "/messages")[0], 404)  # not until they accept
        self.assertEqual(self.b.call("GET", "/v1/teams")[1]["invites"][0]["by"], "Ktusy")
        self.assertTrue(self.b.call("GET", "/v1/notifications")[1]["notifications"][0]["pending"])
        self.assertEqual(self.b.call("POST", url + "/join")[0], 200)
        _, msg = self.a.call("POST", url + "/messages", {"body": "hello team"})
        self.assertEqual(self.b.call("GET", "/v1/inbox")[1]["teams"][0]["unread"], 1)
        self.assertEqual(self.b.call("GET", url + "/messages")[1]["messages"][0]["name"], "Ktusy")
        self.assertEqual(self.b.call("GET", "/v1/inbox")[1]["teams"], [])
        self.assertEqual(self.dev.call("GET", url + "/messages")[0], 404)  # even the owner of the server isn't in the chat
        self.assertEqual(self.a.call("POST", url + "/messages", {"body": "badword"})[0], 400)
        self.assertEqual(self.dev.call("POST", "/v1/report", {"kind": "team_message", "target": msg["id"]})[0], 404)
        self.assertEqual(self.b.call("POST", "/v1/report", {"kind": "team_message", "target": msg["id"]})[0], 200)
        r = self.dev.call("GET", "/v1/admin/reports")[1]["reports"][0]
        self.assertEqual((r["about_name"], "hello team" in r["reason"]), ("Ktusy", True))
        self.assertEqual(self.dev.call("GET", "/v1/admin/user/2")[1]["reports"], 1)
        # the whole team gets the room, also when no longer friends
        self.a.call("DELETE", "/v1/friends/3")
        self.assertEqual(self.a.call("POST", url + "/room", {"code": "ABC123", "level": "X"})[1]["invited"], 1)
        self.assertEqual(self.b.call("GET", "/v1/inbox")[1]["invites"][0]["code"], "ABC123")
        self.assertEqual(self.b.call("DELETE", url + "/members/2")[0], 403)
        self.a.call("DELETE", url + "/members/2")  # the owner leaves: the other one takes over
        self.assertEqual(self.b.call("GET", url)[1]["owner"], 3)
        self.b.call("DELETE", url + "/members/3")
        self.assertIsNone(self.svc.one("SELECT 1 FROM teams"))

    def test_profile_for_viewer(self):
        self.a.call("POST", "/v1/me/presence", {"status": "editor", "level": "Moonlit"})
        self.assertNotIn("status", self.b.call("GET", "/v1/profile/2")[1])  # friends only
        self.a.call("POST", "/v1/friends/3")
        self.b.call("POST", "/v1/friends/2")
        _, p = self.b.call("GET", "/v1/profile/2")
        self.assertEqual((p["friend"], p["status"], p["stats"]["likes"]), (True, "editor", 0))

    def test_ban(self):
        self.b.call("POST", "/v1/forum", {"category": "help", "title": "hi", "body": "x"})
        self.assertEqual(self.dev.call("POST", "/v1/admin/ban", {"account_id": 1})[0], 400)  # not the admin
        self.dev.call("POST", "/v1/admin/ban", {"account_id": 3})
        self.assertEqual(self.b.call("GET", "/v1/me")[0], 401)  # session gone
        self.assertEqual(self.a.call("GET", "/v1/forum")[1]["posts"], [])  # content hidden
        c = Client(self.svc)
        status, _ = c.call("POST", "/v1/auth", {"account_id": 3, "user_id": 1, "username": "s", "argon_token": "ok-3"})
        self.assertEqual(status, 403)
        self.assertEqual(self.a.call("GET", "/v1/profile/3")[0], 404)

    def together(self, seconds, code="ROOM1", *clients):
        """Both players say they are in the same room, a minute at a time."""
        real = server.now
        start = real()
        try:
            for i in range(seconds // 60 + 1):
                server.now = lambda i=i: start + i * 60
                for c in clients:
                    assert c.call("POST", "/v1/me/presence", {"status": "room", "level": "x", "code": code})[0] == 200
        finally:
            server.now = real

    def test_coins_shop_and_friend_code(self):
        code = self.a.call("GET", "/v1/coins")[1]["code"]
        self.assertEqual(self.a.call("POST", "/v1/coins/code", {"code": code})[0], 400)  # own code
        self.assertEqual(self.b.call("POST", "/v1/coins/code", {"code": "NOPE"})[0], 404)
        self.assertEqual(self.b.call("POST", "/v1/coins/code", {"code": code.lower()})[0], 200)
        self.assertEqual(self.b.call("POST", "/v1/coins/code", {"code": code})[0], 409)
        self.assertEqual(self.a.call("POST", "/v1/coins/code", {"code": self.b.call("GET", "/v1/coins")[1]["code"]})[0], 400)  # not both ways
        self.together(10 * 60, "ROOM1", self.a, self.b)
        self.assertEqual(self.a.call("GET", "/v1/coins")[1]["coins"], 0)
        self.svc.pairs.clear()
        self.together(10 * 60, "ROOM1", self.a, self.b)
        for c in (self.a, self.b):
            me = c.call("GET", "/v1/me")[1]
            self.assertEqual(me["coins"], 70)  # 50 friend + 20 day
            self.assertIn("duo", me["frames"])
        self.together(30 * 60, "ROOM1", self.a, self.b)
        self.assertEqual(self.a.call("GET", "/v1/me")[1]["coins"], 70)  # once a day, once per friend
        # shop
        self.assertEqual(self.a.call("PUT", "/v1/me", {"frame": "mint"})[0], 403)
        self.assertEqual(self.a.call("POST", "/v1/shop/dragon")[0], 400)
        self.assertEqual(self.a.call("POST", "/v1/shop/nothing")[0], 404)
        s, shop = self.a.call("POST", "/v1/shop/mint")
        self.assertEqual((s, shop["coins"]), (200, 10))
        self.assertEqual(self.a.call("POST", "/v1/shop/mint")[0], 409)
        self.assertEqual(self.a.call("PUT", "/v1/me", {"frame": "mint"})[0], 200)
        self.assertEqual(self.b.call("GET", "/v1/profile/2")[1]["avatar"]["frame"], "mint")
        self.assertEqual(self.a.call("PUT", "/v1/me", {"name_color": "name-gold"})[0], 403)
        self.assertEqual(self.a.call("PUT", "/v1/me", {"name_color": "mint"})[0], 403)
        self.assertEqual(self.dev.call("POST", "/v1/admin/coins", {"username": "ktusy", "amount": 300, "reason": "Contest"})[0], 200)
        self.assertEqual(self.dev.call("POST", "/v1/admin/coins", {"username": "ktusy", "amount": -900, "reason": "x"})[0], 400)
        self.assertEqual(self.b.call("POST", "/v1/admin/coins", {"username": "spotyguys", "amount": 300, "reason": "me"})[0], 403)
        self.assertEqual(self.a.call("POST", "/v1/shop/name-gold")[1]["coins"], 160)
        self.assertEqual(self.a.call("PUT", "/v1/me", {"name_color": "name-gold"})[0], 200)
        self.assertEqual(self.dev.call("GET", "/v1/admin/shop")[1]["sold"], 2)
        self.assertEqual(len([x for x in server.SHOP.values() if x["kind"] == "frame"]), 50)
        self.assertEqual(self.dev.call("POST", "/v1/admin/user/2", {"action": "creator_on"})[0], 200)  # bought frames stay
        self.assertEqual(sorted(self.a.call("GET", "/v1/me")[1]["frames"]), ["creator", "duo", "mint"])

    def test_party(self):
        self.assertIsNone(self.a.call("GET", "/v1/party")[1]["party"])
        self.assertEqual(self.a.call("POST", "/v1/admin/party", {"theme": "x", "starts": server.now()})[0], 403)
        self.assertEqual(self.dev.call("POST", "/v1/admin/party", {"theme": "Neon city", "starts": server.now() - 1})[0], 200)
        self.assertTrue(self.a.call("POST", "/v1/party/going")[1]["party"]["me"])
        self.a.call("GET", "/v1/inbox")
        self.assertIn("Build Party has started", self.a.call("GET", "/v1/notifications")[1]["notifications"][0]["text"])
        self.together(20 * 60, "ROOM1", self.a, self.b)
        self.assertEqual(self.a.call("GET", "/v1/me")[1]["coins"], 50)  # 30 party + 20 day
        self.assertEqual(self.b.call("GET", "/v1/me")[1]["coins"], 50)

    def test_helped(self):
        pid = self.a.call("POST", "/v1/forum", {"category": "help", "title": "How?", "body": "x"})[1]["id"]
        rid = self.b.call("POST", f"/v1/forum/{pid}/reply", {"body": "so"})[1]["id"]
        self.assertEqual(self.b.call("POST", f"/v1/forum/{rid}/helped")[0], 403)
        self.assertEqual(self.a.call("POST", f"/v1/forum/{rid}/helped")[0], 200)
        self.assertEqual(self.a.call("POST", f"/v1/forum/{rid}/helped")[0], 409)
        self.assertEqual(self.b.call("GET", "/v1/me")[1]["coins"], 15)

    def test_team_tasks(self):
        tid = self.a.call("POST", "/v1/teams", {"name": "Wave"})[1]["id"]
        self.assertEqual(self.b.call("GET", f"/v1/teams/{tid}/tasks")[0], 404)
        t = self.a.call("POST", f"/v1/teams/{tid}/tasks", {"text": "Layout"})[1]["tasks"][0]
        self.assertEqual(self.a.call("POST", f"/v1/teams/{tid}/tasks", {"text": "x", "who": 3})[0], 400)
        t = self.a.call("PUT", f"/v1/teams/{tid}/tasks/{t['id']}", {"done": True, "who": 2})[1]["tasks"][0]
        self.assertEqual((t["done"], t["who"]), (True, 2))
        self.assertEqual(self.b.call("DELETE", f"/v1/teams/{tid}/tasks/{t['id']}")[0], 404)
        self.assertEqual(self.a.call("DELETE", f"/v1/teams/{tid}/tasks/{t['id']}")[1]["tasks"], [])

    def test_crashes(self):
        log = ("=== Exception Information ===\nFaulty Module: C:\\Users\\Mario Rossi\\GD\\GeometryDash.exe\nException Code: 0xc0000005 (Access Violation)\n"
               "=== Stack trace ===\n- 0x1a8756009e9 [hook handler]\n- GeometryDash.exe + 0x5b6bc (FLAlertLayer::onButtonTag + 0x4c)\n")
        anon = Client(self.svc)
        self.assertEqual(anon.call("POST", "/v1/crash", {"text": log, "version": "v2.4.0", "doing": "in a room"})[0], 200)
        self.assertEqual(self.a.call("POST", "/v1/crash", {"text": log, "version": "v2.4.0"})[0], 200)
        self.assertEqual(self.a.call("POST", "/v1/crash", {"text": "x"})[0], 400)
        c = self.dev.call("GET", "/v1/admin/crashes")[1]["crashes"]
        self.assertEqual((len(c), c[0]["count"], c[0]["players"], c[0]["title"]), (1, 2, 2, "FLAlertLayer::onButtonTag + 0x4c"))
        text = self.dev.call("GET", f"/v1/admin/crashes/{c[0]['sig']}")[1]["text"]
        self.assertNotIn("Mario", text)
        self.assertEqual(self.a.call("GET", "/v1/admin/crashes")[0], 403)
        self.assertTrue(self.dev.call("POST", f"/v1/admin/crashes/{c[0]['sig']}", {"fixed": True})[1]["crashes"][0]["fixed"])
        self.assertEqual(self.dev.call("GET", "/v1/admin/stats")[1]["crashes"], 0)

    def test_appeals(self):
        self.assertEqual(self.a.call("POST", "/v1/appeal", {"text": "please"})[0], 400)
        self.dev.call("POST", "/v1/admin/user/2", {"action": "mute", "hours": 24})
        self.assertEqual(self.a.call("POST", "/v1/appeal", {"text": "It was a joke"})[0], 200)
        self.assertEqual(self.a.call("POST", "/v1/appeal", {"text": "again"})[0], 409)
        ap = self.dev.call("GET", "/v1/admin/appeals")[1]["appeals"][0]
        self.assertEqual((ap["muted_by"], ap["muted_for"]), ("MrPiatto", "24 h"))
        self.assertEqual(self.dev.call("POST", f"/v1/admin/appeals/{ap['id']}", {"accept": True, "answer": "Ok"})[0], 200)
        self.assertEqual(self.a.call("GET", "/v1/me")[1]["muted_until"], 0)
        self.assertEqual(self.dev.call("POST", f"/v1/admin/appeals/{ap['id']}", {"accept": False})[0], 404)

    def test_report_desk(self):
        pid = self.a.call("POST", "/v1/forum", {"category": "help", "title": "Song?", "body": "which"})[1]["id"]
        rid = self.b.call("POST", f"/v1/forum/{pid}/reply", {"body": "quit the game"})[1]["id"]
        for _ in range(2):
            self.assertEqual(self.a.call("POST", "/v1/report", {"kind": "post", "target": rid, "reason": "insult"})[0], 200)
        g = self.dev.call("GET", "/v1/admin/reported")[1]["reports"]
        self.assertEqual((len(g), g[0]["count"], g[0]["about"]), (1, 1, 3))  # the same player counts once
        self.assertEqual(self.a.call("GET", "/v1/admin/reported")[0], 403)
        path = f"/v1/admin/reported/post/{rid}"
        d = self.dev.call("GET", path)[1]
        self.assertEqual([x["reported"] for x in d["context"]], [False, True])
        self.assertEqual(d["reporters"][0]["judged"], 0)
        self.assertEqual(self.dev.call("POST", path, {"action": "claim"})[0], 200)
        self.dev.call("POST", "/v1/admin/staff", {"account_id": 2, "role": "helper"})
        self.assertEqual(self.a.call("POST", path, {"action": "claim"})[0], 409)
        self.assertEqual(self.dev.call("POST", path, {"action": "answer", "to": "reporters", "text": "Thank you"})[0], 200)
        self.assertIn("Thank you", self.a.call("GET", "/v1/notifications")[1]["notifications"][0]["text"])
        self.assertEqual(self.dev.call("POST", path, {"action": "close", "outcome": "right"})[0], 200)
        d = self.dev.call("GET", path)[1]
        self.assertEqual((d["reporters"][0]["judged"], d["reporters"][0]["right"], d["about"]["right"], d["open"]), (1, 1, 1, False))
        f = self.dev.call("GET", "/v1/admin/file/3")[1]
        self.assertIn("Reported by 1 player, it was right", [e["text"] for e in f["events"]])
        self.assertIsNone(self.a.call("GET", "/v1/admin/file/3")[1]["coins"])  # coins: only the owner
        self.assertEqual(self.dev.call("GET", "/v1/admin/overview")[1]["reports"], 0)

    def test_rooms_never_show_codes(self):
        self.a.call("POST", "/v1/me/presence", {"status": "room", "level": "Lvl", "code": "SECRET99"})
        s, r = self.dev.call("GET", "/v1/admin/rooms")
        self.assertEqual((r["rooms"][0]["level"], r["rooms"][0]["count"]), ("Lvl", 1))
        self.assertNotIn("SECRET99", json.dumps(r))

    def test_bad_input_never_crashes(self):
        for method, path, raw in [("POST", "/v1/forum", b"{not json"), ("POST", "/v1/forum", b"[1,2]"),
                                  ("POST", "/v1/report", json.dumps({"kind": "post", "target": "x"}).encode()),
                                  ("GET", "/v1/nope", b""), ("GET", "/v1/profile/abc", b"")]:
            status, data = self.svc.handle(method, path, {"Authorization": "Bearer " + self.a.session}, raw)
            self.assertIn(status, (400, 404), (path, data))

    def test_http_server(self):
        from http.server import ThreadingHTTPServer
        httpd = ThreadingHTTPServer(("127.0.0.1", 0), make_handler(self.svc))
        threading.Thread(target=httpd.serve_forever, daemon=True).start()
        port = httpd.server_address[1]
        try:
            with urllib.request.urlopen(f"http://127.0.0.1:{port}/v1/health") as r:
                self.assertEqual(json.loads(r.read()), {"ok": True})
            req = urllib.request.Request(f"http://127.0.0.1:{port}/v1/me", headers={"Authorization": "Bearer " + self.a.session})
            with urllib.request.urlopen(req) as r:
                self.assertEqual(json.loads(r.read())["username"], "Ktusy")
            big = urllib.request.Request(f"http://127.0.0.1:{port}/v1/forum", data=b"x" * 20000, method="POST")
            with self.assertRaises(urllib.error.HTTPError) as e:
                urllib.request.urlopen(big)
            self.assertEqual(e.exception.code, 413)
        finally:
            httpd.shutdown()


if __name__ == "__main__":
    unittest.main()
