"""Turn the [raidou-pad] lines of a test run's log into a PS2X_INPUT_SCRIPT (button presses by pad-read number), so
another run (other renderer, other build) gets the same input at the same game moments.
  python tools/pad_log_to_script.py logs/runNNN_err.txt > script.txt"""
import re, sys
BYTE2 = {0x08: "START", 0x10: "UP", 0x20: "RIGHT", 0x40: "DOWN", 0x80: "LEFT", 0x01: "SELECT"}
BYTE3 = {0x01: "L2", 0x02: "R2", 0x04: "L1", 0x08: "R1", 0x10: "V", 0x20: "C", 0x40: "X", 0x80: "Z"}
held = {}      # name -> start read
out = []
last = 0
for line in open(sys.argv[1], errors="ignore"):
    m = re.search(r"\[raidou-pad\] read #(\d+) port=0 buf=0x[0-9A-F]+ data=([0-9A-F]{8}) ([0-9A-F]{8})", line)
    if not m:
        continue
    read = int(m.group(1)) - 1  # the log counts from 1
    w = int(m.group(2), 16); w2 = int(m.group(3), 16)
    b2 = (w >> 16) & 0xFF; b3 = (w >> 24) & 0xFF
    pressed = set(n for bit, n in BYTE2.items() if not (b2 & bit)) | set(n for bit, n in BYTE3.items() if not (b3 & bit))
    lx = (w2 >> 16) & 0xFF; ly = (w2 >> 24) & 0xFF
    if ly < 0x40: pressed.add("LSU")
    if ly > 0xC0: pressed.add("LSD")
    if lx < 0x40: pressed.add("LSL")
    if lx > 0xC0: pressed.add("LSR")
    for n in list(held):
        if n not in pressed:
            out.append((held[n], n, read - held[n])); del held[n]
    for n in pressed:
        held.setdefault(n, read)
    last = read
for n, s in held.items():
    out.append((s, n, last - s + 1))
print("# from", sys.argv[1])
for s, n, h in sorted(out):
    print(s, n, max(h, 1))
