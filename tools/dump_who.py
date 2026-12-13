"""在崩溃转储里找「我们的模块有没有出现在栈上」，并列出所有相关模块。

比完整 unwind 粗糙，但足够回答：崩溃那一刻，调用链上有没有 NetEaseRadio.asi。
"""
import struct, sys, os

path = sys.argv[1]
data = open(path, "rb").read()
if data[:4] != b"MDMP":
    sys.exit("不是 minidump")

nstreams, dir_rva = struct.unpack_from("<II", data, 8)
streams = {}
for i in range(nstreams):
    stype, size, rva = struct.unpack_from("<III", data, dir_rva + i * 12)
    streams[stype] = (size, rva)

# 模块
mods = []
_, rva = streams[4]
n = struct.unpack_from("<I", data, rva)[0]
off = rva + 4
for _ in range(n):
    base, size_img, _c, _t, name_rva = struct.unpack_from("<QIIII", data, off)
    nlen = struct.unpack_from("<I", data, name_rva)[0]
    name = data[name_rva + 4: name_rva + 4 + nlen].decode("utf-16-le", "ignore")
    mods.append((base, size_img, name))
    off += 108
mods.sort()

KEY = ("NetEaseRadio", "ViceHook", "Kerosene", "VCRUNTIME", "larp-image", "vodka.exe")
print("=== 相关模块 ===")
for base, size, name in mods:
    if any(k.lower() in name.lower() for k in KEY):
        print("  0x%016X - 0x%016X  %s" % (base, base + size, name))

def mod_of(addr):
    for base, size, name in mods:
        if base <= addr < base + size:
            return os.path.basename(name), addr - base
    return None

# 异常线程
_, rva = streams[6]
tid = struct.unpack_from("<I", data, rva)[0]
code, flags, _rec, addr, nparam = struct.unpack_from("<IIQQI", data, rva + 8)
print("\n崩溃线程 TID %d | 异常 0x%08X @ %s" % (tid, code, mod_of(addr)))

# 所有线程，扫各自栈上落在「我们模块」里的地址
_, rva = streams[3]
n = struct.unpack_from("<I", data, rva)[0]
off = rva + 4
print("\n=== 各线程栈上出现的 NetEaseRadio / ViceHook / Kerosene 地址 ===")
any_hit = False
for _ in range(n):
    t_tid, susp, pcls, prio, teb, stk_start, stk_size, stk_rva, c_size, c_rva = \
        struct.unpack_from("<IIIIQQIIII", data, off)
    off += 48
    if stk_size == 0 or stk_size > 8 * 1024 * 1024:
        continue
    stack = data[stk_rva: stk_rva + stk_size]
    hits = []
    for i in range(0, len(stack) - 8, 8):
        val = struct.unpack_from("<Q", stack, i)[0]
        m = mod_of(val)
        if m and any(k.lower() in m[0].lower() for k in ("NetEaseRadio", "ViceHook", "Kerosene")):
            hits.append((i, val, m))
    if hits:
        any_hit = True
        print("  线程 %d%s：" % (t_tid, "  <== 崩溃线程" if t_tid == tid else ""))
        for i, val, m in hits[:12]:
            print("     [sp+0x%04X] 0x%016X  %s+0x%X" % (i, val, m[0], m[1]))
if not any_hit:
    print("  （没有任何线程的栈上出现我们的模块）")
