#!/usr/bin/env bash
# Installs (or updates) the NexLevel community server on Ubuntu, next to the relay.
# Run on the server from the unpacked folder: bash ~/nexlevel-community/install.sh community.forg3studios.online
set -euo pipefail
DOMAIN="${1:-community.forg3studios.online}"
HERE="$(cd "$(dirname "$0")" && pwd)"

echo "== Packages (python3, Caddy for HTTPS)"
sudo apt-get update -y
sudo apt-get install -y python3 sqlite3 debian-keyring debian-archive-keyring apt-transport-https curl gpg
if ! command -v caddy >/dev/null 2>&1; then
    curl -1sLf 'https://dl.cloudsmith.io/public/caddy/stable/gpg.key' | sudo gpg --dearmor --yes -o /usr/share/keyrings/caddy-stable-archive-keyring.gpg
    curl -1sLf 'https://dl.cloudsmith.io/public/caddy/stable/debian.deb.txt' | sudo tee /etc/apt/sources.list.d/caddy-stable.list >/dev/null
    sudo apt-get update -y
    sudo apt-get install -y caddy
fi
python3 -c 'import sys; assert sys.version_info >= (3, 10), "python 3.10+ needed"'

echo "== Files"
id nexlevel >/dev/null 2>&1 || sudo useradd --system --no-create-home --shell /usr/sbin/nologin nexlevel
sudo mkdir -p /opt/nexlevel/community /var/lib/nexlevel /etc/nexlevel
sudo cp "$HERE/server.py" /opt/nexlevel/community/server.py
[ -f /etc/nexlevel/words.txt ] || sudo touch /etc/nexlevel/words.txt
sudo chown -R nexlevel:nexlevel /var/lib/nexlevel
sudo chmod 750 /var/lib/nexlevel
sudo cp "$HERE/nexlevel-community.service" /etc/systemd/system/nexlevel-community.service

echo "== Service"
sudo systemctl daemon-reload
sudo systemctl enable nexlevel-community
sudo systemctl restart nexlevel-community

echo "== HTTPS for $DOMAIN"
sudo tee /etc/caddy/Caddyfile >/dev/null <<EOF
$DOMAIN {
    reverse_proxy 127.0.0.1:8090
    request_body {
        max_size 16KB
    }
}
EOF
sudo systemctl enable caddy
sudo systemctl reload caddy || sudo systemctl restart caddy

if command -v ufw >/dev/null 2>&1 && sudo ufw status | grep -q "Status: active"; then
    sudo ufw allow 80/tcp
    sudo ufw allow 443/tcp
fi

sleep 2
if curl -fsS http://127.0.0.1:8090/v1/health >/dev/null; then
    echo "Community server running. Check https://$DOMAIN/v1/health in a browser (the certificate can take a minute)."
else
    echo "The server did not start - see: sudo journalctl -u nexlevel-community -n 50"
    exit 1
fi
