<div align="center">

<img src=".github/media/icon.png" width="140" alt="NexLevel logo">

# NexLevel

### Create Together. Build Beyond.

**Real-time collaborative level editing for Geometry Dash.**
Build the same level with your friends, at the same time, from anywhere.

![Version](https://img.shields.io/github/v/release/MrPiatto/NexLevel?color=ff5078&label=version)
![Geometry Dash 2.2091](https://img.shields.io/badge/Geometry%20Dash-2.2091-6c5ce7)
![Geode v6](https://img.shields.io/badge/Geode-v6-14c8b4)
![Windows](https://img.shields.io/badge/platform-Windows-0078d4)

by **Forg3 Studios**

</div>

<img src=".github/media/preview.gif" width="300" alt="NexLevel v1.0.8: object locks">

> **Status:** see the [latest release](../../releases/latest). If something doesn't work, please [open an issue](../../issues).

---

## 🆕 New in v2.4

- **🎬 Timelapse video:** when a room closes, get a video of your level building itself, ready for TikTok and Shorts (Windows).
- **▶️ Play the level while you're in a room**, and go back to the editor. Nothing is saved.
- **🤝 Recruit makes teams:** chat with who applies, accept them, and the level gets its own team with a chat.
- **🔗 Room links:** send a link instead of a code.
- **🪙 Coins and a shop** with 50 frames for your picture. You only earn them, they are never for sale.
- **🎁 Bring a friend** with your code, and **Build Party**: an hour when everyone builds on the same theme.
- **📍 Zones and notes** on the level, and a **to do list** for teams.
- **🛠️ Installer for Windows:** `NexLevel-Installer.exe`, in the [latest release](../../releases/latest).

## New in v2.1 - Community Update

- **🤝 Recruit:** find decorators, layout builders and playtesters for your level, or apply to someone else's.
- **💬 Forum:** help, feedback, showoff and off-topic.
- **🏆 Showcase:** post your levels and like the others'.
- **👥 Friends:** find people, bring your GD friends, chat in private, make teams and invite them to your room without a code.
- **🪪 Profiles** linked to your GD account (automatic login with Argon, no password), with skills, "looking for" and stats.
- **🖼️ Real level pictures**, taken in the editor.
- **🔔 Notifications** for matching requests, replies, applications and server notices.

## New in v1.0.8 (GD 2.2091)

- **🖱️ Live mouse pointers:** see where everyone's mouse is, with their name.
- **✏️ "Editing" outlines:** the objects someone has selected are outlined in their colour.
- **🔒 Object locks:** select objects and tap **Lock**: only you (and the host) can change them.
- **👑 Co-hosts:** they can turn editing off for players, kick and ban.
- **👀 Spectators:** watch a room without editing, without taking a player slot.
- **🏷️ Room names** in the room list, and a **session timelapse** in the History tab.
- Chat with accents, other alphabets and emoji.

> NexLevel supports **Geometry Dash 2.2091** (Geode v6). GD 2.2081 is no longer supported (its last version is v1.0.9).

## ✨ What it does

Open a level in the editor, press **Host room**, send your friends a short code. They join and you're
all building together: every block, colour, trigger and setting shows up for everyone, live.

No IP addresses, no port forwarding, no router settings. It works on home Wi-Fi, school networks
and mobile data.

## 🎮 Features

- **🧱 A shared editor.** Objects, triggers, groups, colours, background, ground, song and start options
  all sync live. Undo, copy-paste and select-all work too.
- **🎨 See each other.** Every player gets their own colour, and a frame with their name shows where they
  are working.
- **▶️ Watch playtests live.** When someone playtests, everyone else sees their icon play through
  the level in the editor (cube, ship, ball, wave and the rest), leaving a trail in their colour.
- **🔑 Rooms with short codes.** Up to 16 players. Public, private (players ask to join) or hidden rooms.
  Players reconnect on their own if the connection drops, and very large levels load in seconds.
- **🛡️ Host tools.** Kick, ban (bans are kept for all your rooms), view-only players, undo a player's
  work, lock the level settings, max players. Everyone gets a warning when someone deletes or copies
  100+ objects at once.
- **💬 Room chat.** Press **T** in the editor. @mentions, /mute, notifications in the corner.
- **🕘 History.** Who placed, deleted and edited what, plus restore points every 5 minutes for the host.
- **💾 Your work is never lost.** Autosave every 90 seconds while the room changes, even while the host
  is in the menus. Every player keeps a backup copy, and the host can run the room on a safe copy of
  their level.
- **🌍 Works on any network.** The fastest relay is picked automatically. Direct connections (UPnP) and
  local network are used when they're possible.
- **🔒 End-to-end encrypted.** Relays only ever see encrypted data.
- **🎬 Creators.** A column in the NexLevel menu with the TikTokers who make videos about NexLevel
  (listed in [`creators.json`](creators.json)).
- **📶 Connection info.** The NexLevel menu shows each player's ping, a live ping chart, the
  connection quality (Demon → Bad) and a link to each player's GD profile.

## 📥 Install

**Windows:** open `NexLevel-Installer.exe` from the [latest release](../../releases/latest). It finds the game, checks
Geode and puts NexLevel in it. It isn't signed yet, so Windows may ask: its code is in [`installer/`](installer).

**By hand:**

1. Update Geometry Dash to 2.2091 and install [Geode](https://geode-sdk.org) v6.
2. Download NexLevel from [Releases](../../releases) and put it in `Geometry Dash/geode/mods`:
   `forg3studios.nexlevel-2.2091.geode`
3. Restart the game.

> Everyone in a room needs the same Geometry Dash version and the same NexLevel version.

## 🚀 How to use

**Host a room**
1. Open your level in the editor.
2. Open the **NexLevel** bar at the top of the editor → **Host**.
3. Choose **This level**, or **A copy** to keep your original untouched.
4. Press **Copy** and send the code to your friends.

**Join a room**
- From the **main menu**: tap the **NexLevel logo** (top right), paste the code and press **Join**. The
  room opens in a new level, so your own levels are never touched.
- Or from inside the editor: the **NexLevel** bar → **Join** → paste the code.

## ❓ FAQ

**Do I need to open ports or share my IP?**
No. Codes are all you need, and the IP is never shown unless you choose to see it.

**What happens if the host leaves the editor?**
The room stays open and players keep building. A badge on every screen reminds the host that the room
is still open.

**What happens if the host closes the game?**
GD asks first. If the host confirms, the room is saved and closed for everyone. Players keep their
backup copy.

**Does it work on mobile data or behind a school/university network?**
Yes. In those cases the connection goes through a relay.

**Which version do I need?**
Geometry Dash 2.2091 with Geode v6, and `forg3studios.nexlevel-2.2091.geode`. GD 2.2081 is no longer
supported (its last version is v1.0.9).

**Is it on the Geode mod list?**
No, NexLevel is only on GitHub: get it from [Releases](../../releases). Once installed, it tells you
when an update is out and installs it with one click.

**Do I need an account for the community?**
No. NexLevel uses the GD account you're logged in with, checked by [Argon](https://github.com/GlobedGD/argon).
Without a GD account you can read Recruit, Forum and Showcase, but not post.

**Mac, Android, iOS?**
Not yet. NexLevel is Windows only for now.

## 🛠️ Building from source

With the [Geode CLI](https://docs.geode-sdk.org/getting-started/geode-cli) and the Geode SDK of the target:

```powershell
cmake -S core -B build/core; cmake --build build/core; ctest --test-dir build/core   # core tests
geode build -p compat/gd2209-geode6    # GD 2.2091 (Geode SDK v6.1.0)
```

### How it fits together

The host runs the session server inside the game, and players join with a room code. Every change is
sequenced by the host, so all players end up with exactly the same level. When a direct connection
isn't possible, traffic goes through a relay that only sees encrypted data.

| Path | Contents |
| --- | --- |
| `core/` | Game-independent C++20 core: protocol, sync, sessions, encryption, relay. Fully unit-tested. |
| `compat/gd2208-geode5/` | The Geode mod's sources: editor hooks, UI, settings (built by `compat/gd2209-geode6`). |
| `compat/gd2209-geode6/` | The build for GD 2.2091 (Geode v6). |
| `installer/` | The Windows installer (Win32, one file). |
| `shared-geode/` | Geode code shared between game versions. |

## 💬 Feedback

Found a bug or have an idea? Open an [issue](../../issues), and include your Geode log
(`geode/logs`) if something broke.

## 📄 License

© 2026 Forg3 Studios. All rights reserved. NexLevel is **source-available, not open source**:
the code is public so anyone can check it is safe (read it, build it locally to verify), but it
may not be copied, modified, redistributed or reused. Get NexLevel only from the official
[Releases](../../releases). "NexLevel", "Forg3 Studios" and the NexLevel logo belong to
Forg3 Studios. Code contributions are not accepted; bug reports and ideas are welcome as issues.
See [`LICENSE`](LICENSE).

Some icons and symbols of the frames come from [Phosphor Icons](https://phosphoricons.com) (MIT, © Phosphor Icons).

<div align="center">

Made with 💚 by **Forg3 Studios**

</div>
