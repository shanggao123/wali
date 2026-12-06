#!/bin/sh
# Isolated acceptance checks; never opens the production database or stops a service.
set -eu
umask 077
stage=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
python3 -m venv "$stage/venv"
"$stage/venv/bin/pip" install --no-index --find-links "$stage/wheels" -r "$stage/requirements.lock"
"$stage/venv/bin/python" -m unittest discover -s "$stage/tests" -p test_cloud.py -v
"$stage/venv/bin/python" -m unittest discover -s "$stage/tests" -p test_platform.py -v
"$stage/venv/bin/python" -m unittest discover -s "$stage/tests" -p test_mcp.py -v
echo WALI_PLATFORM_STAGE_VERIFIED
