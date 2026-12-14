"""Run with DigiEmu on PYTHONPATH and a fwcheck output directory as argv[1]."""
import math, os, struct, sys
from pathlib import Path
from emu import bootstrap
from emu.session import Session
from unicorn import UC_HOOK_CODE
from unicorn.m68k_const import UC_M68K_REG_A2, UC_M68K_REG_D3, UC_M68K_REG_D0

folder, = (Path(sys.argv[1]).resolve()/'work/build').glob('dn1-*')
syx, = folder.glob('*.syx')
snap, = (folder/'snapshots').rglob('gui.snap')
os.environ.update(bootstrap.FirmwarePaths(str(folder),syx.name,str(folder/'devices')).env())
s = Session(str(snap),syx=str(syx),ddr=128*1024*1024,hle=False,strict={})
bus = 0x80001a18
peak = 1<<26
phase = 0
def before(u,a,n,_):
    global phase, records, expected
    records = u.reg_read(UC_M68K_REG_A2)
    pcm = struct.pack('>32i',*(round(peak*math.sin(math.tau*(phase+i)/48)) for i in range(32)))
    phase += 32
    u.mem_write(bus,pcm*8)
    expected = []
    for v in range(8):
        hp,lp = (v//2)%2,v%2
        knobs = (14,0,127,64,0,64,0,0,hp,lp,target) if v<6 else (0,127,0,64,0,64,0,0,0,127 if v==6 else 0,0)
        data = struct.pack('>11H',*(x<<8 for x in knobs))
        u.mem_write(records+106*v+0x44,data)
        expected.append(data)
def measure(out):
    for v in range(8):
        out[v].extend(struct.unpack('>32i',s.m.peek(bus+128*v,128)))
def middle(u,a,n,_):
    measure(pre)
def dispatch(u,a,n,_):
    v = u.reg_read(UC_M68K_REG_D0)>>7
    p = u.reg_read(UC_M68K_REG_D3)
    assert p == records+106*v+0x44,(hex(p),hex(records))
    assert u.mem_read(p,22)==expected[v],(v,u.mem_read(p,22).hex(),expected[v].hex())
def end(u,a,n,_):
    measure(post)
def levels(out):
    return [round(10*math.log10(max(1,sum(x*x for x in d[-960:]))*2/(960*peak**2)),2) for d in out]
try:
    for a,fn in [(0x40078088,before),(0x4007808e,middle),(0x400780ba,dispatch),(0x400780d6,end)]:
        s.m.uc.hook_add(UC_HOOK_CODE,fn,begin=a,end=a)
    s.m.uc.ctl_flush_tb()
    for target in range(4):
        pre,post = [[[] for _ in range(8)] for _ in range(2)]
        s.run_ms(75)
        assert len(post[0])>=960,s.halted
        print(target,levels(pre),levels(post),flush=True)
        assert abs(levels(post)[6]+12.04)<0.5
        if '--baseline' in sys.argv:
            assert all(x < -40 for x in levels(pre)[:6])
        else:
            assert all(abs(x)<0.5 for x in levels(pre)[:6])
            assert all(abs(x+12.04)<0.5 for x in levels(post)[:6])
            assert levels(pre)[7]<-15 and abs(levels(pre)[6])<0.5
finally:
    s.close()
