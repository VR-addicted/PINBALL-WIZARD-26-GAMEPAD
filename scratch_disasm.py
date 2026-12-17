import zipfile, struct

z = zipfile.ZipFile(r'C:\Users\DOM\.gemini\antigravity\brain\5dc56a04-3faa-4f42-a18f-4d99dae98df4\SettingsPanelApp.apk')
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

code = dex[0x682d70 : 0x682dd0]
ci = 0
base = 0x682d70
while ci < len(code):
    op = code[ci]
    off_inst = base + ci
    if op in (0x1a, 0x1b):
        s_idx = struct.unpack_from('<H', code, ci+2)[0] if op==0x1a else struct.unpack_from('<I', code, ci+2)[0]
        print(f'  {off_inst:#x}: const-string "{get_str(s_idx)}"')
        ci += 4 if op==0x1a else 6
    elif op in (0x6e, 0x6f, 0x70, 0x71, 0x72):
        m_id = struct.unpack_from('<H', code, ci+2)[0]
        print(f'  {off_inst:#x}: invoke {get_method(m_id)}')
        ci += 6
    elif op in (0x52, 0x53, 0x54, 0x55, 0x56, 0x57, 0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f):
        f_id = struct.unpack_from('<H', code, ci+2)[0]
        print(f'  {off_inst:#x}: ifield {get_field(f_id)}')
        ci += 4
    elif op in (0x38, 0x39):
        t = struct.unpack_from('<h', code, ci+2)[0]
        print(f'  {off_inst:#x}: if-z target={off_inst + t*2:#x}')
        ci += 4
    elif op in (0x28, 0x29):
        t = struct.unpack_from('<h', code, ci+2)[0] if op==0x29 else code[ci+1]
        print(f'  {off_inst:#x}: goto target={off_inst + t*2:#x}')
        ci += 4 if op==0x29 else 2
    elif op == 0x0e:
        print(f'  {off_inst:#x}: return-void')
        ci += 2
    else:
        ci += 2
