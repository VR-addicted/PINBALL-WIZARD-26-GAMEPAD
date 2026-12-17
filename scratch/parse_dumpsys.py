import subprocess
import os

scratch_dir = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch"
out_path = os.path.join(scratch_dir, "bt_dump.txt")

try:
    out = subprocess.check_output(["adb", "-s", "2G0YC5ZFC802BG", "shell", "dumpsys", "bluetooth_manager"]).decode("utf-8", errors="ignore")
    with open(out_path, "w", encoding="utf-8") as f:
        f.write(out)
    lines = out.splitlines()
    print(f"Total lines: {len(lines)}")
    seen = set()
    for i, line in enumerate(lines):
        if any(k in line.lower() for k in ["bond", "ssp", "smp", "pairing", "c0:f1", "4e:21"]):
            snippet = "\n".join(lines[max(0, i-3):min(len(lines), i+4)])
            if snippet not in seen:
                seen.add(snippet)
                print(snippet)
                print("-" * 50)
except Exception as e:
    print(f"Error: {e}")
