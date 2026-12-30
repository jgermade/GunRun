"""export.py TARGET: a trial, complete, into the folder TARGET. Its user/ folder (settings, saves) is never touched. Stops, changing nothing, if a program of TARGET is running or a program
built here is not the one in slug-private/expected.txt. No ROMs, no BIOS.
export.py parts FOLDER: takes what is not built here (6, XX, shaders, borders, pictures, SDL and other libraries, licences) from the finished trial in FOLDER into slug-private/parts."""
import hashlib,re,shutil,subprocess,sys
from pathlib import Path
H=Path(__file__).resolve().parent;sys.path.insert(0,str(H));import slugbuild as B,recomplauncher
A=B.P/'parts';G=('mslug','mslug2','mslug2t','mslugx','mslug3','mslug4','mslug5')
# in a trial: what is built here -> its name in out/. Each game's own .exe beside the launcher is slug-go under that game's name (2 Turbo has none: it is started from 2)
BUILT={'GunRun.exe':'GunRun.exe',**{f'{g}.exe':'slug-go.exe' for g in(*G,'mslug6','mslugxx') if g!='mslug2t'},**{f'engine/{g}.exe':g+'.exe' for g in G}}
# what may be taken from a finished trial: only this (such a folder also holds the player's own roms/ and user/)
TAKE=re.compile(r'(SDL3\.dll|LICENSE[\w-]*\.txt|THIRD_PARTY_NOTICES\.md|intro/[\w-]+\.png|licenses/[\w.-]+\.txt|engine/(SDL2|SDL3|libc\+\+|libunwind|librashader|librexruntime|flycast_libretro|ms6_game)\.dll|engine/(ms6play|metalslugxx)\.exe|engine/(shaders|borders)/.+|engine/xx/[^/]+\.(map|obj|soft|glow))$')
h=lambda f:hashlib.sha256(f.read_bytes()).hexdigest()
def files(d):return {f.relative_to(d).as_posix():f for f in sorted(d.rglob('*')) if f.is_file()}
if len(sys.argv)==3 and sys.argv[1]=='parts':
    n={k:f for k,f in files(Path(sys.argv[2])).items() if TAKE.match(k)}
    for k in('licenses/FAAC-LGPL-2.1.txt','licenses/video-encoders.txt','engine/shaders/LICENSES.md'):assert k in n or (A/k).is_file(),(k,'is missing there and in parts/')
    for k,f in n.items():(A/k).parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(f,A/k)
    print(len(n),'files taken; in parts/ and not there:',[k for k in files(A) if k not in n][:12]);sys.exit()
if len(sys.argv)!=2:sys.exit(__doc__)
T=Path(sys.argv[1]).absolute()
run=subprocess.run(['powershell','-NoProfile','-Command','Get-CimInstance Win32_Process | %{ $_.ExecutablePath }'],capture_output=True,text=True).stdout.lower().replace('/','\\')
if str(T).lower()+'\\' in run:sys.exit('NOT exported: the launcher or a game of that folder is open')
want={l.split()[1]:l.split()[0] for l in (B.P/'expected.txt').read_text().splitlines() if l.strip()}
if bad:=[p for p in sorted(set(BUILT.values())) if not (B.OUT/p).is_file() or h(B.OUT/p)!=want.get(p)]:sys.exit(f'NOT exported: not built, or not as in the list of checksums: {bad} (tools/build_all.py)')
F={**files(A),**{k:B.OUT/p for k,p in BUILT.items()}}
F.update({f'engine/shaders/{k}':v for k,v in files(B.S/'shared/shaders/presets').items()})
for need in('SDL3.dll','LICENSE.txt','THIRD_PARTY_NOTICES.md','licenses/FAAC-LGPL-2.1.txt','engine/SDL2.dll','engine/ms6play.exe','engine/metalslugxx.exe','engine/shaders/LICENSES.md'):assert need in F,('missing in parts/',need)
if bad:=[k for k in F if k not in BUILT and not TAKE.match(k)]:sys.exit(f'NOT exported: these do not belong in a trial: {bad}')
for k,f in F.items():(T/k).parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(f,T/k)
R='roms/Put your ROMs here.txt';(T/'roms').mkdir(exist_ok=True);shutil.copyfile(H/'Put your ROMs here.txt',T/R)
(T/'recomplauncher.json').write_text(recomplauncher.text(),encoding='utf-8',newline='\n')
(T/'portable.txt').write_text('Settings and saves are kept in the user folder beside this file.\n')
bad=[k for k,f in F.items() if h(T/k)!=h(f)];more=[k for k in files(T) if k not in F and not k.startswith('user/') and k not in('portable.txt','recomplauncher.json',R)]
print(len(F),'files, wrong',bad,'others there',more[:12],round(sum(f.stat().st_size for f in F.values())/1e6),'MB');sys.exit(bool(bad))
