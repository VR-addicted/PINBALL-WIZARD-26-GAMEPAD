import zipfile
import re
import os

apk_path = r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\SettingsPanelApp.apk"

with zipfile.ZipFile(apk_path, "r") as z:
    dex_files = [f for f in z.namelist() if f.endswith(".dex")]
    print(f"DEX files: {dex_files}")
    for dex in dex_files:
        data = z.read(dex)
        found = []
        for term in [b"onPairingRequestReceived", b"BluetoothActionReceiverImpl", b"BluetoothModalActivity", b"scheduleActionTimeout", b"PAIRING_VARIANT_CONSENT"]:
            if term in data:
                found.append(term.decode())
        print(f"{dex}: {found}")
