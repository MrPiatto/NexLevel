#!/usr/bin/env bash
# The NexLevel Discord bot, next to the community server. Run on the server from the unpacked folder:
#   bash ~/nexlevel-bot/install.sh <Discord server id> [new-token]
# Asks for the bot token the first time (or with new-token) and keeps it where only root can read it.
set -euo pipefail
GUILD="${1:?the Discord server id}"
[[ "$GUILD" =~ ^[0-9]{15,22}$ ]] || { echo "The server id is only numbers"; exit 1; }
HERE="$(cd "$(dirname "$0")" && pwd)"
id nexlevel >/dev/null 2>&1 || { echo "Install the community server first (community-upload)"; exit 1; }

if [ "${2:-}" = "new-token" ] || ! sudo test -s /etc/nexlevel/discord.env; then
    read -rsp "Paste the bot token (it stays hidden) and press Enter: " TOKEN; echo
    [[ "$TOKEN" =~ ^[A-Za-z0-9_.-]{50,120}$ ]] || { echo "That doesn't look like a bot token. Nothing was changed."; exit 1; }
    sudo install -d -m 755 /etc/nexlevel
    printf 'DISCORD_TOKEN=%s\n' "$TOKEN" | sudo install -m 600 -o root -g root /dev/stdin /etc/nexlevel/discord.env
    unset TOKEN
fi

echo "== Bot files"
python3 -c 'import venv, ensurepip' 2>/dev/null || { sudo apt-get update -qq; sudo apt-get install -y -qq python3-venv; }
sudo install -d -m 755 /opt/nexlevel/bot
sudo install -m 644 "$HERE/bot.py" "$HERE/feed.py" "$HERE/welcome.py" "$HERE/welcome.png" "$HERE/welcome.ttf" /opt/nexlevel/bot/
[ -x /opt/nexlevel/bot/venv/bin/python ] || sudo python3 -m venv /opt/nexlevel/bot/venv
sudo /opt/nexlevel/bot/venv/bin/pip install -q --disable-pip-version-check "discord.py==2.7.1" "pillow>=11,<13" tzdata
sudo chmod -R a+rX /opt/nexlevel/bot

echo "== Service"
sed "s/@GUILD@/$GUILD/" "$HERE/nexlevel-discord.service" | sudo tee /etc/systemd/system/nexlevel-discord.service >/dev/null
sudo systemctl daemon-reload
sudo systemctl enable nexlevel-discord >/dev/null 2>&1
sudo systemctl restart nexlevel-discord
sleep 8
if sudo systemctl is-active --quiet nexlevel-discord; then
    echo "The bot is running. It should be online in Discord now."
    sudo journalctl -u nexlevel-discord --since "-20s" --no-pager -o cat | grep "NO WELCOMES" || true
else
    echo "The bot stopped. What it said:"
    sudo journalctl -u nexlevel-discord -n 15 --no-pager
    exit 1
fi
