<div align="center">

<img src="compat/gd2208-geode5/logo.png" width="140" alt="NexLevel logo">

# NexLevel

### Create Together. Build Beyond.

**Real-time collaborative level editing for Geometry Dash.**
Build the same level with your friends, at the same time, from anywhere.

![Geometry Dash 2.2081](https://img.shields.io/badge/Geometry%20Dash-2.2081-6c5ce7)
![Geode v5](https://img.shields.io/badge/Geode-v5-14c8b4)
![Windows](https://img.shields.io/badge/platform-Windows-0078d4)
![Version](https://img.shields.io/badge/version-1.0.6-ff5078)

by **Forg3 Studios**

</div>

> **Status:** v1.0.8. If something doesn't work, please [open an issue](../../issues).

---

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
- **🔑 Rooms with short codes.** Up to 16 players. The host can kick players or close the room.
  Players reconnect on their own if the connection drops, and very large levels load in seconds.
- **💾 Your work is never lost.** Autosave every 90 seconds while the room changes, even while the host
  is in the menus. Every player keeps a backup copy, and the host can run the room on a safe copy of
  their level.
- **🌍 Works on any network.** The fastest relay is picked automatically. Direct connections (UPnP) and
  local network are used when they're possible.
- **🔒 End-to-end encrypted.** Relays only ever see encrypted data.
- **📶 Connection info.** The NexLevel menu shows each player's ping, a live ping chart, the
  connection quality (Demon → Bad) and a link to each player's GD profile.

## 📥 Install

1. Install [Geode](https://geode-sdk.org) for your Geometry Dash version.
2. Download NexLevel from [Releases](../../releases) and put it in `Geometry Dash/geode/mods`:
   - GD **2.2091** (Geode v6): `forg3studios.nexlevel-2.2091.geode` (all the features)
   - GD **2.2081** (Geode v5): `forg3studios.nexlevel.geode`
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

**Mac, Android, iOS?**
Not yet. v1 is Windows only.

## 🛠️ Building from source

```powershell
tools\test-core.ps1                 # core tests
tools\build.ps1 -Target gd2208      # builds the mod -> build/out/gd2208/forg3studios.nexlevel.geode
```

See [`docs/SETUP.md`](docs/SETUP.md) for the full setup and [`docs/RELAY.md`](docs/RELAY.md) to run your own
relay.

### How it fits together

The host runs the session server inside the game, and players join with a room code. Every change is
sequenced by the host, so all players end up with exactly the same level. When a direct connection
isn't possible, traffic goes through a relay that only sees encrypted data.

| Path | Contents |
| --- | --- |
| `core/` | Game-independent C++20 core: protocol, sync, sessions, encryption, relay. Fully unit-tested. |
| `compat/gd2208-geode5/` | The Geode mod for GD 2.2081: editor hooks, UI, settings. |
| `shared-geode/` | Geode code shared between game versions. |
| `deploy/relay/` | Relay server: systemd service and install script. |
| `tools/` | Build, test and deploy scripts. |
| `docs/` | Setup, architecture, online and relay guides. |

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

<div align="center">

Made with 💚 by **Forg3 Studios**

</div>
