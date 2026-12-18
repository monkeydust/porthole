import struct, sys, re
PAGE=4096
d=open(sys.argv[1],'rb').read()[0x9000:0xF000]
ns_idx=None; chunks={}
for p in range(0,len(d),PAGE):
    pg=d[p:p+PAGE]
    if struct.unpack_from('<I',pg,0)[0]==0xFFFFFFFF: continue
    bm=pg[32:64]; i=0
    while i<126:
        st=(bm[i//4]>>((i%4)*2))&3
        if st!=2: i+=1; continue
        e=pg[64+i*32:64+(i+1)*32]; ns,typ,span,ch=e[0],e[1],e[2],e[3]
        key=e[8:24].split(b'\0')[0]
        if ns==0 and key==b'radar_cfg': ns_idx=e[24]
        if typ==0x42 and key==b'settings':
            ln=struct.unpack_from('<H',e,24)[0]
            chunks[(ns,ch)]=pg[64+(i+1)*32:64+(i+1)*32+ln]
        i+=max(span,1)
blob=b''.join(v for k,v in sorted(chunks.items()) if k[0]==ns_idx)
print('settings blob len',len(blob),'header bytes',blob[:8].hex())
# printable runs: show offset, length, and a masked preview (first 2 chars only)
for m in re.finditer(rb'[\x20-\x7e]{3,}',blob):
    s=m.group().decode()
    show = s if s.startswith(('radar','time.','http','Europe')) else s[:2]+'*'*(len(s)-2)
    print('off=%4d len=%2d %s'%(m.start(),len(s),show))
