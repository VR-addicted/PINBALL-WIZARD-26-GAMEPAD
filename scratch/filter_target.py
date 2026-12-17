import os

log_path = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch\pairing_logcat.txt"
with open(log_path, "r", encoding="utf-8") as f:
    lines = f.readlines()

match = []
for l in lines:
    if "02:34:28" <= l[6:14] <= "02:34:36":
        match.append(l)

print(f"Total matching lines: {len(match)}")
for l in match:
    print(l.strip())
