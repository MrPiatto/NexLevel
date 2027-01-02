"""python3 -m unittest test_bot   (from community/bot; the last class needs discord.py)"""
import base64
import datetime
import os
import socketserver
import struct
import sys
import tempfile
import threading
import time
import types
import unittest
import zlib
from unittest import mock

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path[:0] = [HERE, os.path.dirname(HERE)]
import feed
import server
from test_server import Client, fake_verify


def png(w, h):
    part = lambda t, d: struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d))
    raw = (b"\0" + b"\x80\x20\xff" * w) * h
    data = b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(raw)) + part(b"IEND", b"")
    return base64.b64encode(data).decode()


class Setup(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.db = os.path.join(self.dir.name, "c.db")
        self.svc = server.Community(self.db, admins=[1], words=["badword"], verify=fake_verify)
        self.dev, self.a = Client(self.svc), Client(self.svc)
        self.dev.login(1, "MrPiatto")
        self.a.login(2, "Nova")
        self.state = feed.State(os.path.join(self.dir.name, "s.json"))
        self.feed = feed.Feed(self.db, self.state, now=lambda: time.time() + feed.WAIT + 5)

    def tearDown(self):
        self.svc.db.close()
        self.dir.cleanup()

    def level(self, name="Castle", **more):
        return self.a.call("POST", "/v1/showcase", dict({"level_name": name}, **more))[1]["id"]


class TestFeed(Setup):
    def test_only_new_posts_once(self):
        self.level("Old one")
        self.feed.start()
        self.assertEqual(self.feed.new("showcase"), [])
        img = self.a.call("POST", "/v1/image", {"png": png(64, 40)})[1]["id"]
        i = self.level("Castle", image_id=img, difficulty="Insane Demon", level_id=123)
        [(got, m)] = self.feed.new("showcase")
        self.assertEqual((got, m["title"], m["fields"][1]), (i, "Castle", ("Level ID", "123")))
        self.assertTrue(m["image"].startswith(b"\x89PNG"))
        self.assertEqual(self.feed.new("showcase"), [])
        self.state.save()
        again = feed.Feed(self.db, feed.State(self.state.path), now=self.feed.now)  # the bot restarts
        again.start()
        self.assertEqual(again.new("showcase"), [])

    def test_waits_and_respects_rules(self):
        self.feed.start()
        self.level("Fresh")
        soon = feed.Feed(self.db, self.state, now=time.time)
        self.assertEqual(soon.new("showcase"), [])  # too early: not lost, only later
        self.assertEqual(len(self.feed.new("showcase")), 1)
        self.level("Before the new rules")
        self.svc.run("UPDATE accounts SET rules=1 WHERE account_id=2")
        self.assertEqual(self.feed.new("showcase"), [])

    def test_recruit_and_forum(self):
        self.feed.start()
        r = self.a.call("POST", "/v1/recruit", {"level_name": "Cave", "roles": ["decorator", "layout"], "description": "Hi @everyone [x](http://a.b)"})[1]["id"]
        p = self.a.call("POST", "/v1/forum", {"category": "help", "title": "How?", "body": "Help me"})[1]["id"]
        self.a.call("POST", f"/v1/forum/{p}/reply", {"body": "a reply is not told"})
        [(_, m)] = self.feed.new("recruit")
        self.assertIn("Decorator, Layout builder", m["fields"][0])
        self.assertNotIn("@everyone", m["text"])
        self.assertNotIn("[x](", m["text"])
        self.assertEqual([x[0] for x in self.feed.new("forum")], [p])
        self.state.data["told"] = {f"recruit:{r}": {"at": time.time()}, f"forum:{p}": {"at": time.time()}}
        self.assertEqual(self.feed.gone(), [])
        self.a.call("POST", f"/v1/recruit/{r}/close", {})
        self.dev.call("POST", "/v1/admin/hide", {"kind": "post", "target": p})
        self.assertEqual(sorted(self.feed.gone()), sorted([f"forum:{p}", f"recruit:{r}"]))

    def test_staff_says_nothing_private(self):
        self.feed.start()
        i = self.level()
        self.dev.call("POST", "/v1/report", {"kind": "showcase", "target": i, "reason": "secret words"})
        got = self.feed.staff()
        self.assertEqual(got[0]["title"], "1 new report in NexLevel")
        self.assertNotIn("secret", str(got))
        self.assertEqual(self.feed.staff(), [])

    def test_top_and_player(self):
        self.assertIsNone(self.feed.top())
        i = self.level("Castle")
        self.dev.call("POST", f"/v1/showcase/{i}/like", {})
        self.assertIn("**1. Castle** by Nova - 1 like", self.feed.top()["text"])
        self.assertEqual(self.feed.player("nova")["title"], "Nova")
        self.assertIsNone(self.feed.player("nobody"))

    def test_plan(self):
        friday = datetime.datetime(2027, 1, 8, 17, 3)
        self.assertEqual(self.feed.due(friday), "challenge")
        self.assertIsNone(self.feed.due(friday.replace(minute=40)))
        self.assertIsNone(self.feed.due(friday.replace(hour=18)))
        self.assertEqual(self.feed.due(friday + datetime.timedelta(days=7)), "challenge")
        self.assertNotEqual(self.feed.challenge("x")["title"], self.feed.challenge("x")["title"])

    def test_release(self):
        m = feed.say_release({"tag": "v2.4.0", "text": "# x\n- **Links** @here\n- two\ntext"})
        self.assertEqual(m["title"], "NexLevel 2.4.0 is out")
        self.assertIn("• **Links**", m["text"])
        self.assertNotIn("@here", m["text"])

    def test_relay(self):
        def text(s):
            return s.encode().ljust(21, b"\0")
        rec = lambda listed, host, level: struct.pack("<IBBBH", 7, listed, 3, 16, 999) + text(host) + text(level) + b"\x0b"

        class H(socketserver.BaseRequestHandler):
            def handle(self):
                kind = self.request.recv(64)[5]
                head = struct.pack("<IB", 0x4C52584E, 1)
                if kind == 11:
                    self.request.sendall(head + b"\x8a" + struct.pack("<III", 2, 5, 42))
                else:
                    self.request.sendall(head + b"\x87" + struct.pack("<H", 2) + rec(1, "Nova", "My *level*") + rec(2, "Kiro", "Cave"))
        with socketserver.TCPServer(("127.0.0.1", 0), H) as s:
            threading.Thread(target=s.serve_forever, daemon=True).start()
            at = {"host": "127.0.0.1", "port": s.server_address[1]}
            self.assertEqual(feed.online(**at), (2, 5, 42))
            m = feed.board(feed.rooms(**at), feed.online(**at))
            s.shutdown()
        self.assertIn("🟢 **My \\*level\\*** hosted by Nova - 3/16", m["text"])
        self.assertIn("ask to join", m["text"])
        self.assertNotIn("999", m["text"])  # never the key


class TestBot(Setup):
    def test_posts_and_deletes(self):
        try:
            import asyncio
            import discord
            import bot
        except ImportError:
            self.skipTest("discord.py is not installed")

        class Channel:
            def __init__(self, i, name):
                self.id, self.name, self.sent, self.mention = i, name, [], f"<#{i}>"

            async def send(self, **k):
                self.sent.append(k)
                return types.SimpleNamespace(id=len(self.sent), channel=self, pin=mock.AsyncMock())

        async def run():
            b = bot.Bot(5, self.feed)
            self.assertFalse(b.intents.message_content or b.intents.messages)
            self.assertEqual(sorted(c.name for c in b.tree.get_commands()), ["bot", "download", "online", "player", "rooms", "top"])
            levels, news = Channel(1, "🌌・levels"), Channel(2, "📢・announcements")
            role = types.SimpleNamespace(name="📢 Updates", mention="<@&9>", id=9)
            b.get_guild = lambda i: types.SimpleNamespace(text_channels=[levels, news], roles=[role])
            self.feed.start()
            i = self.level("Castle")
            self.a.call("POST", "/v1/recruit", {"level_name": "Cave", "roles": ["layout"], "description": "no channel for this"})
            await b.posts()
            self.assertEqual(levels.sent[0]["embed"].title, "Castle")
            self.assertEqual(levels.sent[0]["allowed_mentions"].to_dict(), discord.AllowedMentions.none().to_dict())
            self.assertEqual(list(self.state.data["told"]), [f"showcase:{i}"])
            gone = mock.AsyncMock()
            b.get_partial_messageable = lambda c: types.SimpleNamespace(get_partial_message=lambda m: types.SimpleNamespace(delete=gone))
            self.dev.call("POST", "/v1/admin/hide", {"kind": "showcase", "target": i})
            await b.posts()
            gone.assert_awaited_once()
            self.assertEqual(self.state.data["told"], {})
            for tag in ("v1", "v1", "v2"):  # the first one it sees is not news
                b.release_at = 0
                with mock.patch.object(feed, "latest_release", return_value={"tag": tag, "text": "- new"}):
                    await b.releases()
            self.assertEqual([(s["content"], s["embed"].title) for s in news.sent], [("<@&9>", "NexLevel v2 is out".replace("v2", "2"))])
            self.state.data["off"] = ["showcase"]
            self.level("Quiet")
            await b.posts()
            self.assertEqual(len(levels.sent), 1)
            await b.close()
        asyncio.run(run())

    def test_welcome(self):
        try:
            import asyncio
            import discord
            import bot
            from PIL import Image
        except ImportError:
            self.skipTest("discord.py or pillow is not installed")

        async def run():
            b = bot.Bot(5, self.feed)
            send = mock.AsyncMock()
            room = types.SimpleNamespace(name="👋・welcome", mention="<#1>", send=send)
            guild = types.SimpleNamespace(id=5, member_count=128, text_channels=[room], roles=[],
                                          channels=[room, types.SimpleNamespace(name="📥・download", mention="<#2>")])
            b.get_guild = lambda i: guild
            asset = mock.Mock()
            asset.replace.return_value.read = mock.AsyncMock(return_value=base64.b64decode(png(256, 256)))
            new = types.SimpleNamespace(id=77, guild=guild, bot=False, mention="<@77>", display_avatar=asset)
            await b.on_member_join(new)
            k = send.await_args.kwargs
            self.assertIn("<@77>", k["content"])
            self.assertEqual(k["embed"].description, "📥 Get the mod: <#2>")  # only the channels that are there
            self.assertEqual(Image.open(k["file"].fp).size, (1200, 420))
            self.assertEqual(k["allowed_mentions"].to_dict(), {"parse": [], "users": [77], "replied_user": True})
            asset.replace.return_value.read.return_value = b"not a picture"
            await b.on_member_join(new)
            self.assertEqual(send.await_count, 2)
            await b.on_member_join(types.SimpleNamespace(**dict(vars(new), bot=True)))
            self.assertEqual(send.await_count, 2)
            for _ in range(20):
                await b.on_member_join(new)
            self.assertEqual(send.await_count, 8)  # a raid
            b.joined = []
            self.state.data["off"] = ["welcome"]
            await b.on_member_join(new)
            self.assertEqual(send.await_count, 8)
            await b.close()
        asyncio.run(run())


if __name__ == "__main__":
    unittest.main()
