"""Offline evidence for SMS joystick profiles. Never write ROM contents."""
from build import root,out
from pathlib import Path
import sys,hashlib,csv
sys.path.insert(0,str(root/"build/z80lib"))
import z80

def trace(rom,frames=1500,constant_status=False,keyboard=False,register=False,pad=None):
    m=z80.Z80Machine()
    banks=[0,1,2]
    pages=[None]*3
    control=0
    hits={}
    conflict=False
    row=0xf0
    tick=0
    def select(slot):
        base=((banks[slot]+((-control&3)*8))*16384)%len(rom)
        if pages[slot]!=base:
            pages[slot]=base
            data=rom[base:base+16384]
            if len(data)==8192:
                data*=2
            m.set_memory_block(slot*16384,data)
            if slot==0:
                m.set_memory_block(0,rom[:1024])
    for slot in range(3):
        select(slot)
    m.set_memory_block(0xfffc,bytes([0,0,1,2]))
    def write(addr,v):
        nonlocal control
        if addr<0xc000:
            return
        m.memory[addr]=v
        m.memory[addr^0x2000]=v
        if addr==0xfffc:
            control=v
            for slot in range(3):
                select(slot)
        elif addr>0xfffc:
            banks[addr-0xfffd]=v
            select(addr-0xfffd)
    def output(port,v):
        nonlocal conflict,row
        if keyboard and port&255==0xaa:
            row=v
            return
        if port&255 in (0xa0,0xa1,0xaa,0xab):
            conflict=True
    def inp(port):
        nonlocal tick,vblank
        p=port&255
        if keyboard and p==0xaa:
            return row
        if p in (0xdc,0xc0,0xa2):
            pc=m.pc-2
            if 0<=pc<0xbfff and not (control&8 and pc>=0x8000):
                pos=pc if pc<1024 else pages[pc>>14]+(pc&min(len(rom)-1,16383))
                code=rom[pos:pos+2]
                if (code==bytes([219,p]) or (register and p==162 and code==b"\xed\x78")) and bytes(m.memory[pc:pc+2])==code:
                    hits.setdefault(pos,set()).add(frame)
            if pad is not None:
                return pad(frame) if p==0xa2 else 255
            return 255 if frame%8<4 else 239
        if p==0xbf:
            status,vblank=vblank,0
            return 128 if constant_status else status
        if p in (0x7e,0x7f):
            tick=(tick+1)%256
            return tick
        return 255
    m.mark_addrs(0,0xc000,m.WRITE_MARK)
    m.mark_addrs(0xfffc,4,m.WRITE_MARK)
    m.set_write_callback(write)
    m.set_input_callback(inp)
    m.set_output_callback(output)
    for frame in range(frames):
        vblank=128
        if frame:
            m.on_handle_active_int()
        m.ticks_to_stop=59736
        m.run()
        if conflict or (pad is None and frame>12 and any(len(x)>=6 for x in hits.values())):
            break
    return conflict,{k:len(v) for k,v in sorted(hits.items())}

def observe(rom,keyboard,register):
    # Two VDP approximations. Keep the maximum distinct frame count,
    # never sum duplicate observations from two starts.
    conflict,hits=trace(rom,90,True,keyboard,register)
    if not conflict and max(hits.values(),default=0)<3:
        conflict,more=trace(rom,keyboard=keyboard,register=register)
        for pos,count in more.items():
            hits[pos]=max(hits.get(pos,0),count)
    return conflict,hits

def scan(folder):
    import ctypes as c
    from gen_smsjoydb import profiles
    with profiles.open(encoding="ascii") as stream:
        modes={r["sha1"]:r["mode"] for r in csv.DictReader(stream)}
    lib=c.CDLL(str(out/"model.dll"))
    lib.boot.argtypes=(c.c_void_p,c.c_uint32)
    lib.staged.restype=c.c_void_p
    results={}
    with (out/"joystick-traces.csv").open("w",newline="",encoding="utf8") as stream:
        writer=csv.writer(stream)
        writer.writerow(("file","sha1","classification","A2 offsets","unpatched DC/C0 offsets"))
        for f in sorted(folder.rglob("*")):
            if f.suffix.lower()!=".sms" or not f.is_file(): continue
            data=f.read_bytes()
            rom=data[len(data)%8192:]
            digest=hashlib.sha1(rom).hexdigest()
            if not lib.boot(data,len(data)):
                writer.writerow((f.relative_to(folder),hashlib.sha1(data).hexdigest(),"rejected","",""))
                continue
            if digest not in results:
                staged=c.string_at(lib.staged(),len(rom))
                mode=modes.get(digest)
                register=mode in ("c","bc","loop")
                conflict,hits=observe(staged,mode in ("alex","aleste"),register)
                patched=[i for i,n in hits.items() if n>=3 and
                         ((staged[i+1]==162 and rom[i+1]!=162) or
                          (register and staged[i:i+2]==b"\xed\x78"))]
                missed=[i for i,n in hits.items() if n>=3 and staged[i+1] in (192,220)]
                kind="I/O conflict" if conflict else "observed" if patched else "unconfirmed"
                results[digest]=(kind," ".join(f"{i:X}" for i in patched)," ".join(f"{i:X}" for i in missed))
                if len(results)%50==0:print(len(results),"traced",flush=True)
            writer.writerow((f.relative_to(folder),digest,*results[digest]))

if __name__=="__main__":
    scan(Path(sys.argv[1]))
