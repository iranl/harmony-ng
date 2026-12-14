"""Validate the release bundle and create separate source and submission archives."""
from pathlib import Path
from zipfile import ZipFile, ZIP_DEFLATED
from hashlib import sha256
import json
import shutil
import subprocess
from PIL import Image

root = Path(__file__).resolve().parents[1]
assert Path.cwd() == root, "Run from the project directory"
pkg = json.loads(Path("package.json").read_text())
release = "Harmony-NG-" + pkg["version"]
dist = Path("dist")
dist.mkdir(exist_ok=True)
pbw = Path("build/harmony-pebble.pbw")
dims = dict(aplite=(144,168), basalt=(144,168), chalk=(180,180), diorite=(144,168),
            emery=(200,228), flint=(144,168), gabbro=(260,260))
assert pbw.stat().st_size < 4400000
with ZipFile(pbw) as z:
    assert not z.testzip()
    info = json.loads(z.read("appinfo.json"))
    assert info["uuid"] == pkg["pebble"]["uuid"]
    assert info["versionLabel"] == pkg["version"]
    assert info["usesPermissions"] == pkg["pebble"]["usesPermissions"]
    assert set(info["targetPlatforms"]) == set(dims)
    assert z.read("pebble-js-app.js") == Path("build/pebble-js-app.js").read_bytes()
    for name in dims:
        assert z.read(name+"/pebble-app.bin")
        assert z.read(name+"/app_resources.pbpack")
        assert json.loads(z.read(name+"/manifest.json"))
subprocess.run(["node","test/phone.test.js","build/pebble-js-app.js"],check=True)
expected = {"icon-80.png": (80,80), "icon-144.png": (144,144), "banner.png": (720,320)}
for name, size in dims.items():
    for screen in ("navigate","activities","remote","volume","playback"):
        expected[f"screenshots/{name}_{screen}.png"] = size
for name,size in expected.items():
    file = Path("store",name)
    assert file.stat().st_size < 4400000
    with Image.open(file) as im:
        assert im.size == size and im.format == "PNG", name
        im.verify()
for name in dims:
    assert len({sha256(p.read_bytes()).digest() for p in Path("store/screenshots").glob(name+"_*.png")}) == 5, name
output = dist / (release+".pbw")
shutil.copyfile(pbw,output)
kit = dist / (release+"-Appstore.zip")
source = dist / (release+"-Source.zip")
def digest(file):
    return sha256(file.read_bytes()).hexdigest()+"  "+file.name+"\n"
with ZipFile(kit, "w", ZIP_DEFLATED) as z:
    z.write(output,output.name)
    z.write("INSTALL.md")
    z.writestr("SHA256SUMS.txt",digest(output))
    for name in [*expected,"SUBMIT.md","description.txt","release-notes.txt"]:
        z.write(Path("store",name),name)
with ZipFile(source, "w", ZIP_DEFLATED) as z:
    for name in ("src","test","resources","store","tools","README.md","INSTALL.md","Dockerfile",
                 ".dockerignore",".gitignore","wscript","package.json"):
        path = Path(name)
        for p in sorted(path.rglob("*")) if path.is_dir() else [path]:
            if p.is_file() and "__pycache__" not in p.parts:
                z.write(p, "harmony-pebble/"+p.as_posix())
for file in (source,kit):
    with ZipFile(file) as z:
        assert not z.testzip()
        print(file,len(z.namelist()),"files")
with ZipFile(kit) as z:
    assert z.read(output.name) == pbw.read_bytes()
sums = "".join(map(digest,(output,kit,source)))
(dist/"SHA256SUMS.txt").write_text(sums,encoding="ascii")
print(sums)
