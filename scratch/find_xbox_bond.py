log_path = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch\pairing_logcat.txt"
with open(log_path, "r", encoding="utf-8") as f:
    lines = f.readlines()

for i, l in enumerate(lines):
    if "c9:80" in l.lower() and any(w in l.lower() for w in ["bond", "pair", "quickpair", "qqp"]):
        print(f"Line {i}: {l.strip()}")
