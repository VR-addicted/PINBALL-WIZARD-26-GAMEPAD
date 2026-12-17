import zipfile

apk_path = r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\BluetoothConnectivityService.apk"

with zipfile.ZipFile(apk_path, "r") as z:
    for n in z.namelist():
        if "device" in n.lower() or "pattern" in n.lower() or ("xml" in n.lower() and "res" in n.lower()):
            print(n)
