import zipfile, os

apk_path = r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\Settings.apk"

with zipfile.ZipFile(apk_path, "r") as z:
    dex_files = [f for f in z.namelist() if f.endswith(".dex")]
    print(f"DEX files in Settings.apk: {dex_files}")
    for dex in dex_files:
        data = z.read(dex)
        for q in [b"BluetoothPairingRequest", b"BluetoothPairingDialog"]:
            if q in data:
                print(f"  {dex} has {q.decode()}")
