# Builds JASS sampler sets (SFZ + samples) from the Sonatina Symphonic Orchestra
# (Mattias Westlund / Peter Eastman, Creative Commons Sampling Plus 1.0).
# Key maps and tunings are the library's own; levels are set here (loud layer at -6 dBFS).
#
#     python tools/orchestra-packs/sso_sets.py "<...>/Sonatina Symphonic Orchestra" <output folder>
#
# Get the library (version 4.0) from https://github.com/peastman/sso/releases and unzip it; the
# first argument is the folder that holds 'Brass - Notation', 'Samples' and 'Samples-looped'.
# Then move the six 'SSO ...' folders from the output folder into %AppData%\JASS\Samples\
# (a subfolder there is the group SAMPLER lists them under, e.g. Brass and Choir).
# JASS does not ship these sets: the recordings stay under the library's own licence.
import os,re,sys,shutil,wave,math
import numpy as np
src,dst=sys.argv[1],sys.argv[2]          # ".../Sonatina Symphonic Orchestra", output folder
PC={'c':0,'d':2,'e':4,'f':5,'g':7,'a':9,'b':11}
def key(v):
    v=v.strip().lower()
    if re.fullmatch(r'-?\d+',v): return int(v)
    m=re.fullmatch(r'([a-g])(#?)(-?\d)',v)
    return (int(m.group(3))+1)*12+PC[m.group(1)]+(1 if m.group(2) else 0)      # sfz: c4 = 60
def peak(path):
    w=wave.open(path); raw=w.readframes(w.getnframes())
    return float(np.abs(np.frombuffer(raw,dtype='<i2')/32768).max())
def regions(sfz):
    """The regions of an SFZ file, includes resolved; groups of a second round robin are left out."""
    out=[]; base=os.path.dirname(sfz)
    def read(path,state):
        for line in open(path,encoding='utf-8',errors='replace'):
            line=line.split('//')[0].strip()
            if not line: continue
            if line.startswith('#include'):
                read(os.path.join(base,re.search(r'"(.+)"',line).group(1)),state); continue
            if line.startswith('<group>'):   state['group']={}; state['cur']=state['group']; line=line[7:].strip()
            elif line.startswith('<region>'):
                state['cur']=dict(state['group']); out.append(state['cur']); line=line[8:].strip()
            if '=' in line and state.get('cur') is not None:
                k,v=line.split('=',1); state['cur'][k.strip()]=v.strip()
    read(sfz,{'group':{},'cur':None})
    return [r for r in out if 'sample' in r and r.get('seq_position','1')=='1']
def wavpath(r):
    # The file the instrument names: the looped recordings (Samples-looped, loop points in the
    # WAV's own 'smpl' chunk) where the instrument is a looped one - JASS holds them in MODE Sustain.
    p=r['sample'].replace('\\','/')
    return os.path.normpath(os.path.join(src,'x',p))
def build(name,parts,release,note):
    # parts: (sfz file, lowest key, highest key, lovel, hivel, dB under the loud layer)
    out=os.path.join(dst,name); smp=os.path.join(out,'Samples'); os.makedirs(smp,exist_ok=True)
    lines=[f"// {name} - {note}",
           "// Samples: Sonatina Symphonic Orchestra (Mattias Westlund, Peter Eastman),",
           "// Creative Commons Sampling Plus 1.0 - https://github.com/peastman/sso",
           "// Generated for JASS by sso_sets.py. Middle C is note 60.",
           "<control> default_path=Samples/",""]
    for sfz,lo,hi,lov,hiv,under in parts:
        for r in regions(os.path.join(src,sfz)):
            p=wavpath(r)
            if not os.path.exists(p): print('  missing',p); continue
            kc=key(r.get('pitch_keycenter',r.get('key','60')))
            klo=max(lo,key(r.get('lokey',r.get('key',str(kc))))); khi=min(hi,key(r.get('hikey',r.get('key',str(kc)))))
            if klo>khi: continue
            f=os.path.basename(p)
            if not os.path.exists(os.path.join(smp,f)): shutil.copy2(p,os.path.join(smp,f))
            vol=-6.0-under-20*math.log10(max(peak(p),1e-4))
            tune=int(float(r.get('tune','0')))+100*int(r.get('transpose','0'))
            off=f" offset={r['offset']}" if 'offset' in r else ""
            # a looped instrument says its loop in the sfz (frames of the file, before offset=)
            if r.get('loop_mode')=='loop_continuous' and 'loop_start' in r and 'loop_end' in r:
                off+=f" loop_mode=loop_continuous loop_start={r['loop_start']} loop_end={r['loop_end']}"
            lines.append(f"<region> lokey={klo} hikey={khi} pitch_keycenter={kc} lovel={lov} hivel={hiv} tune={tune} volume={vol:.1f} amp_veltrack=45 ampeg_release={release}{off} sample={f}")
        lines.append("")
    open(os.path.join(out,name+'.sfz'),'w',encoding='utf-8',newline='\n').write('\n'.join(lines))
    print(name, sum(1 for l in lines if l.startswith('<region>')),'regions', round(sum(os.path.getsize(os.path.join(smp,f)) for f in os.listdir(smp))/1e6),'MB')
B='Brass - Notation/'
build('SSO Trumpets',[(B+'Trumpets Sustain (looped).sfz',0,127,1,127,0)],0.3,'trumpet section, sustained, looped')
build('SSO Trombones',[(B+'Trombones Sustain (looped).sfz',0,127,1,127,0)],0.3,'trombone section, sustained, looped')
build('SSO Brass Section',[(B+'Trombones Sustain (looped).sfz',0,58,1,127,0),(B+'Trumpets Sustain (looped).sfz',59,127,1,127,0)],0.3,'trombone section below B3, trumpet section from B3 up, sustained, looped')
build('SSO Brass Staccato',[(B+'Trombones Staccato.sfz',0,58,1,127,0),(B+'Trumpets Staccato.sfz',59,127,1,127,0)],1.0,'trombone and trumpet sections, short notes - the recording rings out after the key')
build('SSO Horns',[(B+'includes/horns-sustain-mp.sfz',0,127,1,80,3),(B+'includes/horns-sustain-ff.sfz',0,127,81,127,0)],0.4,'horn section, soft and loud layer')
build('SSO Chorus',[('Chorus - Notation/Mixed Chorus.sfz',0,127,1,127,0)],0.8,'mixed chorus: men below, women above, looped')
