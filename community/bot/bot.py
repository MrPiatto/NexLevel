#!/usr/bin/env python3
"""The NexLevel Discord bot. Runs next to the community server (nexlevel-discord.service).

It tells the Discord server what happens in the mod, keeps a list of the open rooms and answers a few commands.
Channels and roles are found by name, so they can be moved; one that doesn't exist is skipped.
Needs: DISCORD_TOKEN, DISCORD_GUILD. Optional: NEXLEVEL_DB, NEXLEVEL_BOT_STATE, NEXLEVEL_RELAY.
"""
import asyncio
import datetime
import io
import logging
import os
import random
import time
import zoneinfo

import discord
from discord import app_commands
from discord.ext import tasks

import feed
import welcome

log = logging.getLogger("nexlevel")
ROME = zoneinfo.ZoneInfo("Europe/Rome")
HOST, _, PORT = os.environ.get("NEXLEVEL_RELAY", "127.0.0.1:47800").partition(":")
RELAY = {"host": HOST, "port": int(PORT or 47800)}
NOBODY = discord.AllowedMentions.none()
FEATURES = {"welcome": "Welcome for new members", "showcase": "New Showcase levels", "recruit": "New Recruit posts", "forum": "New Forum posts", "rooms": "List of open rooms",
            "releases": "New versions", "staff": "Reports and pictures, for the staff", "questions": "Questions (Tue, Thu, Sun)",
            "challenges": "Challenge of the week (Fri)", "top": "Most liked levels (Mon)"}
WHERE = {"welcome": "welcome", "showcase": "levels", "recruit": "recruit", "forum": "mod-forum", "rooms": "find-a-room", "releases": "announcements",
         "staff": "alerts", "questions": "chat", "challenges": "chat", "top": "levels"}


def build(m):
    e = discord.Embed(title=m["title"][:256], description=m.get("text", "")[:4000], color=m["color"], url=m.get("url"))
    for name, value in m.get("fields") or []:
        e.add_field(name=name, value=value[:1000] or "-")
    if m.get("foot"):
        e.set_footer(text=m["foot"])
    files = []
    if m.get("image"):
        files = [discord.File(io.BytesIO(m["image"]), "level.png")]
        e.set_image(url="attachment://level.png")
    return e, files


class Bot(discord.Client):
    def __init__(self, guild_id, feed_, members=True):
        # It can't read what people write. members: to know who joins (Server Members Intent in the Developer Portal).
        super().__init__(intents=discord.Intents(guilds=True, members=members), allowed_mentions=NOBODY,
                         chunk_guilds_at_startup=False, member_cache_flags=discord.MemberCacheFlags.none())
        self.joined = []  # when the last ones came in
        self.guild_id, self.feed, self.state = guild_id, feed_, feed_.state
        self.tree = app_commands.CommandTree(self)
        self.counts = (0, 0, 0)
        self.release_at = 0.0
        add_commands(self)

    async def setup_hook(self):
        guild = discord.Object(self.guild_id)
        self.tree.copy_global_to(guild=guild)
        try:
            await self.tree.sync(guild=guild)
        except discord.Forbidden:  # added without applications.commands: everything else works
            log.error("No commands: add the bot again with the applications.commands scope")
        self.feed.start()
        self.state.save()
        self.tick.start()

    def on(self, feature):
        return feature not in self.state.data["off"]

    def channel(self, feature):
        guild = self.get_guild(self.guild_id)
        name = WHERE[feature]
        return next((c for c in guild.text_channels if c.name.split("・")[-1] == name), None) if guild else None

    def find(self, name):
        """A channel of any kind, by name: to link it. Nothing if it isn't there."""
        guild = self.get_guild(self.guild_id)
        return next((c.mention for c in guild.channels if c.name.split("・")[-1] == name), None) if guild else None

    async def on_member_join(self, member):
        channel = self.channel("welcome")
        if member.guild.id != self.guild_id or member.bot or not channel or not self.on("welcome"):
            return
        t = time.time()
        self.joined = [x for x in self.joined if t - x < 60]
        if len(self.joined) >= 8:  # a raid: no wall of pictures
            return
        self.joined.append(t)
        try:
            avatar = await member.display_avatar.replace(size=256, format="png").read()
        except discord.DiscordException:
            avatar = None
        picture = await asyncio.to_thread(welcome.card, avatar, member.guild.member_count or 1)
        places = [("📥", "Get the mod", "download"), ("🔑", "Find people to build with", "find-a-room"), ("💬", "Say hi", "chat")]
        text = "\n".join(f"{icon} {what}: {self.find(name)}" for icon, what, name in places if self.find(name))
        e = discord.Embed(description=text, color=feed.VIOLET)
        e.set_image(url="attachment://welcome.png")
        try:
            await channel.send(content=random.choice(feed.WELCOMES).format(who=member.mention), embed=e, file=discord.File(io.BytesIO(picture), "welcome.png"),
                               allowed_mentions=discord.AllowedMentions(everyone=False, roles=False, users=[member]))
        except discord.HTTPException:
            log.exception("welcome failed")

    def role(self, name):
        guild = self.get_guild(self.guild_id)
        return next((r for r in guild.roles if r.name.split(" ")[-1] == name), None) if guild else None

    async def say(self, feature, m, ping=None):
        channel = self.channel(feature)
        if not channel or not self.on(feature):
            return None
        e, files = build(m)
        role = self.role(ping) if ping else None
        return await channel.send(content=role.mention if role else None, embed=e, files=files,
                                  allowed_mentions=discord.AllowedMentions(roles=[role]) if role else NOBODY)

    @tasks.loop(seconds=30)
    async def tick(self):
        for part in (self.posts, self.staff, self.open_rooms, self.releases, self.planned):
            try:  # one that fails doesn't stop the others
                await part()
            except Exception:
                log.exception("%s failed", part.__name__)
        self.state.save()

    @tick.before_loop
    async def before(self):
        await self.wait_until_ready()

    async def posts(self):
        told = self.state.data["told"]
        for kind in ("showcase", "recruit", "forum"):
            for i, m in await asyncio.to_thread(self.feed.new, kind):
                sent = await self.say(kind, m)
                if sent:
                    told[f"{kind}:{i}"] = {"c": sent.channel.id, "m": sent.id, "at": int(time.time())}
                self.state.save()
        for key in await asyncio.to_thread(self.feed.gone):
            t = told[key]
            try:
                await self.get_partial_messageable(t["c"]).get_partial_message(t["m"]).delete()
            except discord.NotFound:
                pass
            del told[key]

    async def staff(self):
        for m in await asyncio.to_thread(self.feed.staff):
            await self.say("staff", m)

    async def open_rooms(self):
        self.counts = await asyncio.to_thread(feed.online, **RELAY)
        n = self.counts[2]
        await self.change_presence(activity=discord.CustomActivity(f"{n} with NexLevel open" if n else "Building together"))
        channel = self.channel("rooms")
        if not channel or not self.on("rooms"):
            return
        m = feed.board(await asyncio.to_thread(feed.rooms, **RELAY), self.counts)
        if m == getattr(self, "last_board", None):
            return
        e, _ = build(m)
        old = self.state.data["board"]
        try:
            if not old or old["c"] != channel.id:
                raise LookupError
            await channel.get_partial_message(old["m"]).edit(embed=e)
        except (LookupError, discord.NotFound):
            sent = await channel.send(embed=e)
            self.state.data["board"] = {"c": channel.id, "m": sent.id}
            try:
                await sent.pin()
            except discord.HTTPException:
                pass
        self.last_board = m

    async def releases(self):
        if time.time() < self.release_at:
            return
        self.release_at = time.time() + 600
        r = await asyncio.to_thread(feed.latest_release)
        before, self.state.data["release"] = self.state.data["release"], r["tag"]
        if before and before != r["tag"]:
            await self.say("releases", feed.say_release(r), ping="Updates")

    async def planned(self):
        what = self.feed.due(datetime.datetime.now(ROME))
        if what == "top":
            m = await asyncio.to_thread(self.feed.top)
            if m:
                await self.say("top", m)
        elif what == "question" and self.on("questions"):
            await self.say("questions", self.feed.question())
        elif what == "challenge" and self.on("challenges"):
            levels = self.channel("showcase")
            await self.say("challenges", self.feed.challenge(levels.mention if levels else "the levels channel"), ping="Events")


def add_commands(bot):
    tree = bot.tree

    async def answer(i, m, private=False):
        e, files = build(m)
        await i.followup.send(embed=e, files=files, ephemeral=private)

    def command(name, text):
        return tree.command(name=name, description=text)

    @command("online", "How many people are using NexLevel now")
    async def online(i: discord.Interaction):
        rooms, players, games = bot.counts
        await i.response.send_message(f"**{games}** with NexLevel open, **{players}** in **{rooms}** room{'' if rooms == 1 else 's'}.")

    @command("rooms", "The rooms open now")
    async def rooms(i: discord.Interaction):
        await i.response.defer()
        try:
            await answer(i, feed.board(await asyncio.to_thread(feed.rooms, **RELAY), bot.counts))
        except OSError:
            await i.followup.send("I can't reach the room list right now. Try again in a minute.")

    @command("top", "The most liked levels of the week")
    async def top(i: discord.Interaction):
        await i.response.defer()
        m = await asyncio.to_thread(bot.feed.top)
        if m:
            await answer(i, m)
        else:
            await i.followup.send("No new levels in the Showcase this week. Post yours from NexLevel!")

    @command("player", "A player's NexLevel profile")
    @app_commands.describe(name="Their Geometry Dash name")
    async def player(i: discord.Interaction, name: str):
        await i.response.defer()
        m = await asyncio.to_thread(bot.feed.player, name)
        if m:
            await answer(i, m)
        else:
            await i.followup.send("I can't find a NexLevel profile with that name.")

    @command("download", "How to get NexLevel")
    async def download(i: discord.Interaction):
        await i.response.send_message(f"1. Install Geode v6 for Geometry Dash 2.2091: <https://geode-sdk.org/install>\n2. Download NexLevel: <{feed.RELEASES}/latest>\n"
                                      "3. Move the file into `Geometry Dash\\geode\\mods` and restart the game.")

    @command("bot", "Turn on or off what the bot does (staff)")
    @app_commands.default_permissions(manage_guild=True)
    @app_commands.describe(what="What to change. Leave it empty to see everything.")
    @app_commands.choices(what=[app_commands.Choice(name=v, value=k) for k, v in FEATURES.items()])
    async def settings(i: discord.Interaction, what: app_commands.Choice[str] | None = None):
        if not i.permissions.manage_guild:  # also checked here: the command's permissions can be changed in Discord
            await i.response.send_message("Only who manages the server can do this.", ephemeral=True)
            return
        off = bot.state.data["off"]
        if what:
            off.remove(what.value) if what.value in off else off.append(what.value)
            bot.state.save()
        lines = []
        for k, v in FEATURES.items():
            c = bot.channel(k)
            lines.append(f"{'🟢' if bot.on(k) else '⚫'} {v}: {c.mention if c else f'no channel called {WHERE[k]}'}")
        await i.response.send_message("\n".join(lines), ephemeral=True)


def main():
    discord.utils.setup_logging(level=logging.INFO)
    state = feed.State(os.environ.get("NEXLEVEL_BOT_STATE", "bot-state.json"))
    about = int(os.environ["DISCORD_GUILD"]), feed.Feed(os.environ.get("NEXLEVEL_DB", "community.db"), state)
    try:
        Bot(*about).run(os.environ["DISCORD_TOKEN"], log_handler=None)
    except discord.PrivilegedIntentsRequired:  # everything else works without it
        log.error("NO WELCOMES: turn on Server Members Intent (Developer Portal > the app > Bot), then restart the bot")
        Bot(*about, members=False).run(os.environ["DISCORD_TOKEN"], log_handler=None)


if __name__ == "__main__":
    main()
