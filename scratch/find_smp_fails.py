import os

log_path = r"d:\Developement\Workspace-Anti\AG-PINBALL-WIZARD26\scratch\pairing_logcat.txt"
with open(log_path, "r", encoding="utf-8") as f:
    lines = f.readlines()

for i, l in enumerate(lines):
    if "smp_proc_pairing_cmpl" in l or "smp_send_app_cback" in l or "smp_calculate_link_key" in l or "smp_proc_sec_req" in l or "SMP Pairing failed" in l or "reason:" in l:
        print(f"Line {i}: {l.strip()}")
