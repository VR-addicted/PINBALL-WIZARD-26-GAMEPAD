import zipfile, struct

with zipfile.ZipFile(r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\SettingsPanelApp.apk", 'r') as z:
    dex = z.read('classes.dex')

string_ids_size, string_ids_off = struct.unpack_from('<II', dex, 0x38)
strings = []
for i in range(string_ids_size):
    str_data_off = struct.unpack_from('<I', dex, string_ids_off + i*4)[0]
    pos = str_data_off
    length = 0
    shift = 0
    while True:
        b = dex[pos]
        pos += 1
        length |= (b & 0x7f) << shift
        if (b & 0x80) == 0: break
        shift += 7
    s = dex[pos:pos+length].decode('utf-8', errors='replace')
    strings.append(s)

type_ids_size, type_ids_off = struct.unpack_from('<II', dex, 0x40)
def get_type_name(t_idx):
    if t_idx < type_ids_size:
        return strings[struct.unpack_from('<I', dex, type_ids_off + t_idx*4)[0]]
    return 'unknown_type'

class_defs_size, class_defs_off = struct.unpack_from('<II', dex, 0x60)

for c_i in range(class_defs_size):
    class_idx, access_flags, superclass_idx, interfaces_off, source_file_idx, annotations_off, class_data_off, static_values_off = struct.unpack_from('<IIIIIIII', dex, class_defs_off + c_i*32)
    cname = get_type_name(class_idx)
    if interfaces_off != 0:
        iface_sz = struct.unpack_from('<I', dex, interfaces_off)[0]
        for if_i in range(iface_sz):
            if_t = struct.unpack_from('<H', dex, interfaces_off + 4 + if_i*2)[0]
            if get_type_name(if_t) == "LX/2F6;":
                print(f"Implementor: {cname}")
