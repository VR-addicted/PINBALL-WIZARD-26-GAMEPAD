import subprocess

out = subprocess.check_output(["adb", "-s", "2G0YC5ZFC802BG", "shell", "dumpsys", "bluetooth_manager"]).decode("utf-8", errors="ignore")
lines = out.splitlines()
found = []
for l in lines:
    if "4e:21" in l.lower() or "x-arcade" in l.lower() or "xbox" in l.lower():
        found.append(l)

print(f"Matching lines in dumpsys: {len(found)}")
for l in found:
    print(l)
