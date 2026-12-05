# Analiza los volcados ZDUMP/ZV del log (INI zdump=1): python3 pc/tools/zdump_analyze.py <fotograma> <recvx.log>
# Busca pares de draws pequenos que se solapan de verdad y mide la diferencia de Z de la GS (unidades Z16) en el solape.
import re,sys
L=sys.argv[2]
fr=sys.argv[1]
draws=[];cur=None
hdr=re.compile(r'ZDUMP f=(\d+) #(\d+) ss=(\d) topo=(0x\w+) n=(\d+) tex=(\d+) blend=(\d) dw=(\d) bbox=\(([-\d.]+),([-\d.]+)\)-\(([-\d.]+),([-\d.]+)\) sz=\[([-\d.]+)\.\.([-\d.]+)\]')
zv=re.compile(r'\s+ZV(\d+) x=([-\d.]+) y=([-\d.]+) q=(\S+) sz=([-\d.]+)')
for line in open(L,errors='replace'):
    m=hdr.match(line)
    if m:
        if m.group(1)!=fr: cur=None; continue
        g=m.groups(); cur=dict(seq=int(g[1]),topo=g[3],n=int(g[4]),tex=int(g[5]),blend=int(g[6]),bb=tuple(map(float,g[8:12])),smin=float(g[12]),smax=float(g[13]),v=[])
        draws.append(cur); continue
    m=zv.match(line)
    if m and cur is not None: cur['v'].append((float(m.group(2)),float(m.group(3)),float(m.group(4)),float(m.group(5))))
print(len(draws),'draws')
def ov(a,b):
    return not(a[2]<b[0] or b[2]<a[0] or a[3]<b[1] or b[3]<a[1])
res=[]
for s in draws:
    if not s['v']: continue
    for d in draws:
        if d is s or d['blend']: continue
        if not ov(s['bb'],d['bb']): continue
        gap=max(s['smin']-d['smax'], d['smin']-s['smax'])  # <0 => ranges overlap
        if gap<2.0 and d['seq']!=s['seq'] and (d['bb'][2]-d['bb'][0])*(d['bb'][3]-d['bb'][1])>=1.0:
            res.append((gap,s['seq'],d['seq'],s['n'],d['n'],s['tex'],d['tex'],s['bb'],s['smin'],s['smax'],d['smin'],d['smax']))
res.sort(key=lambda r:(r[0]))
print(len(res),'candidate pairs')
for r in res[:25]: print('gap=%.3f small#%d vs #%d n=%d/%d tex=%d/%d bbox=%s s=[%.3f..%.3f] d=[%.3f..%.3f]'%r)
print('--- coplanar-ish small pairs')
sm=[d for d in draws if d['v']]
out=[]
for i,a in enumerate(sm):
    for b in sm[i+1:]:
        if not ov(a['bb'],b['bb']): continue
        dmin=abs(a['smin']-b['smin']); dmax=abs(a['smax']-b['smax'])
        if dmin<3 and dmax<3:
            iw=min(a['bb'][2],b['bb'][2])-max(a['bb'][0],b['bb'][0]); ih=min(a['bb'][3],b['bb'][3])-max(a['bb'][1],b['bb'][1])
            out.append((dmin+dmax,a['seq'],b['seq'],a['n'],b['n'],a['tex'],b['tex'],iw*ih,a['bb'],a['smin'],a['smax'],b['smin'],b['smax']))
out.sort()
print(len(out))
for r in out[:20]: print('d=%.3f #%d #%d n=%d/%d tex=%d/%d ovl=%.0f bbox=%s a=[%.3f..%.3f] b=[%.3f..%.3f]'%r)
print('--- close-but-distinct planes (plane of b evaluated at a verts)')
def plane(v):
    (x0,y0,_,z0),(x1,y1,_,z1),(x2,y2,_,z2)=v[0],v[1],v[2]
    det=(x1-x0)*(y2-y0)-(x2-x0)*(y1-y0)
    if abs(det)<1e-3: return None
    A=((z1-z0)*(y2-y0)-(z2-z0)*(y1-y0))/det
    B=((x1-x0)*(z2-z0)-(x2-x0)*(z1-z0))/det
    return (A,B,z0-A*x0-B*y0)
cl=[]
for a in sm:
    for b in sm:
        if a is b or a['seq']>=b['seq']: continue
        if not ov(a['bb'],b['bb']): continue
        pb=plane(b['v']); pa=plane(a['v'])
        if not pb or not pa: continue
        da=[a_v[3]-(pb[0]*a_v[0]+pb[1]*a_v[1]+pb[2]) for a_v in a['v']]
        db=[b_v[3]-(pa[0]*b_v[0]+pa[1]*b_v[1]+pa[2]) for b_v in b['v']]
        m=max(max(abs(x) for x in da),max(abs(x) for x in db))
        mn=min(min(abs(x) for x in da),min(abs(x) for x in db))
        iw=min(a['bb'][2],b['bb'][2])-max(a['bb'][0],b['bb'][0]); ih=min(a['bb'][3],b['bb'][3])-max(a['bb'][1],b['bb'][1])
        if m<2.0 and iw*ih>20 and m>1e-4:
            cl.append((m,a['seq'],b['seq'],a['tex'],b['tex'],a['n'],b['n'],iw*ih,[round(x,4) for x in da],[round(x,4) for x in db],a['bb']))
cl.sort()
print(len(cl))
for r in cl[:25]: print('maxdiff=%.4f #%d vs #%d tex=%d/%d n=%d/%d ovl=%.0f da=%s db=%s bbox=%s'%r)
print('--- real overlap (sampled)')
def tris(d):
    v=d['v']; n=len(v)
    if d['topo']=='0x4': return [(v[i],v[i+1],v[i+2]) for i in range(0,n-2,3)]
    if d['topo']=='0x5': return [((v[i],v[i+1],v[i+2]) if i%2==0 else (v[i+1],v[i],v[i+2])) for i in range(n-2)]
    return []
def depth_at(t,px,py):
    (x0,y0,_,z0),(x1,y1,_,z1),(x2,y2,_,z2)=t
    det=(y1-y2)*(x0-x2)+(x2-x1)*(y0-y2)
    if abs(det)<1e-6: return None
    l0=((y1-y2)*(px-x2)+(x2-x1)*(py-y2))/det; l1=((y2-y0)*(px-x2)+(x0-x2)*(py-y2))/det; l2=1-l0-l1
    if min(l0,l1,l2)<0: return None
    return l0*z0+l1*z1+l2*z2
real=[]
for ia,a in enumerate(sm):
    ta=tris(a)
    for b in sm[ia+1:]:
        if not ov(a['bb'],b['bb']): continue
        tb=tris(b)
        x0=max(a['bb'][0],b['bb'][0]);x1=min(a['bb'][2],b['bb'][2]);y0=max(a['bb'][1],b['bb'][1]);y1=min(a['bb'][3],b['bb'][3])
        diffs=[]
        N=12
        for i in range(N):
            for j in range(N):
                px=x0+(x1-x0)*(i+.5)/N; py=y0+(y1-y0)*(j+.5)/N
                za=next((z for t in ta for z in [depth_at(t,px,py)] if z is not None),None)
                zb=next((z for t in tb for z in [depth_at(t,px,py)] if z is not None),None)
                if za is not None and zb is not None: diffs.append(zb-za)
        if len(diffs)>=6:
            real.append((max(abs(d) for d in diffs),min(diffs),max(diffs),len(diffs),a['seq'],b['seq'],a['tex'],b['tex'],a['n'],b['n'],a['bb']))
real.sort()
print(len(real))
for r in real[:30]: print('absmax=%.4f diff=[%.4f..%.4f] samples=%d #%d(a) vs #%d(b) tex=%d/%d n=%d/%d bboxA=%s'%r)
