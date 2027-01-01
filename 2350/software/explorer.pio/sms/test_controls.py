"""MSX PPI keyboard rows and joystick port 1 for the Z80 tests."""
class Controls:
    def reset(self,raw,keys):
        self.raw = raw
        self.row = 0xb3
        self.events = []
        self.rows = {
            8:255 ^ sum(1<<bit for i,bit in enumerate((5,6,4,7,0)) if keys&(1<<i)),
            6:253 if keys&32 else 255,
        }

    def read(self,port):
        port &= 255
        self.events.append(port)
        if port==0xaa:
            return self.row
        if port==0xa9:
            return self.rows[self.row&15]
        assert port==0xa2
        return self.raw

    def write(self,port,v):
        self.events.append((port&255,v))
        self.row = v

    def check(self):
        assert self.events==[170,(170,0xb8),169,(170,0xb6),169,(170,0xb3),162], self.events
