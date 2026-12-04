import serial, sys, time
port, cmds = sys.argv[1], sys.argv[2:]
s = serial.Serial(port, 230400, timeout=0.5)
def rd(t=1.0):
    end=time.time()+t; buf=b""
    while time.time()<end:
        buf+=s.read(4096)
    return buf.decode(errors="replace")
s.write(b"\r"); rd(0.8)
for c in cmds:
    if c.startswith("sleep:"):
        time.sleep(float(c[6:])); continue
    s.write(c.encode()+b"\r")
    print(">>", c); print(rd(1.5).strip()[-1500:])
