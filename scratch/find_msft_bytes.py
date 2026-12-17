import zipfile

with zipfile.ZipFile(r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\BluetoothConnectivityService.apk", 'r') as z:
    dex = z.read('classes.dex')

pos = 0
while True:
    p = dex.find(b"SwiftPairScannerUtils", pos)
    if p == -1: break
    print(f"Found SwiftPairScannerUtils at {p}")
    pos = p + 1

# Let's search for 0x03, 0x00, 0x80 in dex:
m = [0x03, 0x00, 0x80]
target = bytes(m)
p = 0
while True:
    idx = dex.find(target, p)
    if idx == -1: break
    print(f"Found [3, 0, 0x80] at {idx}: {list(dex[idx-4:idx+8])}")
    p = idx + 1
