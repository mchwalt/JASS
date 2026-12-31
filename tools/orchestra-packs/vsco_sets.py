# Builds JASS sampler sets (SFZ + samples) from VSCO 2 Community Edition (CC0).
#
#     python tools/orchestra-packs/vsco_sets.py <VSCO-2-CE checkout> <output folder>
#
# The checkout is https://github.com/sgossner/VSCO-2-CE, branch master (the WAV recordings).
# tools/build_orchestra_zip.py runs this and zips the result for the release download.
import os,re,sys,shutil,wave,math
import numpy as np
src,dst=sys.argv[1],sys.argv[2]
PC={'C':0,'D':2,'E':4,'F':5,'G':7,'A':9,'B':11}
def midi(tok):
    m=re.fullmatch(r'([A-G])(#?)(-?\d)',tok)
    return (int(m.group(3))+2)*12+PC[m.group(1)]+(1 if m.group(2) else 0)   # VSCO: C3 = middle C
def peak(path):
    w=wave.open(path); sw=w.getsampwidth(); raw=w.readframes(w.getnframes())
    if sw==3:
        a=np.frombuffer(raw,dtype=np.uint8).reshape(-1,3)
        x=(a[:,0].astype(np.int32)|(a[:,1].astype(np.int32)<<8)|(a[:,2].astype(np.int8).astype(np.int32)<<16))/2**23
    else: x=np.frombuffer(raw,dtype='<i2')/32768
    return float(np.abs(x).max())
def scan(folder):
    notes={}
    for f in sorted(os.listdir(os.path.join(src,folder))):
        m=re.search(r'_([A-G]#?-?\d)_v(\d)(?:_(?:rr)?(\d))?',f)
        if not m or not f.lower().endswith('.wav'): continue
        if m.group(3) not in (None,'1'): continue          # first round robin only
        notes.setdefault(midi(m.group(1)),{})[int(m.group(2))]=(folder,f)
    return notes
def build(name,parts,release,note):
    # parts: (folder, lowest key, highest key) - each instrument plays its own stretch of the keyboard
    out=os.path.join(dst,name); smp=os.path.join(out,'Samples'); os.makedirs(smp,exist_ok=True)
    lines=[f"// {name} - {note}",
           "// Samples: Versilian Studios Chamber Orchestra 2 Community Edition, CC0 (public domain).",
           "// Generated for JASS by vsco_sets.py. Middle C is note 60.",
           "<control> default_path=Samples/",""]
    for folder,lo,hi in parts:
        notes=scan(folder); keys=sorted(notes)
        for i,k in enumerate(keys):
            klo=lo if i==0 else (keys[i-1]+k)//2+1
            khi=hi if i==len(keys)-1 else (k+keys[i+1])//2
            klo,khi=max(klo,lo),min(khi,hi)
            if klo>khi: continue
            layers=sorted(notes[k]); n=len(layers)
            for j,v in enumerate(layers):
                fo,f=notes[k][v]; p=os.path.join(src,fo,f)
                if not os.path.exists(os.path.join(smp,f)): shutil.copy2(p,os.path.join(smp,f))
                target=-6.0-3.0*(n-1-j)                       # the loud layer at -6 dBFS, each softer one 3 dB under (velocity scales on top)
                vol=target-20*math.log10(max(peak(p),1e-4))
                lov=1 if j==0 else round(127*j/n)+1; hiv=127 if j==n-1 else round(127*(j+1)/n)
                lines.append(f"<region> lokey={klo} hikey={khi} pitch_keycenter={k} lovel={lov} hivel={hiv} volume={vol:.1f} amp_veltrack=45 ampeg_release={release} sample={f}")
        lines.append("")
    open(os.path.join(out,name+'.sfz'),'w',encoding='utf-8',newline='\n').write('\n'.join(lines))
    print(name, sum(1 for l in lines if l.startswith('<region>')),'regions', round(sum(os.path.getsize(os.path.join(smp,f)) for f in os.listdir(smp))/1e6),'MB')
build('VSCO Strings',[('Strings/Cello Section/susvib',24,54),('Strings/Violin Section/susVib',55,108)],0.35,'cello section below G3, violin section from G3 up')
build('VSCO Violas',[('Strings/Viola Section/susvib',36,96)],0.35,'viola section')
build('VSCO Brass',[('Brass/Tuba/sus',24,40),('Brass/Tenor Trombone/sus',41,57),('Brass/Trumpet/sus',58,96)],0.2,'tuba below F2, tenor trombone to A3, trumpet above')
build('VSCO Horn',[('Brass/F Horn/sus',28,84)],0.25,'french horn')
