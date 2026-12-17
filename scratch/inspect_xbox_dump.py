import os

dump_path = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch\bt_dump.txt"
with open(dump_path, "r", encoding="utf-8") as f:
    text = f.read()

lines = text.splitlines()
print(f"Total lines: {len(lines)}")

# Search for C9:80 or c9:80
xbox_lines = []
for i, l in enumerate(lines):
    if "c9:80" in l.lower() or "xbox" in l.lower():
        xbox_lines.append((i, l))

print(f"Found {len(xbox_lines)} lines mentioning xbox or c9:80")
for idx, l in xbox_lines:
    start = max(0, idx - 4)
    end = min(len(lines), idx + 5)
    print("--- SNIPPET around line", idx, "---")
    for j in range(start, end):
        print(f"{j}: {lines[j]}")
