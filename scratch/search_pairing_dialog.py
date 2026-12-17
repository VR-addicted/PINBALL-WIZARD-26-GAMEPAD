import zipfile, os

scratch_dir = r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch"
apks = [f for f in os.listdir(scratch_dir) if f.endswith(".apk")]

for apk in apks:
    path = os.path.join(scratch_dir, apk)
    try:
        with zipfile.ZipFile(path, "r") as z:
            for item in z.namelist():
                if item.endswith(".dex"):
                    data = z.read(item)
                    for query in [b"pairing_request", b"pairing_dialog", b"PairingDialog", b"bluetooth_pairing"]:
                        if query.lower() in data.lower():
                            print(f"[{apk} -> {item}] matches {query.decode('utf-8', errors='ignore')}")
    except Exception as e:
        print(f"Error {apk}: {e}")
