"""Import the iOS photo measurements at bundle time."""
import json, re, pathlib
src = pathlib.Path('../input-editor/src/photos.rs').read_text()
photos = {}
for name,w,h,key in re.findall(r'"products/([\w-]+).png",\s*(\d+),\s*(\d+),\s*(\w+)', src):
    block = src.split('const '+key+':')[1].split('];')[0]
    keys = {k.lower():[int(x),int(y)] for k,x,y in re.findall(r'\("([^"]+)", (\d+), (\d+)\)',block)}
    assert keys
    photos[name] = dict(width=int(w),height=int(h),keys=keys)
art = json.loads(pathlib.Path('../../plugins/ps3-bd-remote/artwork.json').read_text())
photos['ps3-bd'] = dict(width=art['width'],height=art['height'],keys=art['hotspots'])
assert len(photos)==8
home = photos["harmony-companion"]["keys"]
assert home["ha1"][0] == home["ha2"][0] < home["rockerup"][0] == home["rockerdown"][0] < home["ha3"][0] == home["ha4"][0]
assert home["ha1"][1] == home["rockerup"][1] == home["ha3"][1] < home["ha2"][1] == home["rockerdown"][1] == home["ha4"][1]
print(json.dumps(photos))
