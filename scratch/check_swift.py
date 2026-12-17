with open(r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\main\ble\ble_manager.cpp", "r", encoding="utf-8") as f:
    text = f.read()

import re
matches = [m.start() for m in re.finditer(r"swift|0x0006", text, re.I)]
print(f"Total matches: {len(matches)}")
for m in matches:
    print(text[max(0, m-200):min(len(text), m+300)])
    print("="*50)
