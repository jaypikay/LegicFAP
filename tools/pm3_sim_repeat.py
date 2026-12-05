# Starts the Proxmark LEGIC sim, relaunches the app, presses a button N times
# and prints last.txt after each press. Usage: pm3_sim_repeat.py <left|right> <n> [wait_s] [--trace]
# Needs both serial ports free.
import pexpect, subprocess, sys, time

key, n = sys.argv[1], int(sys.argv[2])
wait = sys.argv[3] if len(sys.argv) > 3 and not sys.argv[3].startswith("--") else "2.5"
port = subprocess.check_output("readlink -f /dev/serial/by-id/usb-Flipper*", shell=True, text=True).strip()
FZ = "/home/jpk/.ufbt/toolchain/x86_64-linux/bin/python3.11"
CLI = "/home/jpk/dev/LegicFAP/tools/flipper_cli.py"


def flipper(*cmds):
    return subprocess.run([FZ, CLI, port, *cmds], capture_output=True, text=True).stdout


child = pexpect.spawn("pm3", encoding="utf-8", timeout=30)
child.expect("pm3 -->")
child.sendline("hf legic sim -f /home/jpk/workspace/nfc/dumps/hf-legic-7919687D-dump.bin --256")
child.expect("simulating|Legic Prime", timeout=15)
time.sleep(1)
flipper("input send back short", "sleep:0.3", "input send back short", "sleep:1")
subprocess.run("cd ~/dev/LegicFAP && PATH=$PATH:~/.local/bin ufbt launch", shell=True, capture_output=True)
time.sleep(1)

for i in range(n):
    out = flipper(f"input send {key} short", f"sleep:{wait}", "storage read /ext/legic/last.txt")
    line = [l for l in out.splitlines() if l.startswith(("info", "dump"))]
    print(i + 1, line[0] if line else "no log")

child.send("\r")
child.expect("pm3 -->", timeout=30)

if "--trace" in sys.argv:
    child.sendline("hf legic list")
    child.expect("pm3 -->", timeout=30)
    print(child.before)

child.sendline("quit")
