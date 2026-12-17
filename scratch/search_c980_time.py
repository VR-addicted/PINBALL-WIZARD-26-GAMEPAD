dump_path = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch\bt_dump.txt"
with open(dump_path, "r", encoding="utf-8") as f:
    text = f.read()

lines = text.splitlines()
for i, l in enumerate(lines):
    if "c9:80" in l.lower() and "2026-" in l:
        print(f"Line {i}: {l}")
