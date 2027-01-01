"""Execute the assembled client. Model slot selection at each memory cycle."""
from build import assemble, root, out
import sys
sys.path.insert(0,str(root/"build/z80lib"))
import z80

class Neos:
    def __init__(self, fault=""):
        self.fault = fault
        self.committed = False
        self.reset()

    def reset(self):
        self.index = self.last = self.time = 0
        self.ready = False
        self.reply = 255

    def access(self, value=None, ms=0):
        if self.committed:
            return 255
        if ms-self.time >= (500 if self.index == 12 else 100):
            self.reset()
        self.time = ms
        if value is None:
            if self.fault == "missing":
                return 255
            if self.fault == "echo":
                return self.last
            if self.index == 12:
                if self.fault == "busy":
                    return 0
                if self.fault == "failed":
                    return 224
                if self.ready or self.fault == "immediate":
                    self.ready = True
                    return 165
                self.ready = True
                return 0
            return self.reply
        self.last = value
        seq = b'NEOS\x02'+bytes(range(16,22))+b' '
        if self.index < len(seq) and value == seq[self.index]:
            self.index += 1
            if 6 <= self.index <= 11:
                self.reply = b'NEOS\x02\x03'[self.index-6]
                if self.index == 10 and self.fault == "version":
                    self.reply = 1
                if self.index == 11 and self.fault == "caps":
                    self.reply = 1
        elif self.ready and value == 165:
            self.committed = True
        else:
            self.reset()

code = assemble("launch",0xb900,0x1e7)
def run(fault="",slot=1,gen=1):
    m = z80.Z80Machine()
    neo = Neos(fault)
    slots = 0xc0 | slot*20
    m.pc, m.sp = 0xb900, 0xe000
    m.memory[0xe001] = 0x41
    m.memory[0xe003] = 0xc1
    m.memory[0xc118] = 0x55
    m.memory[0x9f] = m.memory[0xa2] = 0xc9
    m.memory[0x180] = 0xc9
    m.a = 13
    m.memory[0x2d] = gen
    m.memory[0xfcc1+slot] = 128 if fault=="expanded" else 0
    m.memory[0xbff8] = int(fault!="stage")
    trace, fetch, io = [], [], []
    armed = False
    def read(addr):
        nonlocal armed
        if 0xb900 <= addr <= 0xbae6:
            assert (slots>>4)&3 == slot
            if addr >= 0xbad0:
                fetch.append((slots,addr,code[addr-0xb900]))
            armed = addr == 0xbae6
            return code[addr-0xb900]
        if armed:
            assert addr == 0 and slots == slot*85 and neo.committed
            fetch.append((slots,0,0xf3))
            return 0xf3
        return m.memory[addr]
    def inp(port):
        p = port & 255
        if p == 168:
            return slots
        if p == 108:
            v = neo.access()
            trace.extend(["R","%02X"%v])
            return v
        return 255
    def output(port,v):
        nonlocal slots
        p = port & 255
        io.append((p,v))
        if p == 168:
            assert neo.committed
            slots = v
        if p == 108:
            trace.extend(["W","%02X"%v])
            neo.access(v)
    m.mark_addrs(0,65536,m.READ_MARK)
    m.set_read_callback(read)
    m.set_input_callback(inp)
    m.set_output_callback(output)
    m.set_breakpoint(1)
    m.set_breakpoint(0x4100)
    for _ in range(40):
        m.run()
        if m.pc in (1,0x4100):
            break
    if fault in ("","immediate"):
        assert m.pc == 1 and m.sp == 0xdff0 and not m.iff1 and neo.committed
        assert [a for _,a,_ in fetch] == list(range(0xbad0,0xbae7))+[0]
        assert (0x99,0x8f) in io if gen else (0x99,0x8f) not in io
        if not fault:
            fixture = (root/"sms/expected.txt").read_text().split()
            assert trace == fixture[:2]+sum((["W",v] for v in fixture[2:6]),[])+fixture[6:]
            (out/"simulated.txt").write_text(" ".join(trace)+"\n"+"".join(
                f"A8={s:02X} {a:04X} {v:02X}\n" for s,a,v in fetch))
    else:
        assert m.pc == 0x4100 and not neo.committed and slots == 0xc0 | slot*20
        assert m.sp==0xe002 and m.memory[0xc118]==0x55
        message = bytes(m.memory[0xc100:0xc118]).split(b"\0")[0]
        expected = b"NEO9990 not detected!" if fault in ("missing","echo") else b"Check SMS, slot or NEOS"
        assert message==expected and len(message)<24, (fault,message)
        if fault in ("expanded","stage"):
            assert not trace
        else:
            assert trace[-2:] == ["W","00"] and m.iff1
            assert all(p==108 for p,_ in io)
            if fault=="busy":
                assert trace.count("R")==10006

for f in ("","immediate","missing","echo","version","caps","failed","busy","expanded","stage"):
    run(f)
run("immediate",2,0)
run("immediate",2,3)
for prefix in (b"NEOS\x02", b"NEOS\x02"+bytes(range(16,22)), b"NEOS\x02"+bytes(range(16,22))+b" "):
    for command in (0,165,99):
        n = Neos()
        for v in prefix:
            n.access(v)
        n.access(command)
        assert not n.committed and n.index==0
for deadline in (100,500):
    n = Neos()
    for v in b'NEOS\x02'+bytes(range(16,22)):
        n.access(v)
    assert n.access()==n.access()==3
    if deadline==500:
        n.access(32)
    assert n.access(ms=deadline)==255
    n.access(165)
    assert not n.committed
print("PASS Z80 handoff, NEOS trace and failure paths")
