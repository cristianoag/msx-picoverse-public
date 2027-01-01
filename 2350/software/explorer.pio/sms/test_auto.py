"""Execute automatically rewritten instructions, including the displaced operation."""
from build import out, root
from test_controls import Controls
import ctypes as c
import sys
sys.path.insert(0,str(root/"build/z80lib"))
import z80

lib = c.CDLL(str(out/"model.dll"))
lib.boot.argtypes = (c.c_void_p,c.c_uint32)
lib.poke.restype = None

def stage(code,start="31 f0 df c3 00 04",fill=255,size=32768):
    rom = bytearray([fill])*size
    entry = bytes.fromhex(start)
    rom[:len(entry)] = entry
    rom[32:37] = bytes.fromhex("db dc 2f e6 3f")
    data = bytes.fromhex(code)
    rom[1024:1024+len(data)] = data
    original = bytes(rom)
    assert lib.boot(original,size)
    page = bytes(lib.peek(i) for i in range(min(size,32768)))
    assert bytes(rom)==original and page[32:37]==original[32:37]
    return original[:len(page)],page

for code in ("db dc c9", "db dd e6 3f c9", "db dc e6 80 c9",
             "21 db dc 2f e6 3f c9", "dd cb db dc 2f e6 3f c9",
             "ed 43 db dc e6 3f c9", "18 04 db dc e6 3f c9",
             "20 01 db dc e6 3f c9", "d3 a0 db dc e6 3f c9",
             "e9 db dc e6 3f c9", "c9 db dc e6 3f c9"):
    before,after = stage(code)
    assert before==after,code

for code in ("db c0 2f 5f e6 3f c9", "db dc 2f 5f e6 3f c9", "db dc f6 c0 c9", "db dc cb 67 28 00 c9",
             "db dc c3 05 04 21 06 c0 2f 4f ae 71 23 a1 77 c9",
             "db dc 47 cd 07 04 c9 2f e6 3f c9"):
    before,after = stage(code)
    assert after==before[:1025]+b"\xa2"+before[1026:],code

for size in (8192,32768,262144):
    before,after = stage("db dc e6 3f db dc 2f e6 01 c9",fill=0,size=size)
    assert after==before[:1025]+b"\xa2"+before[1026:1029]+b"\xa2"+before[1030:]

pad = Controls()
for invert in (False,True):
    before,after = stage("db dc "+("2f " if invert else "")+"e6 3f 76")
    assert after[1024]==0xcd
    m = z80.Z80Machine()
    m.mark_addrs(0,65536,m.READ_MARK|m.WRITE_MARK)
    m.set_read_callback(lib.peek)
    m.set_write_callback(lib.poke)
    m.set_input_callback(pad.read)
    m.set_output_callback(pad.write)
    m.set_breakpoint(1028+invert)
    for k in range(64):
        for raw in (255,0xee,0):
            pad.reset(raw,k)
            m.pc,m.bc,m.de,m.hl = 0,0x5678,0x9876,0xabcd
            for _ in range(3):
                m.run()
                if m.pc==1028+invert:
                    break
            assert m.pc==1028+invert and m.sp==0xdff0
            assert (m.bc,m.de,m.hl)==(0x5678,0x9876,0xabcd)
            assert m.a==((raw & ~k) ^ (63 if invert else 0))&63
            pad.check()
print("PASS reachable input, decoys, overlapping branches, AY-only fallback and combined controls")
