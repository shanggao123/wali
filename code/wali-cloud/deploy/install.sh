#!/bin/sh
# Fresh release and venv, with service rollback if health verification fails.
set -eu
umask 077
test "$(id -u)" = 0 || { echo 'Run with sudo.' >&2; exit 1; }
stage=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
stamp=$(date -u +%Y%m%d_%H%M%S)
backup=/opt/backups/wali-cloud/predeploy_$stamp
release=/opt/wali-cloud/releases/$stamp
override=/etc/systemd/system/wali-cloud.service.d/20-release.conf
mkdir -p "$backup" "$release/app" /etc/systemd/system/wali-cloud.service.d
cp /etc/systemd/system/wali-cloud.service "$backup/wali-cloud.service"
cp -a /opt/wali-cloud/app "$backup/legacy-app"
if [ -f /opt/wali-cloud/data/xiaozhi-mcp.json ]; then
    cp -a /opt/wali-cloud/data/xiaozhi-mcp.json "$backup/xiaozhi-mcp.json"
fi
if [ -f "$override" ]; then cp "$override" "$backup/release-override.conf"; fi
python3 - "$backup" <<'PY'
import sqlite3,sys
with sqlite3.connect('/opt/wali-cloud/data/wali.db') as source, sqlite3.connect(sys.argv[1]+'/wali.db') as target:
    source.backup(target)
PY
cp "$stage/app/"*.py "$stage/app/"*.html "$release/app/"
cp "$stage/requirements.txt" "$release/requirements.txt"
if [ -f "$stage/requirements.lock" ]; then cp "$stage/requirements.lock" "$release/requirements.lock"; fi
python3 -m venv "$release/venv"
if [ -f "$stage/requirements.lock" ] && [ -d "$stage/wheels" ]; then
    "$release/venv/bin/pip" install --no-index --find-links "$stage/wheels" -r "$stage/requirements.lock"
else
    "$release/venv/bin/pip" install -i https://pypi.org/simple/ -r "$stage/requirements.txt"
fi
WALI_COOKIE_SECURE=0 "$release/venv/bin/python" -m unittest discover -s "$stage/tests" -p test_cloud.py -v
WALI_COOKIE_SECURE=0 "$release/venv/bin/python" -m unittest discover -s "$stage/tests" -p test_platform.py -v
WALI_COOKIE_SECURE=0 "$release/venv/bin/python" -m unittest discover -s "$stage/tests" -p test_mcp.py -v
switched=0
rollback() {
    if [ "$switched" = 1 ]; then
        if [ -f "$backup/release-override.conf" ]; then
            cp "$backup/release-override.conf" "$override"
        else
            rm -f -- "$override"
        fi
        systemctl daemon-reload
        systemctl restart wali-cloud
        echo "Service reverted. Backup retained: $backup" >&2
    fi
}
trap rollback EXIT HUP INT TERM
cat > "$override" <<EOF
[Service]
WorkingDirectory=$release/app
ExecStart=
ExecStart=$release/venv/bin/uvicorn main:app --host 127.0.0.1 --port 8000 --proxy-headers --forwarded-allow-ips=127.0.0.1
EOF
switched=1
systemctl daemon-reload
systemctl restart wali-cloud
attempt=0
until curl --fail --silent http://127.0.0.1:8000/health >/dev/null; do
    attempt=$((attempt+1))
    test "$attempt" -lt 10 || exit 1
    sleep 1
done
cd "$release/app"
"$release/venv/bin/python" - <<'PY'
import secrets,os
from pathlib import Path
from main import db,password_hash
with db() as c:
    existing=c.execute('SELECT username FROM admin LIMIT 1').fetchone()
    if not existing or os.environ.get('WALI_ROTATE_ADMIN')=='1':
        password=secrets.token_urlsafe(24)
        username=existing['username'] if existing else 'waliadmin'
        target=Path('/opt/wali-cloud/admin-initial-password.txt')
        fd=os.open(target,os.O_WRONLY|os.O_CREAT|os.O_TRUNC|os.O_NOFOLLOW,0o600)
        os.fchmod(fd,0o600)
        with os.fdopen(fd,'w') as out: out.write(password+'\n')
        c.execute('INSERT OR REPLACE INTO admin VALUES(?,?)',(username,password_hash(password)))
        c.execute('DELETE FROM sessions')
        print('Administrator password initialized/rotated; stored in root-only password file.')
PY
cp "$stage/deploy/backup.py" /usr/local/bin/backup-wali-cloud.py
chmod 700 /usr/local/bin/backup-wali-cloud.py
python3 /usr/local/bin/backup-wali-cloud.py
(crontab -l 2>/dev/null | sed '\|/usr/local/bin/backup-wali-cloud.py|d'; echo '30 3 * * * /usr/bin/python3 /usr/local/bin/backup-wali-cloud.py >> /var/log/wali-cloud-backup.log 2>&1') | crontab -
switched=0
trap - EXIT HUP INT TERM
echo "Deployment ready. Release: $release; Backup: $backup"
