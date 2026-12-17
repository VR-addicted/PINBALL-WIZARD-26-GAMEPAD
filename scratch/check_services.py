with open(r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\main\ble\ble_manager.cpp", "r", encoding="utf-8") as f:
    text = f.read()

import re
m = re.search(r"void BleManager::init_ble_services\(.*?\n\}", text, re.S)
if m:
    print(m.group(0))
else:
    # search for init_ble_services
    pos = text.find("init_ble_services")
    print(text[pos:pos+1500])
