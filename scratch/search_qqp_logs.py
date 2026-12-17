log_path = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch\pairing_logcat.txt"
with open(log_path, "r", encoding="utf-8") as f:
    lines = f.readlines()

for i, l in enumerate(lines):
    if any(k in l.lower() for k in ["qqp", "quickpair", "swiftpair"]):
        print(f"Line {i}: {l.strip()}")
