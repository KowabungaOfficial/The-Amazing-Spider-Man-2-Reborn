# Goliath scene chunk tree as The Amazing Spider-Man 2 has it: {u32 type | 0x80000000, u16 version, u16 flags, u64 size
# (payload, header excluded)}; flags & 1 = the payload is a list of child chunks. (The first game's headers are 12 bytes, with
# a u32 size and no top bit.)
import struct
HDR = 16
class Chunk:
    __slots__=('off','type','ver','flags','size','children','parent')
    def __init__(s,off,t,v,f,z,p): s.off,s.type,s.ver,s.flags,s.size,s.parent=off,t,v,f,z,p; s.children=[]
    @property
    def end(s): return s.off+HDR+s.size
    @property
    def pay(s): return s.off+HDR
def head(d,off): 
    t,v,f,z=struct.unpack_from('<IHHQ',d,off); return t&0x7fffffff,v,f,z
def make(t,ver,flags,payload): return struct.pack('<IHHQ',t|0x80000000,ver,flags,len(payload))+payload
def parse(d, off=0, end=None, parent=None):
    if end is None: end=len(d)
    res=[]
    while off+HDR<=end:
        t,v,f,z=head(d,off)
        if off+HDR+z>end: break
        c=Chunk(off,t,v,f,z,parent)
        if f&1: c.children=parse(d,off+HDR,off+HDR+z,c)
        res.append(c); off+=HDR+z
    return res
def walk(chunks):
    for c in chunks:
        yield c
        yield from walk(c.children)
