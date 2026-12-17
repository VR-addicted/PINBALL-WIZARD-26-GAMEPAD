import struct
dex = open('classes.dex', 'rb').read()

def read_uleb128(data, off):
    res = 0; shift = 0
    while True:
        b = data[off]; off += 1; res |= (b & 0x7f) << shift
        if (b & 0x80) == 0: break
        shift += 7
    return res, off

string_ids_size, string_ids_off = struct.unpack_from('<II', dex, 0x38)
def get_str(idx):
    off = struct.unpack_from('<I', dex, string_ids_off + idx * 4)[0]
    utf16_sz, off = read_uleb128(dex, off)
    end = dex.find(b'\x00', off)
    return dex[off:end].decode('utf-8', 'ignore')

type_ids_size, type_ids_off = struct.unpack_from('<II', dex, 0x40)
def get_type(idx):
    str_idx = struct.unpack_from('<I', dex, type_ids_off + idx * 4)[0]
    return get_str(str_idx)

method_ids_size, method_ids_off = struct.unpack_from('<II', dex, 0x58)
def get_method(idx):
    class_idx, proto_idx, name_idx = struct.unpack_from('<HHI', dex, method_ids_off + idx * 8)
    return f'{get_type(class_idx)}->{get_str(name_idx)}'

field_ids_size, field_ids_off = struct.unpack_from('<II', dex, 0x50)
def get_field(idx):
    class_idx, type_idx, name_idx = struct.unpack_from('<HHI', dex, field_ids_off + idx * 8)
    return f'{get_type(class_idx)}->{get_str(name_idx)}:{get_type(type_idx)}'

def scan_code(code_off):
    registers_size, ins_size, outs_size, tries_size, debug_info_off, insns_size = struct.unpack_from('<HHHHII', dex, code_off)
    code = dex[code_off+16 : code_off+16+insns_size*2]
    i = 0
    while i < len(code):
        op = code[i]
        if op == 0x1a:
            str_idx = struct.unpack_from('<H', code, i+2)[0]
            print(f'  [{i:02x}] const-string "{get_str(str_idx)}"')
            i += 4
        elif op == 0x1b:
            str_idx = struct.unpack_from('<I', code, i+2)[0]
            print(f'  [{i:02x}] const-string/jumbo "{get_str(str_idx)}"')
            i += 6
        elif op in (0x6e, 0x6f, 0x70, 0x71, 0x72):
            meth_idx = struct.unpack_from('<H', code, i+2)[0]
            print(f'  [{i:02x}] invoke {get_method(meth_idx)}')
            i += 6
        elif op in (0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f):
            field_idx = struct.unpack_from('<H', code, i+2)[0]
            print(f'  [{i:02x}] ifield {get_field(field_idx)}')
            i += 4
        elif op in (0x60, 0x61, 0x62, 0x63, 0x64, 0x65, 0x66, 0x67, 0x68, 0x69, 0x6a, 0x6b, 0x6c, 0x6d):
            field_idx = struct.unpack_from('<H', code, i+2)[0]
            print(f'  [{i:02x}] sfield {get_field(field_idx)}')
            i += 4
        else:
            i += 2

print('=== isXboxController ===')
scan_code(0x4cb68)
print('=== isXboxFirmwareAcceptable ===')
scan_code(0x4cca8)

class_defs_size, class_defs_off = struct.unpack_from('<II', dex, 0x60)
for i in range(class_defs_size):
    class_idx, _, _, _, _, _, class_data_off, _ = struct.unpack_from('<IIIIIIII', dex, class_defs_off + i * 32)
    cname = get_type(class_idx)
    if 'QuestQuickPairNotificationManager' in cname:
        print('Class:', cname)
        off = class_data_off
        static_fields_sz, off = read_uleb128(dex, off)
        instance_fields_sz, off = read_uleb128(dex, off)
        direct_methods_sz, off = read_uleb128(dex, off)
        virtual_methods_sz, off = read_uleb128(dex, off)
        for _ in range(static_fields_sz): read_uleb128(dex, off); read_uleb128(dex, off)
        for _ in range(instance_fields_sz): read_uleb128(dex, off); read_uleb128(dex, off)
        m_idx = 0
        for _ in range(direct_methods_sz):
            m_diff, off = read_uleb128(dex, off)
            m_idx += m_diff
            _, off = read_uleb128(dex, off)
            code_off, off = read_uleb128(dex, off)
            print('  Direct:', get_method(m_idx), f'code_off={code_off:#x}')
        m_idx = 0
        for _ in range(virtual_methods_sz):
            m_diff, off = read_uleb128(dex, off)
            m_idx += m_diff
            _, off = read_uleb128(dex, off)
            code_off, off = read_uleb128(dex, off)
            print('  Virtual:', get_method(m_idx), f'code_off={code_off:#x}')
