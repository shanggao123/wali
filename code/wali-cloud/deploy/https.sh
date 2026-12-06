#!/bin/sh
set -eu
umask 077
test "$(id -u)" = 0 || { echo 'Run with sudo.' >&2; exit 1; }
stage=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
if ! getent ahostsv4 api.hdlbot.cn | awk '{print $1}' | grep -qx '106.15.42.7'; then
    echo 'api.hdlbot.cn DNS is not ready; no Nginx changes made.'
    exit 2
fi
mkdir -p /opt/backups/wali-cloud /var/www/wali-acme/.well-known/acme-challenge
chmod 755 /var/www/wali-acme /var/www/wali-acme/.well-known /var/www/wali-acme/.well-known/acme-challenge
site=/etc/nginx/sites-available/wali-cloud
backup=/opt/backups/wali-cloud/nginx_$(date -u +%Y%m%d_%H%M%S)
if [ -e "$site" ]; then cp -a "$site" "$backup"; fi
if [ ! -f /etc/letsencrypt/live/api.hdlbot.cn/fullchain.pem ]; then
    cat > "$site" <<'EOF'
server {
    listen 80;
    server_name api.hdlbot.cn;
    location /.well-known/acme-challenge/ { root /var/www/wali-acme; }
    location / { return 503; }
}
EOF
    ln -sfn "$site" /etc/nginx/sites-enabled/wali-cloud
    nginx -t
    systemctl reload nginx
    (umask 022; certbot certonly --webroot -w /var/www/wali-acme --non-interactive --agree-tos --register-unsafely-without-email -d api.hdlbot.cn)
fi
cp "$stage/deploy/wali-cloud.nginx" "$site"
ln -sfn "$site" /etc/nginx/sites-enabled/wali-cloud
if ! nginx -t; then
    if [ -e "$backup" ]; then cp "$backup" "$site"; else rm -f /etc/nginx/sites-enabled/wali-cloud; fi
    exit 1
fi
systemctl reload nginx
mkdir -p /etc/letsencrypt/renewal-hooks/deploy
cat > /etc/letsencrypt/renewal-hooks/deploy/90-wali-reload-nginx.sh <<'EOF'
#!/bin/sh
/usr/sbin/nginx -t && /bin/systemctl reload nginx
EOF
chmod 750 /etc/letsencrypt/renewal-hooks/deploy/90-wali-reload-nginx.sh
attempt=0
until curl --fail --silent --show-error --max-time 10 https://api.hdlbot.cn/health; do
    attempt=$((attempt+1))
    test "$attempt" -lt 10 || exit 1
    sleep 1
done
curl --fail --silent --show-error --max-time 15 https://api.hdlbot.cn/admin/ >/dev/null
systemctl is-enabled certbot.timer
echo HTTPS_READY
