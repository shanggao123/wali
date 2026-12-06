"""Local administrator bootstrap; never exposes secrets in process arguments."""
import argparse
import getpass
from main import db, init_db, password_hash

parser = argparse.ArgumentParser()
parser.add_argument("command", choices=["init-admin"])
parser.add_argument("--username", default="waliadmin")
args = parser.parse_args()
password = getpass.getpass("管理员密码（至少 12 个字符）: ")
if len(password) < 12 or password != getpass.getpass("再次输入: "):
    raise SystemExit("密码长度不足或两次输入不一致")
init_db()
with db() as c:
    c.execute("INSERT OR REPLACE INTO admin VALUES(?,?)", (args.username, password_hash(password)))
    c.execute("DELETE FROM sessions")
print("管理员已初始化")
