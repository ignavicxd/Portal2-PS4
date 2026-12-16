import struct, sys, os, re
def read_cstr(f):
    b=bytearray()
    while True:
        c=f.read(1)
        if c in (b'\0',b''): return b.decode('utf-8','replace')
        b+=c
def entries(dirpath):
    with open(dirpath,'rb') as f:
        sig,ver,tree=struct.unpack('<III',f.read(12))
        if ver==2: f.read(16)
        hdr=f.tell()
        while True:
            ext=read_cstr(f)
            if not ext: break
            while True:
                d=read_cstr(f)
                if not d: break
                while True:
                    n=read_cstr(f)
                    if not n: break
                    crc,pre,arc,off,ln,term=struct.unpack('<IHHIIH',f.read(18))
                    predata=f.read(pre)
                    p=(d+'/' if d.strip()!='' else '')+n+'.'+ext
                    yield p,arc,off,ln,predata,hdr+tree
def extract(dirpath, want, out):
    base=dirpath[:-len('_dir.vpk')]
    for p,arc,off,ln,pre,end in entries(dirpath):
        if p==want:
            data=pre
            if ln:
                if arc==0x7fff:
                    with open(dirpath,'rb') as f: f.seek(end+off); data+=f.read(ln)
                else:
                    with open('%s_%03d.vpk'%(base,arc),'rb') as f: f.seek(off); data+=f.read(ln)
            os.makedirs(os.path.dirname(out) or '.',exist_ok=True)
            open(out,'wb').write(data); return True
    return False
if __name__=='__main__':
    if sys.argv[1]=='ls':
        rx=re.compile(sys.argv[3],re.I)
        for p,arc,off,ln,pre,end in entries(sys.argv[2]):
            if rx.search(p): print(p, len(pre)+ln)
    else:
        print(extract(sys.argv[2],sys.argv[3],sys.argv[4]))
