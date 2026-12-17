with open(r"C:\DEV\.espressif\v5.4.4\esp-idf\components\bt\host\nimble\nimble\nimble\host\src\ble_sm.c", "r", encoding="utf-8") as f:
    text = f.read()

import re
matches = [m.start() for m in re.finditer(r"BLE_SM_IOACT", text)]
for m in matches[:10]:
    print(text[max(0, m-100):min(len(text), m+200)])
    print("="*40)
