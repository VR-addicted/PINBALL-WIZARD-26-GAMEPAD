import subprocess
import os

scratch_dir = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch"
log_path = os.path.join(scratch_dir, "pairing_logcat.txt")

# dump logcat between 02:34:25 and 02:35:05
out = subprocess.check_output(["adb", "-s", "2G0YC5ZFC802BG", "logcat", "-d", "-v", "time"]).decode("utf-8", errors="ignore")
lines = out.splitlines()

filtered = []
for line in lines:
    if "02:34:" in line or "02:35:0" in line:
        if any(w in line.lower() for w in ["bluetooth", "pairing", "smp", "ssp", "hogp", "4e:21", "c0:f1", "consent", "settings", "companion"]):
            filtered.append(line)

with open(log_path, "w", encoding="utf-8") as f:
    f.write("\n".join(filtered))

print(f"Wrote {len(filtered)} lines to {log_path}")
for l in filtered[:30]:
    print(l)
if len(filtered) > 30:
    print("...")
    for l in filtered[-30:]:
        print(l)
