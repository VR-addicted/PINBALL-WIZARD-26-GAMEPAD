import zipfile, struct

z = zipfile.ZipFile(r'd:\Backup\NEXUS\02 🚀 Projekte\P4 Pinball Wizard (PBWZ-2026)\BluetoothConnectivityService.apk')
dex = z.read('classes.dex')

def read_uleb128(data, off):
    res = 0; shift = 0
    while True:
        b = data[off]; off += 1; res |= (b & 0x7f) << shift
        if (b & 0x80) == 0: break
        shift += 7
    return res, off

string_ids_size, string_ids_off = struct.unpack_from('<II', dex, 0x38)
def get_str(idx):
    if idx >= string_ids_size: return f'<invalid_str_{idx}>'
    off = struct.unpack_from('<I', dex, string_ids_off + idx * 4)[0]
    utf16_sz, off = read_uleb128(dex, off)
    end = dex.find(b'\x00', off)
    return dex[off:end].decode('utf-8', 'ignore')

type_ids_size, type_ids_off = struct.unpack_from('<II', dex, 0x40)
def get_type(idx):
    if idx >= type_ids_size: return f'<invalid_type_{idx}>'
    str_idx = struct.unpack_from('<I', dex, type_ids_off + idx * 4)[0]
    return get_str(str_idx)

method_ids_size, method_ids_off = struct.unpack_from('<II', dex, 0x58)
def get_method(idx):
    if idx >= method_ids_size: return f'<invalid_meth_{idx}>'
    class_idx, proto_idx, name_idx = struct.unpack_from('<HHI', dex, method_ids_off + idx * 8)
    return f'{get_type(class_idx)}->{get_str(name_idx)}'

field_ids_size, field_ids_off = struct.unpack_from('<II', dex, 0x50)
def get_field(idx):
    class_idx, type_idx, name_idx = struct.unpack_from('<HHI', dex, field_ids_off + idx * 8)
    return f'{get_type(class_idx)}->{get_str(name_idx)}:{get_type(type_idx)}'

class_defs_size, class_defs_off = struct.unpack_from('<II', dex, 0x60)
for i in range(class_defs_size):
    class_idx, _, _, _, _, _, class_data_off, _ = struct.unpack_from('<IIIIIIII', dex, class_defs_off + i * 32)
    if class_data_off == 0: continue
    cname = get_type(class_idx)
    if 'MetaBluetoothPairingHelper' not in cname: continue
    off = class_data_off
    static_fields_sz, off = read_uleb128(dex, off)
    instance_fields_sz, off = read_uleb128(dex, off)
    direct_methods_sz, off = read_uleb128(dex, off)
    virtual_methods_sz, off = read_uleb128(dex, off)
    for _ in range(static_fields_sz): _, off = read_uleb128(dex, off); _, off = read_uleb128(dex, off)
    for _ in range(instance_fields_sz): _, off = read_uleb128(dex, off); _, off = read_uleb128(dex, off)
    
    for count, tag in [(direct_methods_sz, 'DIRECT'), (virtual_methods_sz, 'VIRTUAL')]:
        m_idx = 0
        for _ in range(count):
            m_diff, off = read_uleb128(dex, off)
            m_idx += m_diff
            _, off = read_uleb128(dex, off)
            code_off, off = read_uleb128(dex, off)
            mname = get_method(m_idx)
            if 'onReceive' in mname:
                print(f'{tag}: {mname}')
                if code_off > 0:
                    reg_sz, ins_sz, outs_sz, tries_sz, dbg_off, insns_sz = struct.unpack_from('<HHHHII', dex, code_off)
                    code = dex[code_off+16 : code_off+16+insns_sz*2]
                    ci = 0
                    while ci < len(code):
                        op = code[ci]
                        off_inst = code_off + 16 + ci
                        if op in (0x1a, 0x1b):
                            s_idx = struct.unpack_from('<H', code, ci+2)[0] if op==0x1a else struct.unpack_from('<I', code, ci+2)[0]
                            print(f'  {off_inst:#x}: const-string "{get_str(s_idx)}"')
                            ci += 4 if op==0x1a else 6
                        elif op in (0x6e, 0x6f, 0x70, 0x71, 0x72):
                            meth_idx = struct.unpack_from('<H', code, ci+2)[0]
                            print(f'  {off_inst:#x}: invoke {get_method(meth_idx)}')
                            ci += 6
                        elif op in (0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f):
                            f_id = struct.unpack_from('<H', code, ci+2)[0]
                            print(f'  {off_inst:#x}: ifield {get_field(f_id)}')
                            ci += 4
                        elif op in (0x38, 0x39):
                            t = struct.unpack_from('<h', code, ci+2)[0]
                            print(f'  {off_inst:#x}: if-z target={off_inst + t*2:#x}')
                            ci += 4
                        else:
                            ci += 2
