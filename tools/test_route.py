"""Key route for tools/test_run.ps1 -Keys (builds since 055a1e7): python tools/test_route.py <seconds>."""
import sys
# Route for builds since 055a1e7 (opening faster): dialogue X to 248, name entry opens ~262 s.
end = int(sys.argv[1]) if len(sys.argv) > 1 else 700
k = ["70:ENTER", "80:ENTER", "90:DOWN", "94:X"]
k += [f"{t}:X" for t in range(140, 249, 6)]
k += ["268:X", "272:ENTER", "276:X", "280:ENTER", "284:UP", "286:X"]
t = 300
while t < end:
    k.append(f"{t}:X")
    for j in range(4):
        k.append(f"{t+1+j*0.5:g}:W")
    t += 5
print(",".join(k))
