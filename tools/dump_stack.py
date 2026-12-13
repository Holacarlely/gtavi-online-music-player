"""最小 minidump 解析：取出崩溃线程的上下文与栈，扫描其中的返回地址并映射到模块。

不依赖 cdb/windbg，只读文件格式。用途是回答「崩溃那一刻调用栈上有谁」。
"""
import struct, sys, os

path = sys.argv[1]
f = open(path, "rb")
data = f.read()
f.close()

if data[:4] != b"MDMP":
    sys.exit("不是 minidump")

nstreams, dir_rva = struct.unpack_from("<II", data, 8)

streams = {}
for i in range(nstreams):
    stype, size, rva = struct.unpack_from("<III", data, dir_rva + i * 12)
    streams[stype] = (size, rva)

THREAD_LIST, MODULE_LIST, EXCEPTION = 3, 4, 6

# ---- 模块 ----
mods = []
if MODULE_LIST in streams:
    _, rva = streams[MODULE_LIST]
    n = struct.unpack_from("<I", data, rva)[0]
    off = rva + 4
    for _ in range(n):
        base, size_img, _chk, _ts, name_rva = struct.unpack_from("<QIIII", data, off)
        nlen = struct.unpack_from("<I", data, name_rva)[0]
        name = data[name_rva + 4: name_rva + 4 + nlen].decode("utf-16-le", "ignore")
        mods.append((base, size_img, name))
        off += 108
mods.sort()

def mod_of(addr):
    for base, size, name in mods:
        if base <= addr < base + size:
            return os.path.basename(name), addr - base
    return None

# ---- 异常 ----
if EXCEPTION in streams:
    _, rva = streams[EXCEPTION]
    tid = struct.unpack_from("<I", data, rva)[0]
    code, flags, _rec, addr, nparam = struct.unpack_from("<IIQQI", data, rva + 8)
    print("崩溃线程 TID :", tid)
    print("异常代码     : 0x%08X" % code)
    print("异常地址     : 0x%016X -> %s" % (addr, mod_of(addr)))
    tctx_size, tctx_rva = struct.unpack_from("<II", data, rva + 8 + 4 + 4 + 8 + 8 + 4 + 4 + 15 * 8)
else:
    sys.exit("没有异常流")

# ---- 线程 ----
if THREAD_LIST not in streams:
    sys.exit("没有线程流")
_, rva = streams[THREAD_LIST]
n = struct.unpack_from("<I", data, rva)[0]
off = rva + 4
target = None
for _ in range(n):
    t_tid, susp, pcls, prio, teb, stk_start, stk_size, stk_rva, c_size, c_rva = \
        struct.unpack_from("<IIIIQQIIII", data, off)
    if t_tid == tid:
        target = (stk_start, stk_size, stk_rva, c_size, c_rva)
    off += 48

if not target:
    sys.exit("没找到崩溃线程")

stk_start, stk_size, stk_rva, c_size, c_rva = target

# AMD64 CONTEXT 关键偏移
RSP_OFF, RIP_OFF = 0x98, 0xF8
ctx = data[c_rva: c_rva + c_size]
rsp = struct.unpack_from("<Q", ctx, RSP_OFF)[0]
rip = struct.unpack_from("<Q", ctx, RIP_OFF)[0]
print("RIP          : 0x%016X -> %s" % (rip, mod_of(rip)))
print("RSP          : 0x%016X" % rsp)
print("栈范围       : 0x%016X + %d 字节" % (stk_start, stk_size))
print()

# ---- 栈扫描：从 RSP 往上（地址递增 = 越外层调用） ----
stack = data[stk_rva: stk_rva + stk_size]
lo = max(0, rsp - stk_start)
print("栈上可识别的返回地址（由内向外）：")
seen = 0
addr = (rsp + 7) & ~7
while addr < stk_start + stk_size and seen < 40:
    idx = addr - stk_start
    if idx + 8 > len(stack):
        break
    val = struct.unpack_from("<Q", stack, idx)[0]
    m = mod_of(val)
    if m:
        print("  [rsp+0x%04X] 0x%016X  %s+0x%X" % (addr - rsp, val, m[0], m[1]))
        seen += 1
    addr += 8
