with open(r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\main\ble\ble_manager.cpp", "r", encoding="utf-8") as f:
    lines = f.readlines()
for i, l in enumerate(lines):
    if "ble_hs_cfg" in l or "sm_io_cap" in l or "sm_sc" in l or "sm_bonding" in l:
        print(f"{i+1}: {l.strip()}")
