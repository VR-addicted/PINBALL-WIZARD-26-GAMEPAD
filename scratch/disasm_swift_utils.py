import zipfile, struct

with zipfile.ZipFile(r"C:\Users\DOM\.gemini\antigravity\brain\84e3d5a9-d7a1-445f-bc3b-859db9a8868e\scratch\BluetoothConnectivityService.apk", 'r') as z:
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

field_ids_size, field_ids_off = struct.unpack_from('<II', dex, 0x50)
def get_field_name(f_idx):
    c_idx, t_idx, n_idx = struct.unpack_from('<HHI', dex, field_ids_off + f_idx*8)
    return get_type_name(c_idx) + "->" + strings[n_idx]

method_ids_size, method_ids_off = struct.unpack_from('<II', dex, 0x58)
def get_method_name(m_idx):
    c_idx, proto_idx, n_idx = struct.unpack_from('<HHI', dex, method_ids_off + m_idx*8)
    return get_type_name(c_idx) + "->" + strings[n_idx]

class_defs_size, class_defs_off = struct.unpack_from('<II', dex, 0x60)

def read_uleb128(data, off):
    res = 0
    shift = 0
    while True:
        b = data[off]
        off += 1
        res |= (b & 0x7f) << shift
        if (b & 0x80) == 0: break
        shift += 7
    return res, off

target_cname = "Lcom/oculus/connectivity/bluetooth/utils/SwiftPairScannerUtils;"

for c_i in range(class_defs_size):
    class_idx, access_flags, superclass_idx, interfaces_off, source_file_idx, annotations_off, class_data_off, static_values_off = struct.unpack_from('<IIIIIIII', dex, class_defs_off + c_i*32)
    cname = get_type_name(class_idx)
    if cname != target_cname: continue
    
    if class_data_off == 0: continue
    off = class_data_off
    s_f, off = read_uleb128(dex, off)
    i_f, off = read_uleb128(dex, off)
    d_m, off = read_uleb128(dex, off)
    v_m, off = read_uleb128(dex, off)
    for _ in range(s_f + i_f):
        _, off = read_uleb128(dex, off)
        _, off = read_uleb128(dex, off)
    
    for count in [d_m, v_m]:
        m_idx = 0
        for _ in range(count):
            m_diff, off = read_uleb128(dex, off)
            m_acc, off = read_uleb128(dex, off)
            c_off, off = read_uleb128(dex, off)
            m_idx += m_diff
            mname = get_method_name(m_idx)
            if any(k in mname for k in ["getScanFilter", "isSwiftPairAdvertisement"]):
                print(f"=== {mname} ===")
                reg_sz, ins_sz, outs_sz, tries_sz, dbg_off, insns_sz = struct.unpack_from('<HHHHII', dex, c_off)
                insns = dex[c_off+16 : c_off+16 + insns_sz*2]
                i = 0
                while i < len(insns):
                    op = insns[i]
                    advance = 2
                    cu = i // 2
                    line = f"{cu:04x}: {op:02x}"
                    if op in (0x1A, 0x1B):
                        s_id = insns[i+2] | (insns[i+3] << 8) if op == 0x1A else (insns[i+2] | (insns[i+3] << 8) | (insns[i+4] << 16) | (insns[i+5] << 24))
                        line += f" str: \"{strings[s_id]}\""
                        advance = 4 if op == 0x1A else 6
                    elif op in (0x6E, 0x74, 0x6F, 0x70, 0x71, 0x72):
                        target_m = insns[i+2] | (insns[i+3] << 8)
                        line += f" invoke: {get_method_name(target_m)}"
                        advance = 6
                    elif op in (0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x60, 0x61, 0x62, 0x63):
                        f = insns[i+2] | (insns[i+3] << 8)
                        line += f" sfield: {get_field_name(f)}"
                        advance = 4
                    elif op in (0x12, 0x13, 0x14, 0x15, 0x16, 0x17, 0x18, 0x19):
                        line += f" const: {insns[i+1]}"
                        advance = 2 if op == 0x12 else 4
                    elif op in (0x26,): # fill-array-data
                        offset = struct.unpack_from('<i', insns, i+2)[0]
                        data_pos = c_off + 16 + (cu + offset) * 2
                        ident, elem_sz, elem_cnt = struct.unpack_from('<HHI', dex, data_pos)
                        elems = list(dex[data_pos+8 : data_pos+8 + elem_sz*elem_cnt])
                        line += f" fill-array-data: {elems}"
                        advance = 6
                    print(line)
                    i += advance
