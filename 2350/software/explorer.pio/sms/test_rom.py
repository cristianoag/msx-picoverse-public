"""Execute the diagnostics against the firmware map with modeled VDP/AY ports."""
from build import out, root
import ctypes as c
import sys
from time import perf_counter_ns
sys.path.insert(0,str(root/"build/z80lib"))
import z80
from test_controls import Controls

lib = c.CDLL(str(out/"model.dll"))
lib.boot.argtypes = (c.c_void_p,c.c_uint32)
lib.poke.restype = None

def run(name,storage):
    data = (out/(name+".sms")).read_bytes()
    backing = c.create_string_buffer(data) if storage=="SD" else data
    assert lib.boot(backing,len(data))
    if name=="banks":
        start = perf_counter_ns()
        for i in range(50000):
            lib.poke(0xffff,i&3)
            assert lib.peek(0x8400)==0xa0+(i&3)
        print(storage,"host ns/switch+read including ctypes:",(perf_counter_ns()-start)//50000)
        assert lib.boot(backing,len(data))
    m = z80.Z80Machine()
    m.mark_addrs(0,65536,m.READ_MARK|m.WRITE_MARK)
    m.set_read_callback(lib.peek)
    m.set_write_callback(lib.poke)
    writes = []
    reads = []
    pad = Controls()
    def inp(port):
        reads.append(port&255)
        return 128 if port&255==191 else pad.read(port)
    def output(port,v):
        if port&255==0xaa:
            pad.write(port,v)
        writes.append((port&255,v))
    m.set_input_callback(inp)
    m.set_output_callback(output)
    def until_halt():
        for _ in range(12):
            m.run()
            if m.halted:
                return
        raise AssertionError(hex(m.pc))
    until_halt()
    if name=="banks":
        assert lib.peek(0xc000)==0x94 and writes==[(127,142),(127,15),(127,148)]
    else:
        assert writes[:2]==[(191,4),(191,128)]
        assert writes[-2:]==[(191,224),(191,129)]
        assert [(p,v) for p,v in writes if p in (126,127)]==[(126,142),(127,15),(127,148)]
        for frame in range(1,20):
            joy = {1:0xef,2:0xdf,3:0xfe}.get(frame,255)
            pad.reset(joy,{4:2,5:16,6:32}.get(frame,0))
            start=len(writes)
            assert m.on_handle_active_int()
            until_halt()
            assert lib.peek(0xc000)==frame and reads[-5:]==[191,170,169,169,162]
            pad.check()
            draw=[v for p,v in writes[start:] if p==190]
            assert draw[0]==(87 if frame==3 else 88)
            assert draw[1]==100+frame
            assert draw[2]=={1:1,2:2,5:1,6:2}.get(frame,3)
            assert draw[3:]==[4+frame//16,0,4+frame%16,0]
        assert (127,159) in writes
    (out/(name+"-"+storage+".trace")).write_text("".join(
        f"W {p:02X} {v:02X}\n" for p,v in writes))
    print("PASS",storage,"buffer",name)
for storage in ("SD","flash"):
    for name in ("diagnostic","banks"):
        run(name,storage)
