# Runs the Proxmark LEGIC sim, presses Info on the Flipper, prints last.txt and the sim trace.
# Needs the Proxmark port free (no other pm3 client open) and the Flipper port free.
import pexpect, subprocess, sys, time
port = subprocess.check_output("readlink -f /dev/serial/by-id/usb-Flipper*", shell=True, text=True).strip()
FZ = "/home/jpk/.ufbt/toolchain/x86_64-linux/bin/python3.11"
def flipper(*cmds):
    return subprocess.run([FZ, "/home/jpk/dev/LegicFAP/tools/flipper_cli.py", port, *cmds], capture_output=True, text=True).stdout
child = pexpect.spawn("pm3", encoding="utf-8", timeout=30)
child.expect("pm3 -->")
child.sendline("hf legic sim -f /home/jpk/workspace/nfc/dumps/hf-legic-7919687D-dump.bin --256")
child.expect("simulating|Legic Prime", timeout=15)
time.sleep(1)
flipper("input send back short", "sleep:0.3", "input send back short", "sleep:1")
subprocess.run("cd ~/dev/LegicFAP && PATH=$PATH:~/.local/bin ufbt launch", shell=True, capture_output=True)
out = flipper("sleep:1", "input send left short", "sleep:3", "storage read /ext/legic/last.txt")
print([l for l in out.splitlines() if l.startswith("info")][:1])
child.send("\r")   # any key stops the sim
child.expect("pm3 -->", timeout=30)
child.sendline("hf legic list")
child.expect("pm3 -->", timeout=30)
print(child.before[-3500:])
child.sendline("quit")
