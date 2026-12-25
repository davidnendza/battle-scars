# package.py [--install] : build dist/battle_scars-<version>.zip from build/, and with --install copy it into the
# local SWML mods folder. Run after build.bat.
import os, re, shutil, sys, zipfile

root = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
mod_ini = open(os.path.join(root, 'mod.ini'), encoding='utf-8').read()
ver = re.search(r'^version=(.+)$', mod_ini, re.M).group(1).strip()
mid = re.search(r'^id=(.+)$', mod_ini, re.M).group(1).strip()
dll = re.search(r'^dll=(.+)$', mod_ini, re.M).group(1).strip()
files = {n: os.path.join(root, n) for n in ('mod.ini', 'settings.default.ini', 'settings.schema.json', 'README.md', 'CHANGELOG.md', 'LICENSE')}
files[dll] = os.path.join(root, 'build', dll)
for k, v in files.items():
    assert os.path.isfile(v), 'missing ' + v
src = [os.path.join(root, 'CMakeLists.txt')] + [os.path.join(root, 'src', n) for n in os.listdir(os.path.join(root, 'src'))]
newer = [os.path.basename(s) for s in src if os.path.getmtime(s) > os.path.getmtime(files[dll])]
if newer:
    sys.exit('the DLL is older than %s: run build.bat first' % ', '.join(newer))
os.makedirs(os.path.join(root, 'dist'), exist_ok=True)
zpath = os.path.join(root, 'dist', '%s-%s.zip' % (mid, ver))
with zipfile.ZipFile(zpath, 'w', zipfile.ZIP_DEFLATED) as z:
    for arc, full in sorted(files.items()):
        z.write(full, arc)
print('wrote', zpath)
if '--install' in sys.argv:
    dst_dir = os.path.join(os.environ['LOCALAPPDATA'], 'swml', 'mods', mid)
    os.makedirs(dst_dir, exist_ok=True)
    new = os.path.join(dst_dir, dll + '.new')  # the DLL first: the game locks it, and then nothing must change
    shutil.copy2(files[dll], new)
    try:
        os.replace(new, os.path.join(dst_dir, dll))
    except PermissionError:
        os.remove(new)
        sys.exit('the game is running: nothing installed')
    for arc, full in files.items():
        if arc != dll: shutil.copy2(full, os.path.join(dst_dir, arc))
    print('installed to', dst_dir)
