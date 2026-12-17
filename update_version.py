import os
import sys

def main():
    root_dir = os.path.dirname(os.path.abspath(__file__))
    version_file = os.path.join(root_dir, "FIRMWARE", "version.txt")
    header_file = os.path.join(root_dir, "main", "version.h")

    build_num = 1
    if os.path.exists(version_file):
        try:
            with open(version_file, "r", encoding="utf-8") as f:
                content = f.read().strip()
                if content:
                    build_num = int(content) + 1
        except Exception as e:
            print(f"[update_version] Warning reading {version_file}: {e}")
            build_num = 1

    os.makedirs(os.path.dirname(version_file), exist_ok=True)
    with open(version_file, "w", encoding="utf-8") as f:
        f.write(str(build_num) + "\n")

    version_str = f"1.{build_num:02d}"

    header_content = f"""#pragma once

// Automatisch generiert durch update_version.py
#define FIRMWARE_BUILD_NUM {build_num}
#define FIRMWARE_VERSION_STR "{version_str}"
"""

    with open(header_file, "w", encoding="utf-8") as f:
        f.write(header_content)

    print(f"[update_version] Build number updated to {build_num} ({version_str}) -> {header_file}")

if __name__ == "__main__":
    main()
