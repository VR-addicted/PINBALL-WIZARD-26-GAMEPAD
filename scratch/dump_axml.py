import zipfile

apk_path = r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\BluetoothConnectivityService.apk"

def decode_axml(data):
    # Quick string pool extractor
    import struct
    # AXML header
    magic, size = struct.unpack('<II', data[:8])
    if magic != 0x00080003:
        return "Not AXML"
    # String pool chunk
    chunk_type, chunk_size = struct.unpack('<II', data[8:16])
    string_count, style_count, flags, strings_start, styles_start = struct.unpack('<IIIII', data[16:36])
    string_offsets = struct.unpack(f'<{string_count}I', data[36:36+string_count*4])
    strings_data = data[8+strings_start:]
    strings = []
    is_utf8 = bool(flags & (1 << 8))
    for off in string_offsets:
        if is_utf8:
            # utf8 length is 2 bytes (or uleb)
            u16len = strings_data[off]
            pos = off + 1
            if u16len & 0x80:
                pos += 1
            u8len = strings_data[pos]
            pos += 1
            if u8len & 0x80:
                pos += 1
            s = strings_data[pos:pos+u8len].decode('utf-8', errors='replace')
            strings.append(s)
        else:
            u16len = struct.unpack('<H', strings_data[off:off+2])[0]
            s = strings_data[off+2:off+2+u16len*2].decode('utf-16le', errors='replace')
            strings.append(s)
    return strings

with zipfile.ZipFile(apk_path, "r") as z:
    for name in ["res/xml/device_name_patterns.xml", "res/xml/rssi_threshold.xml"]:
        data = z.read(name)
        print(f"=== {name} ===")
        strs = decode_axml(data)
        print("Strings:", strs)
