import struct, sys, numpy as np
from PIL import Image
def dxt_color(c0,c1):
    def rgb(c): return np.array([((c>>11)&31)*255//31,((c>>5)&63)*255//63,(c&31)*255//31],dtype=np.int32)
    a,b=rgb(c0),rgb(c1)
    if c0>c1: return [a,b,(2*a+b)//3,(a+2*b)//3], False
    return [a,b,(a+b)//2,np.zeros(3,np.int32)], True
def decode(data,w,h,fmt):
    out=np.zeros((max(h,4),max(w,4),4),np.uint8); p=0
    bs = 8 if fmt==13 else 16
    for by in range(0,max(h,4),4):
        for bx in range(0,max(w,4),4):
            blk=data[p:p+bs]; p+=bs
            alpha=np.full(16,255)
            if fmt==15:
                a0,a1=blk[0],blk[1]; bits=int.from_bytes(blk[2:8],'little')
                if a0>a1: pal=[a0,a1]+[((6-i)*a0+i*a1)//7 for i in range(1,7)]
                else: pal=[a0,a1]+[((4-i)*a0+i*a1)//5 for i in range(1,5)]+[0,255]
                alpha=np.array([pal[(bits>>(3*i))&7] for i in range(16)]); cb=blk[8:]
            elif fmt==14:
                bits=int.from_bytes(blk[0:8],'little'); alpha=np.array([((bits>>(4*i))&15)*17 for i in range(16)]); cb=blk[8:]
            else: cb=blk
            c0,c1,idx=struct.unpack('<HHI',cb)
            pal,punch=dxt_color(c0,c1)
            for i in range(16):
                k=(idx>>(2*i))&3; y,x=by+i//4,bx+i%4
                out[y,x,:3]=pal[k]; out[y,x,3]=0 if (fmt==13 and punch and k==3) else alpha[i]
    return out[:h,:w]
def load(path):
    d=open(path,'rb').read()
    sig,v0,v1,hs,w,h,flags,frames,first=struct.unpack('<4sIIIHHIHH',d[:28])
    fmt=struct.unpack('<i',d[52:56])[0]; mips=d[56]
    lfmt=struct.unpack('<i',d[57:61])[0]; lw,lh=d[61],d[62]
    def size(fmt,w,h):
        if fmt in (13,): return max(1,(w+3)//4)*max(1,(h+3)//4)*8
        if fmt in (14,15): return max(1,(w+3)//4)*max(1,(h+3)//4)*16
        bpp={0:4,1:4,2:3,3:3,12:4,16:4}[fmt]; return w*h*bpp
    off=hs
    if v1>=3:
        nres=struct.unpack('<I',d[68:72])[0]
        for i in range(nres):
            tag,fl,o=struct.unpack('<3sBI',d[80+i*8:88+i*8])
            if tag==b'\x30\0\0': off=o
    else:
        if lfmt!=-1: off+=size(lfmt,lw,lh)
        # skip smaller mips
    if v1<3 or True:
        # mips stored smallest first, then frames
        pos=off
        for m in range(mips-1,0,-1):
            pos+=size(fmt,max(1,w>>m),max(1,h>>m))*frames
        data=d[pos:pos+size(fmt,w,h)]
    print(path,'fmt',fmt,w,h,'mips',mips,'frames',frames,'v',v0,v1, file=sys.stderr)
    if fmt in (13,14,15): return decode(data,w,h,fmt)
    a=np.frombuffer(data,np.uint8)
    if fmt==12: a=a.reshape(h,w,4)[:,:,[2,1,0,3]]
    elif fmt==0: a=a.reshape(h,w,4)
    elif fmt==1: a=a.reshape(h,w,4)[:,:,[3,2,1,0]]
    elif fmt==16: a=a.reshape(h,w,4)[:,:,[2,1,0,3]]
    elif fmt==3: a=np.dstack([a.reshape(h,w,3)[:,:,::-1],np.full((h,w),255,np.uint8)])
    elif fmt==2: a=np.dstack([a.reshape(h,w,3),np.full((h,w),255,np.uint8)])
    return a
if __name__=='__main__':
    img=load(sys.argv[1])
    bg=Image.new('RGBA',(img.shape[1],img.shape[0]),(90,90,90,255))
    bg.alpha_composite(Image.fromarray(img,'RGBA'))
    bg.convert('RGB').save(sys.argv[2])
