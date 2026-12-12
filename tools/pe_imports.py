# Lists the DLLs a Windows .exe imports, one per line, so the release build can check it needs nothing beyond Windows.
#   python3 -I tools/pe_imports.py build/ViblivionEverywhere.exe
import struct, sys


def imports(path):
    with open(path, 'rb') as f:
        d = f.read()
    pe = struct.unpack_from('<I', d, 0x3c)[0]
    if d[pe:pe + 4] != b'PE\0\0':
        raise SystemExit(f'{path}: not a PE file')
    sections, opt_size = struct.unpack_from('<H', d, pe + 6)[0], struct.unpack_from('<H', d, pe + 20)[0]
    opt = pe + 24
    pe32plus = struct.unpack_from('<H', d, opt)[0] == 0x20b
    rva, size = struct.unpack_from('<II', d, opt + (120 if pe32plus else 104))   # data directory 1: imports
    table = [struct.unpack_from('<IIII', d, opt + opt_size + 40 * i + 8)[:4] for i in range(sections)]

    def offset(r):
        for vsize, vaddr, rawsize, rawptr in table:
            if vaddr <= r < vaddr + max(vsize, rawsize):
                return r - vaddr + rawptr
        raise SystemExit(f'{path}: bad RVA {r:#x}')

    names, at = [], offset(rva) if size else None
    while at is not None:
        name_rva = struct.unpack_from('<I', d, at + 12)[0]
        if not name_rva:
            break
        o = offset(name_rva)
        names.append(d[o:d.index(b'\0', o)].decode('ascii', 'replace'))
        at += 20
    return names


if __name__ == '__main__':
    for n in imports(sys.argv[1]):
        print(n)
