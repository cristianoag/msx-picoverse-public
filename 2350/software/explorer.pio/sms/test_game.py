"""Optional local test. No game bytes are saved or bundled with the firmware."""
import ctypes as c
from hashlib import sha1
from pathlib import Path
import sys
from build import root, out

sys.path.insert(0,str(root/"build/z80lib"))
import z80
from test_controls import Controls

game = Path(sys.argv[1])
data = game.read_bytes()
alex = sha1(data).hexdigest()=="8cecf8ed0f765163b2657be1b0a3ce2a9cb767f4"
assert alex or sha1(data).hexdigest()=="cba75b0d54df3c9a8e399851a05c194c7a05fbfe", "Different revision"
start,end,entry,held = (0x367,0x3c4,0x367,0xc006) if alex else (0x411,0x44c,0x19e7,0xc800)
lib = c.CDLL(str(out/"model.dll"))
lib.boot.argtypes = (c.c_void_p,c.c_uint32)
lib.poke.restype = None

# A different revision may get a generic operand edit, never the exact patch.
other = bytearray(data)
other[0x10000] ^= 1
other = bytes(other)
assert lib.boot(other,len(other))
assert bytes(lib.peek(i) for i in range(start,start+8)) == other[start:start+8]

for label,src in (("SD",c.create_string_buffer(data)),("flash",data)):
    assert lib.boot(src,len(data))
    page = bytes(lib.peek(i) for i in range(0x4000))
    assert page[:start]==data[:start] and page[end:]==data[end:0x4000]
    m = z80.Z80Machine()
    m.mark_addrs(0,65536,m.READ_MARK|m.WRITE_MARK)
    m.set_read_callback(lib.peek)
    m.set_write_callback(lib.poke)
    m.set_breakpoint(0x2000)
    pad = Controls()
    def read(port):
        return pad.read(port)
    def write(port,value):
        pad.write(port,value)
    m.set_input_callback(read)
    m.set_output_callback(write)
    for raw,keys in [(v,0) for v in range(256)] + [(255,k) for k in range(64)] + [(0xee,34)]:
        # Execute the game input path, including its own edge detector.
        active = (~raw | keys)&63
        for previous in (0,active,0x15):
            pad.reset(raw,keys)
            if alex:
                lib.poke(0xc005,int(previous!=0))
            lib.poke(held,previous)
            lib.poke(held+1,255)
            lib.poke(0xdfe0,0)
            lib.poke(0xdfe1,0x20)
            m.sp, m.pc = 0xdfe0,entry
            for _ in range(3):
                m.run()
                if m.pc==0x2000:
                    break
            assert m.pc==0x2000 and m.sp==0xdfe2
            pad.check()
            assert lib.peek(held)==active
            assert lib.peek(held+1)==(active & ~previous)
    assert c.string_at(src,len(data))==data
    print("PASS",game.stem,label,"all 256 AY bytes, 64 keyboard states, mixed input, pressed/held transitions and full return")
assert game.read_bytes()==data
