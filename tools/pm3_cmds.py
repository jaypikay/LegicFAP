# Runs Proxmark commands through the interactive client and prints their output.
# Usage: pm3_cmds.py "<cmd>" ["<cmd>" ...]   (sleep:<s> pauses)
# Needs the Proxmark port free (no other pm3 client open).
import re
import sys
import time

import pexpect

ANSI = re.compile(r"\x1b\[[0-9;?]*[a-zA-Z]|\x1b\]8;;[^\x1b]*\x1b\\")

child = pexpect.spawn("pm3", encoding="utf-8", timeout=60)
child.expect("pm3 -->")

for cmd in sys.argv[1:]:
    if cmd.startswith("sleep:"):
        time.sleep(float(cmd[6:]))
        continue

    child.sendline(cmd)
    child.expect("pm3 -->", timeout=60)
    print(ANSI.sub("", child.before).strip())

child.sendline("quit")
