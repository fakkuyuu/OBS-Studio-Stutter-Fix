from pathlib import Path
import hashlib, zipfile, subprocess, shutil, struct
def check(value, msg):
    if not value:
        raise SystemExit(msg)
def verify(p, expected):
    with open(p,'rb') as f:
        actual = hashlib.file_digest(f,'sha256').hexdigest()
    print(p, actual)
    check(expected == actual, 'Unexpected digest for '+str(p))
verify("stock.zip","18a68c325adbda6f6082d5281021a8d1e35a6432842800618e8690b71925c107")
verify("patch.zip","9fd9660f7b61ff3c784f1f77fca4c69684acc9b078ca718cf03e2df3581efdde")
name = "Pacing-R5.14-Windows-x64-Portable"
root = Path(name)
with zipfile.ZipFile('stock.zip') as stock:
    stock.extractall(root)
exe = root/'bin/64bit/obs64.exe'
check(exe.is_file(), str(list(root.iterdir())[:12]))
verify(exe, "800924d5a9300ff6f0de227cd870bbac86790af5e93899d6740928e2013a359b")
files = set("""bin/64bit/libobs-d3d11.dll
core/win-capture/win-capture.dll
core/win-capture/data/graphics-hook64-pacing.dll
core/win-capture/data/graphics-hook32-pacing.dll
core/win-capture/data/locale/en-US.ini
core/win-capture/data/locale/ja-JP.ini
plugins/pacing-update/pacing-update.dll
PacingUpdate.exe
disable_updater.txt
plugins/pacing-update/data/build.txt
core/obs-qsv11/obs-qsv11.dll
core/obs-qsv11/data/locale/en-US.ini
core/obs-qsv11/data/locale/ja-JP.ini
plugins/pacing-update/data/qsv-build.txt""".splitlines())
with zipfile.ZipFile("patch.zip") as patch:
    names = [n for n in patch.namelist() if not n.endswith('/')]
    check(set(names)==files and len(names)==len(files),repr(names))
    for n in names:
        dest=root/n
        if n.endswith('dll') and not n.endswith('-pacing.dll') and not n.startswith('plugins/'):
            check(dest.exists(),'Missing target '+n)
        data=patch.read(n)
        if n.endswith('build.txt'):
            check(data.strip()==b'14','Expected R5.14')
        if n.endswith(('.exe','.dll')):
            check(data[:2]==b'MZ' and struct.unpack_from('<H',data,struct.unpack_from('<I',data,60)[0]+4)[0]==(332 if 'hook32-' in n else 34404),n)
        dest.parent.mkdir(parents=True,exist_ok=True)
        dest.write_bytes(data)
(root/'portable_mode.txt').write_bytes(b'')
shutil.copyfile('meta/README-Pacing.txt',root/'README-Pacing.txt')
src=root/'source'
src.mkdir()
shutil.copyfile('fork/COPYING',src/'COPYING')
shutil.copyfile('meta/package.py',src/'package.py')
shutil.copyfile('meta/pacing-portable.yml',src/'pacing-portable.yml')
for folder,revision in [('upstream','f2aa9ce69caa7239ef26660b5889de4f53d9880e'),('fork','026dac4d225bd2c9770579c1ec6c88b51882b006')]:
    def git(*args):
        return subprocess.check_output(['git','-C',folder,*args]).decode('utf-8')
    check(git('rev-parse','HEAD').strip()==revision, 'Source revision mismatch')
    modules=git('submodule','status','--recursive')
    check(modules.strip() and all(line.startswith(' ') for line in modules.splitlines()), modules)
    names=git('ls-files','--recurse-submodules','-z').split('\x00')
    with zipfile.ZipFile(src/(folder+'-source.zip'),'w',zipfile.ZIP_DEFLATED,compresslevel=3) as s:
        s.writestr('SOURCE-REVISION.txt',revision+'\n'+modules)
        for n in names:
            if n:
                check('.git' not in Path(n).parts, n)
                s.write(Path(folder)/n, n)
    print(folder, revision, len(names)-1, 'source files')
check(not (root/'config').exists(),'Unexpected configuration')
out = Path("dist")
out.mkdir()
bundle=out/(name+'.zip')
with zipfile.ZipFile(bundle,'w',zipfile.ZIP_DEFLATED,compresslevel=5) as z:
    for p in sorted(root.rglob('*')):
        if p.is_file():
            z.write(p,p.as_posix())
with zipfile.ZipFile(bundle) as z, zipfile.ZipFile('patch.zip') as patch:
    check(z.testzip() is None,'Bad portable ZIP')
    for n in files:
        check(z.read(name+'/'+n)==patch.read(n),n)
    check(z.read(name+'/portable_mode.txt')==b'', 'Missing portable marker')
    check(z.read(name+'/bin/64bit/obs64.exe')==exe.read_bytes(), 'Bad host')
    z.extractall('smoke')
with bundle.open('rb') as f:
    digest=hashlib.file_digest(f,'sha256').hexdigest()
print('Verified portable package',digest,bundle.stat().st_size)
(out/(bundle.name+'.sha256')).write_bytes((digest+'  '+bundle.name+'\n').encode('ascii'))
