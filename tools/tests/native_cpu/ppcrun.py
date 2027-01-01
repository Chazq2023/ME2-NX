"""A small PowerPC interpreter for the game's functions: run(img, fn, args, mem) -> (r3, fprs); mem has load/store.

`calls`: {address: f(g, f, mem)} replaces a function. A call to anything else runs the game's code (nested)."""
import struct,math
M=0xFFFFFFFFFFFFFFFF
def s(v,b): v&=(1<<b)-1; return v-(1<<b) if v>>(b-1) else v
def rotl32(v,n): v&=0xffffffff; return ((v<<n)|(v>>(32-n)))&0xffffffff if n else v
def rotl64(v,n): return ((v<<n)|(v>>(64-n)))&M if n else v&M
def mask32(mb,me):
    a=0xffffffff>>mb; b=(0xffffffff<<(31-me))&0xffffffff
    return a&b if mb<=me else a|b
class Halt(Exception): pass
# The vector instructions (Mass Effect 2's bones are hand-written vector code) by their text in the listing, a register as
# four 32-bit words. Sums across a register are added up as the recompiled code does.
import os,sys
TEXT={}
def text_of(fn,pc):
    if pc not in TEXT:
        sys.path.append(os.path.join(os.path.dirname(os.path.abspath(__file__)),'..','..'))
        import me2nx_listing_index
        for a,t in me2nx_listing_index.load()[fn]: TEXT[a]=t
    return TEXT[pc]
F1=lambda x: struct.unpack('>f',struct.pack('>I',x))[0]
W1=lambda x: struct.unpack('>I',struct.pack('>f',x))[0]
def vector(t,V,g,mem):
    name,_,rest=t.partition(' '); o=rest.split(','); n=lambda i: int(o[i]); r=lambda i: V[int(o[i][1:])]; d=int(o[0][1:])
    name=name.replace('128','') if name not in('vpermwi128','vrlimi128','vupkd3d128') else name
    fl=lambda i: [F1(x) for x in r(i)]; sg=lambda x: struct.unpack('>f',struct.pack('>f',x))[0]
    if name in('lvx','lvxl','stvx','stvxl'):
        ra=int(o[1][1:]); at=((g[ra] if ra else 0)+g[int(o[2][1:])])&0xfffffff0
        if name[0]=='l': V[d]=[mem.load(at+4*i,4) for i in range(4)]
        else: [mem.store(at+4*i,4,V[d][i]) for i in range(4)]
    elif name in('lvlx','lvrx','lvsl','stvewx'):
        ra=int(o[1][1:]); at=((g[ra] if ra else 0)+g[int(o[2][1:])])&0xffffffff; k=at&15; at-=k; b=lambda q: [int.from_bytes(q[i:i+4],'big') for i in(0,4,8,12)]
        if name=='lvsl': V[d]=b(bytes(range(k,k+16)))
        elif name=='stvewx': mem.store(at+(k&12),4,V[d][k>>2])
        else: m=bytes(mem.load(at+i,1) for i in range(16)); V[d]=b(m[k:]+bytes(k) if name=='lvlx' else bytes(16-k)+m[:k])
    elif name=='vperm': q=b''.join(x.to_bytes(4,'big') for x in r(1)+r(2)); m=bytes(q[(x>>j)&31] for x in r(3) for j in(24,16,8,0)); V[d]=[int.from_bytes(m[i:i+4],'big') for i in(0,4,8,12)]
    elif name=='vmaddfp': V[d]=[W1(sg(a*b+c)) for a,b,c in zip(fl(1),fl(2),fl(3))]
    elif name=='vnmsubfp': V[d]=[W1(sg(c-a*b)) for a,b,c in zip(fl(1),fl(2),fl(3))]
    elif name=='vmsum3fp': m=[sg(a*b) for a,b in zip(fl(1)[:3],fl(2)[:3])]; V[d]=[W1(sg(sg(m[0]+m[1])+m[2]))]*4
    elif name=='vcuxwfp': V[d]=[W1(sg(a/2**n(2))) for a in r(1)]
    elif name=='vcsxwfp': V[d]=[W1(sg(s(a,32)/2**n(2))) for a in r(1)]
    elif name=='vand': V[d]=[a&b for a,b in zip(r(1),r(2))]
    elif name=='vsrw': V[d]=[a>>(b&31) for a,b in zip(r(1),r(2))]
    elif name=='vadduws': V[d]=[min(a+b,0xffffffff) for a,b in zip(r(1),r(2))]
    elif name=='vmrghh': h=lambda x: [x[0]>>16,x[0]&0xffff,x[1]>>16,x[1]&0xffff]; a,b=h(r(1)),h(r(2)); V[d]=[a[i]<<16|b[i] for i in range(4)]
    elif name in('vupkhsb','vupklsb') and o[2]=='v96':   # the VMX128 form with 96: 16-bit numbers into 32-bit ones
        x=r(1)[:2] if name=='vupkhsb' else r(1)[2:]; V[d]=[s(q,16)&0xffffffff for w in x for q in(w>>16,w&0xffff)]
    elif name in('stvlx','stvrx'):
        ra=int(o[1].strip('r')); at=((g[ra] if ra else 0)+g[int(o[2][1:])])&0xffffffff; k=at&15; q=b''.join(x.to_bytes(4,'big') for x in V[d])
        for i in(range(16-k) if name=='stvlx' else range(16-k,16)): mem.store(at+i-(16 if name=='stvrx' else 0),1,q[i])
    elif name=='vaddfp': V[d]=[W1(sg(a+b)) for a,b in zip(fl(1),fl(2))]
    elif name=='vsubfp': V[d]=[W1(sg(a-b)) for a,b in zip(fl(1),fl(2))]
    elif name=='vmulfp': V[d]=[W1(sg(a*b)) for a,b in zip(fl(1),fl(2))]
    elif name=='vmsum4fp': m=[sg(a*b) for a,b in zip(fl(1),fl(2))]; V[d]=[W1(sg(sg(m[0]+m[1])+sg(m[2]+m[3])))]*4
    elif name=='vmrghw': a,b=r(1),r(2); V[d]=[a[0],b[0],a[1],b[1]]
    elif name=='vmrglw': a,b=r(1),r(2); V[d]=[a[2],b[2],a[3],b[3]]
    elif name=='vor': V[d]=[a|b for a,b in zip(r(1),r(2))]
    elif name=='vsel': V[d]=[(a&~c&0xffffffff)|(b&c) for a,b,c in zip(r(1),r(2),r(3))]
    elif name=='vsldoi': V[d]=(r(1)+r(2))[n(3)//4:n(3)//4+4]; assert n(3)%4==0
    elif name=='vspltw': V[d]=[r(1)[n(2)]]*4
    elif name=='vspltisw': V[d]=[n(1)&0xffffffff]*4
    elif name=='vpermwi128': b=r(1); V[d]=[b[(n(2)>>(6-2*i))&3] for i in range(4)]
    elif name=='vrlimi128': b=r(1); V[d]=[b[(i+n(3))&3] if n(2)&(8>>i) else V[d][i] for i in range(4)]
    elif name=='vupkd3d128' and n(2)==4:   # two 16-bit numbers: 3 + n / 2^22 each, 0, 1
        w=r(1)[3]; k=lambda x: W1(3.0+s(x,16)/4194304.0); V[d]=[k(w>>16),k(w&0xffff),0,0x3f800000]
    else: raise Halt('vector: '+t)
c32=lambda a,b,c: ((a&0xffffffff)+(b&0xffffffff)+c)>>32   # the programs run in 32-bit mode: the carry of the lower halves
def run(img,fn,args,mem,limit=4000,fargs=(),calls=None,regs=None):
    g=regs if regs is not None else [0]*32; f=[0.0]*32; cr=[0]*32; ctr=0; lr=0xDEAD0000; ca=0
    if regs is None: g[1]=0x70010000; g[13]=0x70020000
    def call(t):
        if calls and t in calls: calls[t](g,f,mem)
        else: run(img,t,(),mem,limit,(),calls,g)
    for i,a in enumerate(args): g[3+i]=a
    for i,a in enumerate(fargs): f[1+i]=a
    pc=fn
    def cmpset(bf,a,b):
        cr[4*bf:4*bf+4]=[int(a<b),int(a>b),int(a==b),0]
    def fb(v): return struct.unpack('>Q',struct.pack('>d',v))[0]
    def bf(v): return struct.unpack('>d',struct.pack('>Q',v&M))[0]
    raw={}  # fprs that hold integer bits
    V={}    # vector registers
    for _ in range(limit):
        w=img.word(pc); op=w>>26; rt=(w>>21)&31; ra=(w>>16)&31; rb=(w>>11)&31; d=s(w&0xffff,16); ui=w&0xffff; nx=pc+4
        ea=((g[ra] if ra else 0)+d)&0xffffffff
        if op==14: g[rt]=((g[ra] if ra else 0)+d)&M
        elif op==15: g[rt]=((g[ra] if ra else 0)+(d<<16))&M
        elif op==7: g[rt]=(s(g[ra],64)*d)&M
        elif op==8: r=(~g[ra]&M)+(d&M)+1; ca=c32(~g[ra],d,1); g[rt]=r&M
        elif op in(12,13):
            r=g[ra]+(d&M); ca=c32(g[ra],d,0); g[rt]=r&M
            if op==13: cmpset(0,s(g[rt],32),0)
        elif op==10: cmpset(rt>>2,(g[ra]&(M if rt&1 else 0xffffffff)),ui)
        elif op==11: cmpset(rt>>2,s(g[ra],64 if rt&1 else 32),d)
        elif op==24: g[ra]=g[rt]|ui
        elif op==25: g[ra]=g[rt]|(ui<<16)
        elif op==26: g[ra]=g[rt]^ui
        elif op==27: g[ra]=g[rt]^(ui<<16)
        elif op in(28,29): g[ra]=g[rt]&(ui if op==28 else ui<<16); cmpset(0,s(g[ra],32),0)
        elif op in(32,33):
            g[rt]=mem.load(ea,4)
            if op==33: g[ra]=ea
        elif op in(34,35):
            g[rt]=mem.load(ea,1)
            if op==35: g[ra]=ea
        elif op in(40,41):
            g[rt]=mem.load(ea,2)
            if op==41: g[ra]=ea
        elif op==42: g[rt]=s(mem.load(ea,2),16)&M
        elif op==36: mem.store(ea,4,g[rt])
        elif op==37: mem.store(ea,4,g[rt]); g[ra]=ea
        elif op in(38,39):
            mem.store(ea,1,g[rt])
            if op==39: g[ra]=ea
        elif op in(44,45):
            mem.store(ea,2,g[rt])
            if op==45: g[ra]=ea
        elif op==48: f[rt]=struct.unpack('>f',struct.pack('>I',mem.load(ea,4)))[0]; raw.pop(rt,0)
        elif op==50: v=mem.load(ea,8); raw[rt]=v; f[rt]=bf(v)
        elif op in(52,53):
            mem.store(ea,4,struct.unpack('>I',struct.pack('>f',f[rt]))[0])
            if op==53: g[ra]=ea
        elif op==54: mem.store(ea,8,raw.get(rt,fb(f[rt])) if rt in raw else fb(f[rt]))
        elif op==58: 
            ea=((g[ra] if ra else 0)+s(w&0xfffc,16))&0xffffffff
            assert w&3 in(0,1,2)
            g[rt]=mem.load(ea,8) if (w&3)!=2 else s(mem.load(ea,4),32)&M
            if w&3==1: g[ra]=ea
        elif op==62:
            ea=((g[ra] if ra else 0)+s(w&0xfffc,16))&0xffffffff; assert w&3 in(0,1); mem.store(ea,8,g[rt])
            if w&3==1: g[ra]=ea
        elif op in(20,21):
            r=rotl32(g[rt],rb); m=mask32((w>>6)&31,(w>>1)&31)
            g[ra]=(g[ra]&~m&M)|(r&m) if op==20 else r&m
            if w&1: cmpset(0,s(g[ra],32),0)
        elif op==23:
            r=rotl32(g[rt],g[rb]&31); g[ra]=r&mask32((w>>6)&31,(w>>1)&31)
            if w&1: cmpset(0,s(g[ra],32),0)
        elif op==30:
            sh=rb|((w>>1)&1)<<5; mb=((w>>6)&31)|(((w>>5)&1)<<5); xo=(w>>2)&7
            if xo==0: g[ra]=rotl64(g[rt],sh)&(M>>mb)
            elif xo==1: g[ra]=rotl64(g[rt],sh)&((M<<(63-mb))&M)
            elif xo==2: g[ra]=rotl64(g[rt],sh)&(M>>mb)&((M<<sh)&M)
            elif xo==3: m=(M>>mb)&((M<<sh)&M); g[ra]=(g[ra]&~m)|(rotl64(g[rt],sh)&m)
            else: raise Halt('rld xo %d'%xo)
            if w&1: cmpset(0,s(g[ra],64),0)
        elif op==16:
            bo=rt; bi=ra; ok=1
            if not bo&4: ctr=(ctr-1)&0xffffffff; ok=(ctr!=0)!=bool(bo&2)
            if not bo&16: ok=ok and cr[bi]==((bo>>3)&1)
            if ok: nx=pc+s(w&0xfffc,16)
        elif op==18:
            t=pc+s(w&0x3fffffc,26)
            if w&1:
                call(t)
            else: nx=t
        elif op==19:
            xo=(w>>1)&0x3ff
            if xo==16:
                bo=rt; ok=1
                if not bo&4: ctr=(ctr-1)&0xffffffff; ok=(ctr!=0)!=bool(bo&2)
                if ok and (bo&16 or cr[ra]==((bo>>3)&1)): return g[3],f
            elif xo==528:
                bo=rt; assert bo&16
                if w&1: call(ctr&~3)
                else: nx=ctr&~3
            elif xo==449: cr[rt]=cr[ra]|cr[rb]
            elif xo==150: pass
            else: raise Halt('19/%d'%xo)
        elif op==31:
            xo=(w>>1)&0x3ff; rc=w&1; res=None
            A=g[ra];B=g[rb];SS=g[rt]
            if xo==266: g[rt]=(A+B)&M; res=g[rt]
            elif xo==40: g[rt]=(B-A)&M; res=g[rt]
            elif xo==8: r=(~A&M)+B+1; ca=c32(~A,B,1); g[rt]=r&M; res=g[rt]
            elif xo==136: r=(~A&M)+B+ca; ca=c32(~A,B,ca); g[rt]=r&M; res=g[rt]
            elif xo==10: r=A+B; ca=c32(A,B,0); g[rt]=r&M; res=g[rt]
            elif xo==200: r=(~A&M)+ca; ca=c32(~A,0,ca); g[rt]=r&M; res=g[rt]
            elif xo==202: r=A+ca; ca=c32(A,0,ca); g[rt]=r&M; res=g[rt]
            elif xo==104: g[rt]=(-A)&M; res=g[rt]
            elif xo==75: g[rt]=((s(A,32)*s(B,32))>>32)&M; res=g[rt]
            elif xo==235: g[rt]=(s(A,32)*s(B,32))&M; res=g[rt]
            elif xo==459: g[rt]=(A&0xffffffff)//(B&0xffffffff); res=g[rt]
            elif xo==491: q=abs(s(A,32))//abs(s(B,32)); g[rt]=(q if (s(A,32)<0)==(s(B,32)<0) else -q)&M; res=g[rt]
            elif xo==28: g[ra]=SS&B; res=g[ra]
            elif xo==60: g[ra]=SS&~B&M; res=g[ra]
            elif xo==444: g[ra]=SS|B; res=g[ra]
            elif xo==412: g[ra]=(SS|(~B&M)); res=g[ra]
            elif xo==316: g[ra]=SS^B; res=g[ra]
            elif xo==124: g[ra]=~(SS|B)&M; res=g[ra]
            elif xo==24: g[ra]=((SS&0xffffffff)<<(B&63))&0xffffffff if not B&32 else 0; res=g[ra]
            elif xo==27: g[ra]=(SS<<(B&127))&M if not B&64 else 0; res=g[ra]
            elif xo==536: g[ra]=(SS&0xffffffff)>>(B&31) if not B&32 else 0; res=g[ra]
            elif xo==539: g[ra]=SS>>(B&63) if not B&64 else 0; res=g[ra]
            elif xo==792: n=min(B&63,31); g[ra]=(s(SS,32)>>n)&M; res=g[ra]
            elif xo==824: v=s(SS,32); g[ra]=(v>>rb)&M; ca=int(v<0 and v&((1<<rb)-1)!=0); res=g[ra]
            elif xo==26: v=SS&0xffffffff; g[ra]=32-v.bit_length(); res=g[ra]
            elif xo==58: g[ra]=64-SS.bit_length(); res=g[ra]
            elif xo==986: g[ra]=s(SS,32)&M; res=g[ra]
            elif xo==922: g[ra]=s(SS,16)&M; res=g[ra]
            elif xo==954: g[ra]=s(SS,8)&M; res=g[ra]
            elif xo==0: cmpset(rt>>2,s(A,64 if rt&1 else 32),s(B,64 if rt&1 else 32)); rc=0
            elif xo==32: k=M if rt&1 else 0xffffffff; cmpset(rt>>2,A&k,B&k); rc=0
            elif xo in(6,103,359,231,487,519,551,647,679): vector(text_of(fn,pc),V,g,mem); rc=0
            elif xo in(23,87,279,21): g[rt]=mem.load(((A if ra else 0)+B)&0xffffffff,{23:4,87:1,279:2,21:8}[xo]); rc=0
            elif xo in(151,215,407,149): mem.store(((A if ra else 0)+B)&0xffffffff,{151:4,215:1,407:2,149:8}[xo],SS); rc=0
            elif xo==535: f[rt]=struct.unpack('>f',struct.pack('>I',mem.load(((A if ra else 0)+B)&0xffffffff,4)))[0]; raw.pop(rt,0); rc=0
            elif xo==663: mem.store(((A if ra else 0)+B)&0xffffffff,4,struct.unpack('>I',struct.pack('>f',f[rt]))[0]); rc=0
            elif xo==983: mem.store(((A if ra else 0)+B)&0xffffffff,4,raw.get(rt,fb(f[rt]))&0xffffffff); rc=0
            elif xo==467:
                spr=rb<<5|ra
                if spr==9: ctr=SS&0xffffffff   # CTR (9)
                elif spr==8: lr=SS
                else: raise Halt('mtspr %d'%spr)
                rc=0
            elif xo==339:
                spr=rb<<5|ra; g[rt]=lr if spr==8 else ctr; rc=0
            elif xo in(598,854,86,54,278,246,1014): rc=0
            else: raise Halt('31/%d at %08X'%(xo,pc))
            if rc and res is not None: cmpset(0,s(res,32),0)
        elif op in(59,63):
            xo=(w>>1)&0x3ff; x5=(w>>1)&31; fc=(w>>6)&31
            sg=lambda v: struct.unpack('>f',struct.pack('>f',v))[0]
            if x5==25: r=f[ra]*f[fc]
            elif x5==21: r=f[ra]+f[rb]
            elif x5==20: r=f[ra]-f[rb]
            elif x5==18: r=f[ra]/f[rb]
            elif x5==22: r=math.sqrt(f[rb])
            elif x5==29: r=f[ra]*f[fc]+f[rb]
            elif x5==28: r=f[ra]*f[fc]-f[rb]
            elif x5==30: r=-(f[ra]*f[fc]-f[rb])
            elif x5==31: r=-(f[ra]*f[fc]+f[rb])
            elif op==63 and x5==23: r=f[fc] if f[ra]>=0 else f[rb]
            elif op==63 and xo==72: 
                if rb in raw: raw[rt]=raw[rb]; f[rt]=f[rb]; pc=nx; continue
                r=f[rb]
            elif op==63 and xo==40: r=-f[rb]
            elif op==63 and xo==264: r=abs(f[rb])
            elif op==63 and xo==12: r=sg(f[rb])
            elif op==63 and xo in(814,815,14,15):
                v=f[rb]; b=64 if xo>=814 else 32
                q=int(math.trunc(v)) if xo in(815,15) else round(v)
                q=max(-(1<<(b-1)),min((1<<(b-1))-1,q)); raw[rt]=q&M; f[rt]=0.0; pc=nx; continue
            elif op==63 and xo==846: r=float(s(raw.get(rb,fb(f[rb])),64))
            elif op==63 and xo in(0,32): cmpset(rt>>2,f[ra],f[rb]); pc=nx; continue
            else: raise Halt('fp %d/%d at %08X'%(op,xo,pc))
            f[rt]=sg(r) if op==59 else r; raw.pop(rt,0)
        elif op in(4,5,6): vector(text_of(fn,pc),V,g,mem)
        elif op==3:   # twi: a trap (a division by zero, for one) that must not go off
            a=s(g[ra],32); b=s(w&0xffff,16); ua=g[ra]&0xffffffff; ub=b&0xffffffff
            if (rt&16 and a<b) or (rt&8 and a>b) or (rt&4 and a==b) or (rt&2 and ua<ub) or (rt&1 and ua>ub): raise Halt('trap at %08X'%pc)
        else: raise Halt('op %d at %08X'%(op,pc))
        pc=nx
    raise Halt('limit')
