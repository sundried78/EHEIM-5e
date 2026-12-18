import struct,sys
b=open(sys.argv[1],'rb').read()
o=0x1000; n=b[o+1]; entry=struct.unpack_from('<I',b,o+4)[0]; p=o+8; segs=[]
for _ in range(n):
    a,l=struct.unpack_from('<II',b,p); segs.append((a,b[p+8:p+8+l])); p+=8+l
segs=[s for s in segs]
hdr=52; ph=32*len(segs); off=(hdr+ph+15)&~15
out=bytearray(); phs=b''; pos=off
for a,d in segs:
    fl=5 if a>=0x40000000 else 6
    phs+=struct.pack('<8I',1,pos,a,a,len(d),len(d),fl,4); out+=d; pos+=len(d)
    print(hex(a),len(d))
eh=b'\x7fELF'+bytes([1,1,1])+b'\0'*9+struct.pack('<HHIIIIIHHHHHH',2,94,1,entry,52,0,0x300,52,32,len(segs),40,0,0)
open(sys.argv[2],'wb').write((eh+phs).ljust(off,b'\0')+out)
