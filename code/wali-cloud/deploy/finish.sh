#!/bin/sh
set -eu
test "$(id -u)" = 0 || { echo 'Run with sudo.' >&2; exit 1; }
directory=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
WALI_ROTATE_ADMIN=1 sh "$directory/install.sh"
sh "$directory/https.sh"
echo WALI_CLOUD_DEPLOYMENT_OK
