#!/bin/sh
# Existing HTTPS installation only. Keep administrator credentials and OTA identities.
set -eu
umask 077
test "$(id -u)" = 0 || { echo 'Run with sudo.' >&2; exit 1; }
stage=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
site=/etc/nginx/sites-available/wali-cloud
test -f "$site" || { echo 'Existing Wali Nginx site not found.' >&2; exit 1; }
test -f /etc/letsencrypt/live/api.hdlbot.cn/fullchain.pem
# Preflight before touching production. install.sh repeats the acceptance suite in the new venv.
sh "$stage/deploy/verify-stage.sh"
WALI_ROTATE_ADMIN=0 sh "$stage/deploy/install.sh"
backup=/opt/backups/wali-cloud/nginx_platform_$(date -u +%Y%m%d_%H%M%S)
cp -a "$site" "$backup"
python3 - "$site" <<'PY'
from pathlib import Path
import sys
site = Path(sys.argv[1])
text = site.read_text()
anchor = '        proxy_set_header X-Forwarded-Proto $scheme;'
if 'proxy_set_header Upgrade $http_upgrade;' not in text:
    if text.count(anchor) != 1:
        raise SystemExit('Nginx configuration differs from the expected Wali site; review required.')
    text = text.replace(anchor, anchor + '\n        proxy_set_header Upgrade $http_upgrade;\n        proxy_set_header Connection "upgrade";\n        proxy_buffering off;')
    site.write_text(text)
PY
if ! nginx -t || ! systemctl reload nginx; then
    cp -a "$backup" "$site"
    nginx -t && systemctl reload nginx
    echo 'Nginx restored from backup; application release remains installed.' >&2
    exit 1
fi
curl --fail --silent --show-error --max-time 15 https://api.hdlbot.cn/admin/platform/ >/dev/null
echo WALI_PLATFORM_DEPLOYED_0_4_0
