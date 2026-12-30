"""mac_app.py [--out FOLDER] [--six FOLDER] [--xx FOLDER]: puts GunRun.app together on a Mac, from what SLUG_TARGET=mac build_all.py made (SLUG_ARCH: which) and from slug-private/parts.
--six, --xx: folders with Metal Slug 6's and XX's programs and libraries for the Mac; all of each goes into engine/. FOLDER: without it slug-private/out/mac.
In the app: Contents/MacOS/GunRun, and in Contents/Resources all that lies beside the launcher elsewhere (engine/, the games' starters, intro/, licenses/), because only programs may lie in MacOS.
Beside the app: portable.txt, so settings and saves go to user/ there and the app itself is never written to. An app that is there already is replaced, user/ is left alone.
Signed for this Mac only (ad hoc). The first start on another Mac: right click, Open."""
import argparse,os,plistlib,shutil,subprocess,sys
from pathlib import Path
a=argparse.ArgumentParser(description=__doc__,formatter_class=argparse.RawDescriptionHelpFormatter);a.add_argument('--out');a.add_argument('--six');a.add_argument('--xx');a=a.parse_args()
os.environ['SLUG_TARGET']='mac';sys.path.insert(0,str(Path(__file__).resolve().parent));import slugbuild as B
S,M=B.S,B.P/'parts';OUT=Path(a.out).resolve() if a.out else B.P/'out/mac';APP=OUT/'GunRun.app';C=APP/'Contents';R=C/'Resources';E=R/'engine'
if APP.exists():shutil.rmtree(APP)
(C/'MacOS').mkdir(parents=True);E.mkdir(parents=True);code=[]
def put(f,t,program=False):
    t.parent.mkdir(parents=True,exist_ok=True);shutil.copyfile(f,t)
    if program or t.suffix=='.dylib':t.chmod(0o755);code.append(t)
def program(f,t):put(f,t,True);subprocess.run(['strip','-x',str(t)],check=True)
there=[g for g in('mslug','mslug2','mslug2t','mslugx','mslug3','mslug4','mslug5') if (B.OUT/g).exists()];go=B.OUT/'slug-go'
program(B.OUT/'GunRun',C/'MacOS/GunRun')
for g in there:
    program(B.OUT/g,E/g)
    if g!='mslug2t':program(go,R/g)
SDK=B.X.SDK or B.P/'sdk/mac';put(SDK/'SDL3/lib/libSDL3.0.dylib',E/'libSDL3.0.dylib');put(SDK/'SDL2/lib/libSDL2-2.0.0.dylib',E/'libSDL2-2.0.0.dylib')
if (SDK/'librashader.dylib').exists():put(SDK/'librashader.dylib',E/'librashader.dylib')
else:print('no librashader.dylib: the games have no shaders')
MACHO={b'\xcf\xfa\xed\xfe',b'\xca\xfe\xba\xbe'}
for folder,g in((a.six,'mslug6'),(a.xx,'mslugxx')):
    if not folder:continue
    for f in sorted(Path(folder).rglob('*')):
        if f.is_file() and f.name!='.DS_Store':
            t=E/f.relative_to(folder)
            if not t.exists():put(f,t,f.open('rb').read(4) in MACHO)
    program(go,R/g);there.append(g)
if a.xx and (M/'engine/xx').exists():shutil.copytree(M/'engine/xx',E/'xx',dirs_exist_ok=True)
for x in('shaders','borders','cheats'):
    if (M/'engine'/x).exists():shutil.copytree(M/'engine'/x,E/x,dirs_exist_ok=True)
shutil.copytree(S/'shared/shaders/presets',E/'shaders',dirs_exist_ok=True)
for x in('intro','licenses'):shutil.copytree(M/x,R/x)
for x in[*M.glob('*.txt'),*M.glob('*.md')]:put(x,R/x.name)
put(S/'launcher/assets/icon/icon.icns',R/'icon.icns')
version=(S/'launcher/VERSION').read_text().split('\n')[0].strip()
(C/'Info.plist').write_bytes(plistlib.dumps({'CFBundleName':'GunRun','CFBundleDisplayName':'GunRun','CFBundleIdentifier':'local.gunrun','CFBundleExecutable':'GunRun','CFBundleIconFile':'icon','CFBundlePackageType':'APPL',
 'CFBundleInfoDictionaryVersion':'6.0','CFBundleShortVersionString':version.split('-')[0],'CFBundleVersion':version.split('-')[0],'LSMinimumSystemVersion':B.X.OLDEST,'LSApplicationCategoryType':'public.app-category.games','NSHighResolutionCapable':True}))
(OUT/'portable.txt').touch()
for f in APP.rglob('.DS_Store'):f.unlink()
subprocess.run(['xattr','-cr',str(APP)],check=True)
for f in code:subprocess.run(['codesign','--force','--sign','-',str(f)],check=True)
subprocess.run(['codesign','--force','--sign','-',str(APP)],check=True);subprocess.run(['codesign','--verify','--deep','--strict',str(APP)],check=True)
bad=[]
for f in code: # (every library a program asks for is the system's or in engine/)
    for l in subprocess.run(['otool','-L',str(f)],capture_output=True,text=True,check=True).stdout.splitlines()[1:]:
        n=l.split()[0] if l.split() else ''
        if n.startswith(('/usr/lib/','/System/')) or n.startswith('@') and ((E/Path(n).name).exists() or (f.parent/Path(n).name).exists()) or not l.startswith('\t'):continue
        bad.append((f.name,n))
print(APP,sum(f.stat().st_size for f in APP.rglob('*') if f.is_file())>>20,'MB; games:',*there);sys.exit(f'libraries that are not there: {bad}' if bad else 0)
