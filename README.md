<p align="center">
  <img src=".github/media/banner.gif" width="100%" alt="NexLevel: three players build the same Geometry Dash level at the same time">
</p>

<p align="center">
  <a href="https://github.com/MrPiatto/NexLevel/releases/latest/download/NexLevel-Installer.exe"><img src=".github/media/btn_download.png" height="52" alt="Download for Windows"></a>
  <a href="https://discord.gg/64BHj2SzNT"><img src=".github/media/btn_discord.png" height="52" alt="Join our Discord"></a>
  <a href="https://nexlevel.forg3studios.online"><img src=".github/media/btn_website.png" height="52" alt="Open the website"></a>
</p>

# NexLevel: build Geometry Dash levels together

A free Geometry Dash mod for real-time collabs. Open your level, send your friends a room code, and every block, colour and
trigger shows up for everyone, live. Up to 16 players, no port forwarding, no IP addresses.

![Version](https://img.shields.io/github/v/release/MrPiatto/NexLevel?color=d020ff&label=version)
![Downloads](https://img.shields.io/github/downloads/MrPiatto/NexLevel/total?color=4b14c9)
![Geometry Dash 2.2091](https://img.shields.io/badge/Geometry%20Dash-2.2091-4b14c9)
![Geode v6](https://img.shields.io/badge/Geode-v6-4b14c9)
![Windows](https://img.shields.io/badge/platform-Windows-4b14c9)

<table>
  <tr>
    <td width="50%" valign="top">
      <img src=".github/media/code.png" alt="A room code"><br>
      <b>One code and you're in</b><br>
      Send a code or a link. Rooms can be public, private or hidden.
    </td>
    <td width="50%" valign="top">
      <img src=".github/media/video.png" alt="A level that builds itself in a vertical video"><br>
      <b>Get a video of your level being built</b><br>
      When the room closes, export the timelapse for TikTok, Shorts or YouTube.
    </td>
  </tr>
  <tr>
    <td valign="top">
      <img src=".github/media/recruit.png" alt="Requests for a decorator, a layout builder and a verifier"><br>
      <b>Find people to build with</b><br>
      Ask for decorators, layout builders and verifiers, then make a team with its own chat.
    </td>
    <td valign="top">
      <img src=".github/media/zones.png" alt="A zone and a note on a level"><br>
      <b>Share the work</b><br>
      Mark who works where, leave notes on the level and lock what nobody should touch.
    </td>
  </tr>
</table>

## Install

1. Update Geometry Dash to **2.2091** and close it.
2. Download [**NexLevel-Installer.exe**](https://github.com/MrPiatto/NexLevel/releases/latest/download/NexLevel-Installer.exe) and open it. It finds the game, checks Geode and adds NexLevel.
3. Open the game and press the NexLevel logo, at the top right of the main menu.

The installer isn't signed yet, so Windows may show a warning: press **More info**, then **Run anyway**. Its code is in [`installer/`](installer).

<details>
<summary><b>Install it by hand</b></summary>

1. Install [Geode](https://geode-sdk.org/install) v6.
2. Download `forg3studios.nexlevel-2.2091.geode` from the [latest release](https://github.com/MrPiatto/NexLevel/releases/latest).
3. Move it into `Geometry Dash/geode/mods` and restart the game.

</details>

## Your first room

**To host:** open your level in the editor, open the **NexLevel** bar at the top, press **Host** and send the code to your friends.

**To join:** press the NexLevel logo in the main menu, paste the code and press **Join**. The room opens in a new level, so yours are never touched.

Everyone in a room needs the same Geometry Dash version, and should have the newest NexLevel.

## What you can do

| You want to | NexLevel gives you |
| --- | --- |
| **Build** | Objects, triggers, groups, colours, song and settings are shared live. Undo, copy and paste work too. |
| **See the others** | Everyone has a colour, a mouse pointer with their name, and outlines on what they're editing. |
| **Test** | Play the level while the others keep building, or watch someone's run from the editor. |
| **Stay in control** | Kick, ban, co-hosts, spectators, object locks, and undo for everything one player did. |
| **Keep your work** | An autosave every 90 seconds, restore points every 5 minutes, and a backup copy for every player. |
| **Talk** | Chat in rooms, in teams and with friends. |
| **Show it** | Post levels in the Showcase, ask in the Forum, and earn coins for frames. Coins are never for sale. |

See [every change in every version](compat/gd2209-geode6/texts/changelog.md).

## Questions

<details>
<summary><b>Is it safe?</b></summary>

All the code is here, so anyone can check it. Rooms are end-to-end encrypted: the relays in between only see encrypted data.
Download NexLevel only from this page or from our website.

</details>

<details>
<summary><b>Do I need to open ports or share my IP?</b></summary>

No, the code is all you need. It also works on mobile data and on school networks, where the connection goes through a relay.

</details>

<details>
<summary><b>What happens if the host leaves?</b></summary>

If the host only leaves the editor, the room stays open and everyone keeps building. If the host closes the game, the level is
saved, the room closes, and players keep their backup copy.

</details>

<details>
<summary><b>Do I need an account?</b></summary>

Not for rooms. To post in the community, NexLevel uses the Geometry Dash account you're logged in with, checked by
[Argon](https://github.com/GlobedGD/argon). It never asks for your password.

</details>

<details>
<summary><b>Why isn't it in the Geode mod list?</b></summary>

NexLevel is only on GitHub. Once it's installed, it tells you when there is an update and installs it with one click.

</details>

<details>
<summary><b>Mac, Android, iOS?</b></summary>

Not yet. NexLevel is only for Windows for now.

</details>

## Help and ideas

Ask on [Discord](https://discord.gg/64BHj2SzNT), or [open an issue](https://github.com/MrPiatto/NexLevel/issues). If the game crashed,
add the newest files from `geode/logs` and `geode/crashlogs`.

If NexLevel helps you, a star helps other builders find it.

<details>
<summary><b>For developers</b></summary>

The host runs the session server inside the game and puts every change in order, so all players end up with the same level. When a
direct connection isn't possible, traffic goes through a relay that only sees encrypted data.

```powershell
cmake -S core -B build/core; cmake --build build/core; ctest --test-dir build/core   # core tests
geode build -p compat/gd2209-geode6    # the mod, for GD 2.2091 (Geode SDK v6.1.0)
```

| Path | Contents |
| --- | --- |
| `core/` | C++20 core without the game: protocol, sync, sessions, encryption, relay, with its tests |
| `compat/gd2208-geode5/` | Sources of the mod: editor, UI, settings (built by `compat/gd2209-geode6`) |
| `compat/gd2209-geode6/` | The build for GD 2.2091 (Geode v6) |
| `community/` | Community server, website and Discord bot |
| `installer/` | The Windows installer |
| `shared-geode/` | Geode code shared between game versions |

</details>

## License

© 2026 Forg3 Studios. All rights reserved. NexLevel is **source-available, not open source**: you can read the code and build it
to check it, but not copy, change or share it. Code contributions are not accepted. See [`LICENSE`](LICENSE).

NexLevel is a fan-made mod, not connected to RobTop Games or Geode. Some icons come from [Phosphor Icons](https://phosphoricons.com) (MIT, © Phosphor Icons).
