#!/usr/bin/env python3
"""Build the actor-reference DB from The Void's Scenes.vfs.

Every scene .xml declares its actors:
  <Actor Type="rigid" Name="G2_BigtreeA1" ID="4159309892" ...>
    <Prefab Filename="G2_BigtreeA.pre" />          # model (varies per instance)
    <Script Filename="tree_Garden2_Abig" />        # gameplay behaviour
    <Properties schema="LimfaTree.xml">            # category (the stable key)
      <property name="TreeType" value="tree_large" />
    </Properties>
  </Actor>

The MODEL/prefab can't classify an object (many tree prefabs share one
category); the SCRIPT and the Limfa* Properties schema can. This maps every
actor Name -> {type, script, category, prefab, interactive} so the live ESP
(which reads the instance name from actor+0x10) can look up what it is.

Usage:
  python scene_refs.py            # summary to stdout
  python scene_refs.py <out.json> # also write name->info JSON
"""
import struct, mmap, re, sys, json, collections, os

VFS = (r"C:\Program Files (x86)\Steam\steamapps\common"
       r"\The Void\data\Scenes.vfs")

# scripts / schemas that mark a Color-interactive or otherwise gameplay object
INTERACTIVE_SCRIPT = ("tree", "vein", "plant", "lympha", "limfa", "freelimfa",
                      "bush", "companioncube", "sister", "kettle", "piano")
INTERACTIVE_SCHEMA = ("Limfa",)  # LimfaTree / LimfaPlant / ...

_open = re.compile(rb'<Actor\b([^>]*)>(.*?)</Actor>', re.S)
_attr = re.compile(rb'(\w+)="([^"]*)"')
_schema = re.compile(rb'<Properties\s+schema="([^"]*)"')
_val = re.compile(rb'<property\s+name="\w+"\s+value="([^"]*)"')
_script = re.compile(rb'<Script\s+Filename="([^"]*)"')
_prefab = re.compile(rb'<Prefab\s+Filename="([^"]*)"')

def _toc(d):
    pos = [4]
    U = lambda: (struct.unpack_from('<I', d, pos[0])[0], pos[0].__add__(4))[0]
    def u():
        v = struct.unpack_from('<I', d, pos[0])[0]; pos[0] += 4; return v
    def b():
        v = d[pos[0]]; pos[0] += 1; return v
    cnt = u(); u(); files = []
    def node(pre):
        nl = b(); name = d[pos[0]:pos[0]+nl].decode('latin1'); pos[0] += nl
        if struct.unpack_from('<I', d, pos[0])[0] == 0:
            u(); cc = u()
            for _ in range(cc): node(pre + name + "/")
        else:
            size = u(); u(); off = u(); u(); pos[0] += 8
            files.append((pre + name, size, off))
    for _ in range(cnt): node("")
    return files

def build(vfs=VFS):
    f = open(vfs, "rb"); d = mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ)
    db = {}
    for path, size, off in _toc(d):
        if not path.endswith(".xml"):
            continue
        scene = path.split("/")[-1]
        data = d[off:off + size]
        for m in _open.finditer(data):
            attrs = {k.decode(): v.decode() for k, v in _attr.findall(m.group(1))}
            body = m.group(2)
            name = attrs.get("Name")
            if not name:
                continue
            sch = _schema.search(body)
            schema = sch.group(1).decode() if sch else ""
            cat = ""
            if sch:
                v = _val.search(body)
                cat = v.group(1).decode() if v else ""
            sc = _script.search(body)
            script = sc.group(1).decode() if sc else ""
            pf = _prefab.search(body)
            prefab = pf.group(1).decode() if pf else ""
            leaf = script.split("/")[-1].lower()
            interactive = (any(s in leaf for s in INTERACTIVE_SCRIPT) or
                           any(s in schema for s in INTERACTIVE_SCHEMA))
            db[name] = {"scene": scene, "type": attrs.get("Type", ""),
                        "script": script, "schema": schema, "category": cat,
                        "prefab": prefab, "interactive": interactive}
    return db

def main():
    db = build()
    interactive = {k: v for k, v in db.items() if v["interactive"]}
    cats = collections.Counter(v["category"] for v in interactive.values() if v["category"])
    print(f"actors: {len(db)}  interactive: {len(interactive)}")
    print("interactive by category:", dict(cats.most_common()))
    scr = collections.Counter(v["script"].split("/")[-1].split("_")[0]
                              for v in interactive.values() if v["script"])
    print("interactive by script prefix:", dict(scr.most_common()))
    if len(sys.argv) > 1:
        json.dump(db, open(sys.argv[1], "w"), indent=0)
        print("wrote", sys.argv[1], os.path.getsize(sys.argv[1]), "bytes")

if __name__ == "__main__":
    # self-check: the Garden2 big tree must resolve to an interactive LimfaTree
    # (its category is tree_big/tree_large depending on the scene variant it was
    # last parsed from -- names are NOT unique across trunk.xml/trunkbright.xml).
    _bt = build().get("G2_BigtreeA1", {})
    assert _bt.get("interactive") and _bt.get("category", "").startswith("tree"), \
        "parse regressed"
    main()
