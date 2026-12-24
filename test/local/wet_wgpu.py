import wgpu,numpy as np,re,struct,math
from PIL import Image
A=wgpu.gpu.request_adapter_sync(); feats=[f for f in ('float32-filterable','texture-adapter-specific-format-features') if f in A.features]
dev=A.request_device_sync(required_features=feats)
W=512
s=open('./soaked/src/main.cpp').read()
m=re.search(r'kLookDefault\[kLookCount\] = \{(.*?)\n\t\};',s,re.S)[1]; m=re.sub(r'//.*','',m); look=[float(x.rstrip('f ')) for x in m.replace('\n',' ').split(',') if x.strip()]
assert len(look)==44
yy,xx=np.mgrid[0:W,0:W]; u=(xx+.5)/W; v=(yy+.5)/W
a=(u-.05)/.9*2*math.pi; z=50+65*(.95-v)/.9; r=11+2.5*np.cos((z-72)*.12)
P=np.stack([r*1.2*np.sin(a),-r*.8*np.cos(a),z,((u>.05)&(u<.95)&(v>.05)&(v<.95))*1.],-1).astype('f4')
N=np.stack([np.sin(a),-np.cos(a),0*a,1+0*a],-1).astype('f4')
T=wgpu.TextureUsage
def tex(arr,fmt,dim='2d'):
    sh=arr.shape; size=(sh[1],sh[0],1) if dim=='2d' else (sh[2],sh[1],sh[0])
    t=dev.create_texture(size=size,format=fmt,dimension=dim,usage=T.TEXTURE_BINDING|T.COPY_DST)
    bpp=arr.nbytes//(size[0]*size[1]*size[2])
    dev.queue.write_texture({'texture':t},arr.tobytes(),{'bytes_per_row':size[0]*bpp,'rows_per_image':size[1]},size); return t.create_view()
def checker(p,q): return np.where((((xx//8)+(yy//8))&1)[...,None],np.array(p,'u1'),np.array(q,'u1')).astype('u1')
body=np.zeros((112,45,64),'f4'); body[:]=.3; body[:,:,:32]=.05
pos,nrm,vol=tex(P,'rgba32float'),tex(N,'rgba32float'),tex(body,'r32float','3d')
norm=tex(checker((128,128,255,64),(128,128,255,48)),'rgba8unorm')
samp=dev.create_sampler(address_mode_u='repeat',address_mode_v='repeat',mag_filter='linear',min_filter='linear',mipmap_filter='linear')
def buf(b,use): return dev.create_buffer_with_data(data=b,usage=use)
def pipe(n): return dev.create_compute_pipeline(layout='auto',compute={'module':dev.create_shader_module(code=open(f'/tmp/spv/{n}.spv','rb').read()),'entry_point':{'compose':'CSCompose','mip':'CSMip'}.get(n,'CSWet')})
def out(fmt): return dev.create_texture(size=(W,W,1),format=fmt,usage=T.TEXTURE_BINDING|T.STORAGE_BINDING|T.COPY_SRC)
def read(t,dt):
    b=np.dtype(dt).itemsize*4; d=dev.queue.read_texture({'texture':t},{'bytes_per_row':W*b,'rows_per_image':W},(W,W,1)); return np.frombuffer(d,dt).reshape(W,W,4)
def run(pl,b):
    items=dict(b); 
    for drop in range(20):
        try:
            g=dev.create_bind_group(layout=pl.get_bind_group_layout(0),entries=[{'binding':k,'resource':x} for k,x in items.items()]); break
        except Exception as e:
            raise
    e=dev.create_command_encoder(); c=e.begin_compute_pass(); c.set_pipeline(pl); c.set_bind_group(0,g); c.dispatch_workgroups(W//8,W//8,1); c.end(); dev.queue.submit([e.finish()])
def used(n):
    d=open(f'/tmp/spv/{n}.spv','rb').read(); w=struct.unpack('<%dI'%(len(d)//4),d); i=5; s=set()
    while i<len(w):
        op,l=w[i]&0xffff,w[i]>>16
        if op==71 and w[i+2]==33: s.add(w[i+3])
        i+=l
    return s
def row(kind,thin,amt,shade):
    R=np.zeros((32,4),'f4'); R[0]=[kind,thin,1,4646]; R[1]=[1,0,0,1 if kind==2 else 0]
    if kind==2: R[2]=[*shade,1]
    R[3:6]=np.array([1,0,1,1,.4,.8,.35,1,1.25,1,1.5,1],'f4').reshape(3,4); R[6:17]=np.array(look,'f4').reshape(11,4); R[6+9//4,9%4]=0; R[18]=[.75,.55,.45,1]; R[30,3]=2*min(1,amt*3); return R
def cb(mode,am,cut,div,gain): return buf(struct.pack('<4I8f',W,W,0,mode,am,cut,div,gain,0,0,0,0),wgpu.BufferUsage.UNIFORM)
def test(name,kind,thin,amt,pq,shade):
    src=tex(checker(*pq),'rgba8unorm'); blob=np.zeros(16,'f4'); blob[0]=blob[5]=blob[10]=.003; blob[11]=-.25
    SB=wgpu.BufferUsage.STORAGE; bb=buf(blob.tobytes()*2,SB); zb=buf(np.full((64,4),amt,'f4').tobytes(),SB); gb=buf(row(kind,thin,amt,shade).tobytes(),SB)
    o0,o1=out('rgba32float'),out('rgba32float')
    allb={0:src,1:pos,2:nrm,3:norm,4:src,46:{'buffer':bb},47:{'buffer':zb},48:{'buffer':gb},49:vol,101:{'buffer':cb(0,0,0,1,0)},200:samp,300:o0.create_view(),301:o1.create_view(),58:norm,59:norm,68:norm,69:norm}
    run(pipe(name),{k:x for k,x in allb.items() if k in used(name)}); w,c=read(o0,'f4'),read(o1,'f4')
    I=np.s_[40:-40,40:-40]; print(f'{name:6} wet {amt:.2f}: colour x{w[I][...,:3].mean():.3f}  see-through {w[I][...,3].mean():.3f} (max {w[I][...,3].max():.2f})  layer {c[I][...,0].mean():.3f} (max {c[I][...,0].max():.2f}) smooth {c[I][...,1].mean():.2f} bad {np.isnan(w).sum()+np.isnan(c).sum()}')
    f=[]
    for mode,am in ((1,1.),(2,0.)):
        o=out('rgba32float'); allc={0:src if mode==1 else norm,1:o0.create_view(),2:o1.create_view(),101:{'buffer':cb(mode,am,.5,1+1.2*amt,.75)},200:samp,300:o.create_view()}
        run(pipe('compose'),{k:x for k,x in allc.items() if k in used('compose')}); f.append((read(o,'f4').clip(0,1)*255+.5).astype('u1'))
    return f
def view(col,glo,skin=(225,170,145)):
    h,wd=500,250; y,x=np.mgrid[0:h,0:wd]; sx=(x-wd/2)/(wd/2-6); ok=abs(sx)<1; an=math.pi+np.arcsin(np.clip(sx,-1,1)); uu=((.05+.9*an/6.2832)*W).astype(int); vv=((.05+.9*y/h)*W).astype(int)
    c=col[vv,uu].astype(float); al=c[...,3:]/255; im=c[...,:3]*al+np.array(skin)*(1-al); g=np.repeat(glo[vv,uu][...,3:4].astype(float),3,-1); out=np.concatenate([im,g],0); k=np.concatenate([ok,ok],0); out[~k]=255; return out.astype('u1')
cols=[]
for amt in (0,.35,.7,1): cols.append(view(*test('cloth',2,.75,amt,((228,224,216,255),(216,208,200,255)),(.7,.68,.65))))
for amt in (0,1): cols.append(view(*test('cloth',2,.75,amt,((60,70,120,255),(50,60,105,255)),(.05,.06,.16))))
Image.fromarray(np.concatenate(cols,1)).save('/tmp/wt/wet.png')
for n in ('skin','face','hair'):
    for amt in (0,.5,1): test(n,3 if n=='hair' else 1,0,amt,((200,150,130,255),(190,140,120,255)),(0,0,0))
