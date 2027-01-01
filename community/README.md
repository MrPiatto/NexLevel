# NexLevel community server

Profiles, Recruit, Showcase, Forum, notifications and reports for the NexLevel menu.
Python 3.10+ standard library only, one SQLite file. Runs next to the relay.

## Accounts

Players log in with their Geometry Dash account. The mod gets a token from Argon
(`argon.globed.dev`, the account check Globed uses); this server checks it once with
Argon's strong check (account, user id and username must match) and hands out its own
session token (30 days). Accounts in `NEXLEVEL_ADMINS` are admins and get the developer
star (`"badges": ["dev"]`).

## API (JSON)

| Method | Path | Login | What |
|---|---|---|---|
| POST | /v1/auth | - | `{account_id, user_id, username, argon_token}` -> `{session, profile}` |
| GET / PUT | /v1/me | yes | own profile / update about, looking_for, skills (0-5), frame (free ones), notify |
| GET | /v1/profile/{account} | - | public profile |
| GET / POST | /v1/recruit | POST | open requests (`?role=decorator\|layout\|playtester`), new request |
| POST | /v1/recruit/{id}/apply, /close | yes | apply / close own |
| GET | /v1/recruit/{id}/applications | author | who applied |
| GET / POST | /v1/showcase | POST | `?sort=top`, `?filter=nexlevel` / add work |
| POST / DELETE | /v1/showcase/{id}/like | yes | like / unlike |
| GET / POST | /v1/forum | POST | `?category=`, `?q=` / new post |
| GET | /v1/forum/{id} | - | post + replies |
| POST | /v1/forum/{id}/reply | yes | reply |
| GET | /v1/site | - | what the website shows (`{"open": false}` while it is off) |
| GET, PUT | /v1/admin/site | owner | website: `open`, `title`, `line`, `banner`, `video` (YouTube), `online`, `levels` |
| POST | /v1/report | yes | `{kind: post\|recruit\|showcase\|profile, target, reason}` |
| GET | /v1/notifications, POST /v1/notifications/read | yes | |
| GET, POST | /v1/admin/staff; DELETE /v1/admin/staff/{id} | staff (changes: owner) | staff list, roles (`helper`, `moderator`, `admin`) and `perms` |
| GET, POST | /v1/admin/user/{id} | staff | one player; `action`: warn, mute, unmute, note, clear_bio, hide_posts, logout |
| GET | /v1/admin/content?kind=, /v1/admin/log | staff | newest content (hidden too), what the staff did |
| POST | /v1/attachment | session | picture for a chat or the forum (`png`, `for`: dm, team, forum); send its `id` as `image_id` |
| GET | /v1/admin/images; POST /v1/admin/image | staff (pictures) | pictures waiting; `id`, `action`: approve, reject |
| GET | /v1/rules; POST /v1/me/rules | | community rules; accept them (`version`) |
| GET, POST | /v1/teams; GET, PUT /v1/teams/{id} | session | teams (group chat) |
| POST | /v1/teams/{id}/invite, /join, /room; DELETE /members/{id} | session | members, invite the team to a room |
| GET, POST | /v1/teams/{id}/messages | members | the team's chat |
| GET /v1/admin/reports, POST /v1/admin/hide, /pin, /ban | | admin | moderation |
| GET | /v1/notice | | system notice shown to everyone (e.g. server restart) |
| POST, DELETE | /v1/admin/notice | admin | set (`text`, `minutes`) / clear the notice |
| POST | /v1/me/activity | yes | profile stats: `room_hosted`, `collab`, `objects` (+`count`) |

Safety built in: rate limits per account, word filter (`NEXLEVEL_WORDS` file, one word
per line, also catches l33t spelling and spaces), length limits, requests close after
14 days, banned accounts lose their sessions and their posts are hidden. No IPs or
tokens are logged; session tokens are stored hashed.

## Run

```
NEXLEVEL_DB=/var/lib/nexlevel/community.db NEXLEVEL_ADMINS=<your GD account id> \
NEXLEVEL_WORDS=/etc/nexlevel/words.txt python3 server.py --host 127.0.0.1 --port 8090
```

It listens on localhost only, with Caddy in front for HTTPS at
`community.forg3studios.online` (DNS A record `community` -> the relay's IP):

```
community.forg3studios.online {
    reverse_proxy 127.0.0.1:8090
}
```

systemd: see `nexlevel-community.service`. `install.sh <domain>` sets up all of it on Ubuntu
(python3, Caddy, the service user, the service).

## Website

`site/` is the website (plain files, no build step). Caddy serves it at `nexlevel.forg3studios.online`
and passes only `GET /v1/site` and `GET /v1/image/{id}` to this server. The owner turns it on and
changes it in the game: Staff panel > Website. Room links look like `/join#CODE`: what comes after
`#` stays in the browser, so room codes never reach the server.

## Tests

```
python3 -m unittest test_server -v
```

## Discord bot

`bot/` is the NexLevel bot (`feed.py`: what it says; `bot.py`: Discord). It runs as `nexlevel-discord.service`,
opens the community database read only, and posts new Showcase, Recruit and Forum posts, new versions, the open
rooms and, for the staff, that there are reports or pictures to check (never what was written). Posts hidden by
the staff are deleted from Discord too. Only posts by players who accepted rules version 2 or later are used.
In Discord, `/bot` turns each thing on or off. The token is in `/etc/nexlevel/discord.env` (root only).

    cd bot; python3 -m unittest test_bot
