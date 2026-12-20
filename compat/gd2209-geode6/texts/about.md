# NexLevel

**Create Together. Build Beyond.** by Forg3 Studios

Build Geometry Dash levels with your friends in real time, in the same editor.

## How to play
- **Host:** open a level in the editor, open the **NexLevel** bar at the top of the editor > **Host** (this level or a safe copy). Copy the code and send it to your friends.
- **Join:** tap the **NexLevel logo** at the top right of the main menu, paste the code and press **Join**. The room opens in a new level, your own levels are never touched.

No IP addresses, no router settings.

## What is shared
- **Every object:** placing, moving, rotating, scaling, colouring and deleting.
- **Level settings:** colour channels, background, ground, fonts, start options, guidelines and the song.
- **Everyone's view:** a thin coloured outline with each player's name shows where they are working.
- **Playtests:** when someone playtests, the others watch their icon play right in the editor, with their name above it and a trail in that player's colour.
- **Mouse pointers and selections:** everyone's mouse pointer and the objects they have selected ("Name editing").
- **Locks:** locked objects can only be changed by whoever locked them and the host.
- **Triggers** and every other object type. Start positions stay personal (each player tests from where they like), unless "Share start positions" is turned on.

## The NexLevel menu
Open it from the **NexLevel** tab at the top of the editor (or press **T** for the chat).
Tabs: **Room** (code, players, objects, uptime), **Players** (ping, profiles, Go to / Follow a player, manage, bans), **Chat** (@mentions, /mute), **History** (who placed, deleted and edited what; restore points for the host), **Network** (connection quality, live ping chart) and **Settings**. A **Bug** button opens a ready-to-fill bug report on GitHub.

## Rooms
- Up to 16 players, plus spectators who only watch. The host can kick or ban players (bans are kept for all rooms), make them view-only, undo all their work, make co-hosts and close the room.
- **Room name** for the room list, and a **timelapse** of the whole session in the History tab.
- **Public, private or hidden:** public rooms are joined from the main-menu list, private ones are listed and players ask the host to join, hidden ones need the code.
- **Warnings for everyone** when someone deletes or copies 100+ objects, tries to save a copy of the level or changes the level settings.
- If the host leaves the editor, the room stays open and everyone keeps building.
- Dropped connections reconnect on their own, without losing work.
- Autosave into the host's level while the room changes. Only the host keeps the level: players can't save someone else's room.

## Community (main menu)
Tap the NexLevel logo in the main menu: **Recruit** (find decorators, layout builders, playtesters), **Forum**, **Showcase** (your levels) and **Profile**. You're logged in automatically with your GD account; without one you can read but not post.

## Privacy and online connections
NexLevel does **not** sell any data and has no analytics.
- **Community server (Forg3 Studios):** to log you in, NexLevel asks Argon (argon.globed.dev, by the Globed team) to confirm your GD account; your GD password is never sent anywhere. The community server then keeps your GD account ID, username, what you write (profile, requests, posts, replies), your likes, the pictures of the levels you post (taken in your editor when you pause; they stay on your PC until you post) and simple stats (rooms hosted, rooms joined, objects placed in rooms). Everything you post is public in the mod. IPs are not logged. Reports and moderation are handled by Forg3 Studios.
- **Who sees what:** the people in your room see your GD username, your GD account ID (for the profile button), where you are looking in the editor, your mouse pointer and selection over the level, your playtest icon and your chat messages. Nothing is shared outside your room.
- **Relay servers:** to work on any network (including mobile data), rooms go through a Forg3 Studios relay server (official list, or your own one set in the settings). The relay only forwards **encrypted** data: it cannot read levels, names or chat. Like any server, it sees your IP address to connect you; IPs are used only in memory for anti-abuse limits and are never logged or stored; the relay log has connection counts only.
- **Direct connections:** without a relay, players connect to the host directly (UPnP or same Wi-Fi), so the host's and players' IPs are visible to each other's computers, as in any online game. Your IP is hidden in the menu until you tap Show.
- **Encryption:** all room traffic is end-to-end encrypted (X25519 + XChaCha20-Poly1305).
- **Discord status:** if the Discord app is running, NexLevel tells it what you're doing (hosting / in a room, player count) so it shows on your profile. Only your local Discord app is contacted. Turn it off in the settings.
- **Room list:** for public and private rooms (the host chooses; hidden rooms are never listed), the room's name (or level name), the host's GD name and the player count are listed on the relay so others can find it. A private room's code is never listed: players who ask to join get in only if the host accepts.
- **Community numbers:** the main-menu NexLevel menu reads public counters (downloads on GitHub / the Geode index, players and rooms on the relays). They are totals only: no names or IPs.
- **Creators list:** the Creators column reads the list of creators from the NexLevel GitHub repository, and their TikTok profile pictures from the same repository (or unavatar.io if one is missing). Like any website, those servers see your IP address; nothing else is sent.
- **Online count:** while the game is open, NexLevel tells the official relay every 2 minutes that the mod is running, using a random number that changes every time you start the game (no name, no account), so the main menu can show how many players are online. Turn it off with the setting "Count me as online".
- **Update check:** at startup NexLevel asks GitHub for the latest official release (can be turned off in the settings). Nothing about you is sent.
- **Local files only:** settings, the ban list, the host's autosaves and restore points are saved on the host's PC.

Everyone in a room needs the same Geometry Dash and NexLevel version.
