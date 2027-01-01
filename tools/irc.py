# usage: irc.py IRDIR OUTDIR [triple]   : *.ll -> *.obj through the existing libLLVM-21 C API
import ctypes as C,sys,os,glob
from concurrent.futures import ProcessPoolExecutor
def one(a):
    f,out,triple=a
    L=C.CDLL("libLLVM-21.so"); P=C.c_void_p; S=C.c_char_p
    for n in "LLVMContextCreate LLVMCreateTargetMachine LLVMCreateTargetDataLayout LLVMCreatePassBuilderOptions LLVMRunPasses LLVMGetErrorMessage".split(): getattr(L,n).restype=P
    for n in "TargetInfo Target TargetMC AsmPrinter AsmParser".split(): getattr(L,"LLVMInitializeX86"+n)()
    cx=P(L.LLVMContextCreate()); mb=P(); e=S()
    if L.LLVMCreateMemoryBufferWithContentsOfFile(f.encode(),C.byref(mb),C.byref(e)): return f,e.value
    m=P()
    if L.LLVMParseIRInContext(cx,mb,C.byref(m),C.byref(e)): return f,e.value
    L.LLVMSetTarget(m,S(triple)); t=P()
    if L.LLVMGetTargetFromTriple(S(triple),C.byref(t),C.byref(e)): return f,e.value
    tm=P(L.LLVMCreateTargetMachine(t,S(triple),S(b"x86-64-v3"),S(b""),2,2,0))
    L.LLVMSetModuleDataLayout(m,P(L.LLVMCreateTargetDataLayout(tm)))
    er=L.LLVMRunPasses(m,S(b"default<O2>"),tm,P(L.LLVMCreatePassBuilderOptions()))
    if er: return f,C.cast(L.LLVMGetErrorMessage(P(er)),S).value
    o=os.path.join(out,os.path.basename(f)+".obj")
    if L.LLVMTargetMachineEmitToFile(tm,m,S(o.encode()),1,C.byref(e)): return f,e.value
    return f,None
if __name__=="__main__":
    d,out=sys.argv[1:3]; tr=(sys.argv[3] if len(sys.argv)>3 else "x86_64-pc-windows-msvc").encode()
    os.makedirs(out,exist_ok=True)
    with ProcessPoolExecutor(4) as x: r=list(x.map(one,[(f,out,tr) for f in sorted(glob.glob(d+"/*.ll"))]))
    bad=[x for x in r if x[1]]; print("objects",len(r)-len(bad),"failed",len(bad)); [print(b) for b in bad[:8]]
