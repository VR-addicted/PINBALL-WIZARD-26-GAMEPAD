import zipfile
import re

apk_path = r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\SettingsPanelApp.apk"

with zipfile.ZipFile(apk_path, "r") as z:
    dex_data = z.read("classes.dex")

# Let's search for strings near onPairingRequestReceived
idx = 0
while True:
    pos = dex_data.find(b"onPairingRequestReceived", idx)
    if pos == -1:
        break
    print(f"Found onPairingRequestReceived at {pos}")
    # print surrounding 500 bytes
    start = max(0, pos - 200)
    end = min(len(dex_data), pos + 300)
    print(dex_data[start:end])
    print("=" * 40)
    idx = pos + 1
