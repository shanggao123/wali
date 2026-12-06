#!/usr/bin/env python3
"""Consistent SQLite snapshot plus immutable releases; preserve 14 days."""
import datetime
import os
import shutil
import sqlite3
import tarfile
import tempfile
from pathlib import Path

root = Path("/opt/wali-cloud")
dest = Path("/opt/backups/wali-cloud")
dest.mkdir(parents=True, exist_ok=True)
os.chmod(dest, 0o700)
stamp = datetime.datetime.now(datetime.timezone.utc).strftime("%Y%m%d_%H%M%S")
archive = dest / ("wali_" + stamp + ".tar.gz")
with tempfile.TemporaryDirectory(dir=dest) as temp:
    snapshot = Path(temp) / "wali.db"
    with sqlite3.connect(f"file:{root}/data/wali.db?mode=ro", uri=True) as source, sqlite3.connect(snapshot) as target:
        source.backup(target)
    with tarfile.open(str(archive) + ".partial", "w:gz") as tar:
        tar.add(snapshot, arcname="data/wali.db")
        tar.add(root / "ota", arcname="ota")
        tar.add(root / "app", arcname="app")
        mcp_config = root / "data/xiaozhi-mcp.json"
        if mcp_config.exists():
            tar.add(mcp_config, arcname="data/xiaozhi-mcp.json")
        releases=root/'releases'
        if releases.exists():
            tar.add(releases,arcname='releases',filter=lambda item: None if 'venv' in Path(item.name).parts else item)
        override=Path('/etc/systemd/system/wali-cloud.service.d/20-release.conf')
        if override.exists():
            tar.add(override,arcname='systemd/20-release.conf')
    os.chmod(str(archive) + ".partial", 0o600)
    os.replace(str(archive) + ".partial", archive)
cutoff = datetime.datetime.now().timestamp() - 14 * 86400
for old in dest.glob("wali_*.tar.gz"):
    if old.stat().st_mtime < cutoff:
        old.unlink()
print(archive.name)
