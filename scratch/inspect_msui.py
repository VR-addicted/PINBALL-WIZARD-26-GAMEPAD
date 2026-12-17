import zipfile

apk_path = r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\MetaSystemUI.apk"

with zipfile.ZipFile(apk_path, "r") as z:
    for dex in z.namelist():
        if dex.endswith(".dex"):
            data = z.read(dex)
            idx = 0
            while True:
                pos = data.find(b"bluetooth_pairing", idx)
                if pos == -1: break
                start = max(0, pos - 100)
                end = min(len(data), pos + 100)
                print(f"[{dex} @ {pos}] {data[start:end]}")
                idx = pos + 17
