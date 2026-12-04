"""Build grip-space contour meshes from the pinned WebXR Input Profiles GLBs.
Usage: python tools/build_controller_references.py <directory of profile-left/right.glb>
See mod/assets/controllers/LICENSE.md and provenance.json for sources and SHA-256.
"""
from pathlib import Path
import hashlib, json, math, struct, sys
from collections import defaultdict
ROOT=Path(__file__).resolve().parents[1]
MODELS = [
    ("meta-quest-touch-plus", "QUEST 3 / 3S"),
    ("oculus-touch-v3", "QUEST 2"),
    ("oculus-touch-v2", "QUEST 1 / RIFT S"),
    ("meta-quest-touch-pro", "TOUCH PRO"),
    ("valve-index", "INDEX"),
    ("htc-vive", "VIVE WAND"),
    ("microsoft-mixed-reality", "WINDOWS MR"),
    ("pico-4", "PICO 4"),
]

def identity():
    return [[float(i == j) for j in range(4)] for i in range(4)]

def mul(a, b):
    return [[sum(a[i][k]*b[k][j] for k in range(4)) for j in range(4)] for i in range(4)]

def matrix(node):
    if "matrix" in node:
        return [[node["matrix"][j*4+i] for j in range(4)] for i in range(4)]
    x,y,z,w = node.get("rotation", [0,0,0,1])
    m = [[1-2*(y*y+z*z),2*(x*y-z*w),2*(x*z+y*w),0],
         [2*(x*y+z*w),1-2*(x*x+z*z),2*(y*z-x*w),0],
         [2*(x*z-y*w),2*(y*z+x*w),1-2*(x*x+y*y),0], [0,0,0,1]]
    for i in range(3):
        for j in range(3):
            m[i][j] *= node.get("scale", [1,1,1])[j]
        m[i][3] = node.get("translation", [0,0,0])[i]
    return m

def read_glb(path):
    data = path.read_bytes()
    assert struct.unpack_from("<III", data) == (0x46546C67,2,len(data))
    chunks = {}
    off = 12
    while off < len(data):
        size, typ = struct.unpack_from("<II",data,off)
        chunks[typ] = data[off+8:off+8+size]
        off += 8+size
    doc = json.loads(chunks[0x4E4F534A])
    binary = chunks[0x004E4942]
    assert not doc.get("skins") and not doc.get("extensionsRequired")
    def accessor(index):
        a = doc["accessors"][index]
        assert "sparse" not in a
        bv = doc["bufferViews"][a["bufferView"]]
        assert bv.get("buffer",0) == 0
        fmt = "<"+{5121:"B",5123:"H",5125:"I",5126:"f"}[a["componentType"]]*{"SCALAR":1,"VEC3":3}[a["type"]]
        size = struct.calcsize(fmt)
        offset = bv.get("byteOffset",0)+a.get("byteOffset",0)
        return [struct.unpack_from(fmt,binary,offset+i*bv.get("byteStride",size)) for i in range(a["count"])]
    vertices, triangles, dedup = [], [], {}
    def walk(index, parent):
        node = doc["nodes"][index]
        m = mul(parent,matrix(node))
        if "mesh" in node:
            for primitive in doc["meshes"][node["mesh"]]["primitives"]:
                assert primitive.get("mode",4) == 4
                remap = []
                for p in accessor(primitive["attributes"]["POSITION"]):
                    v = [sum(m[i][j]*p[j] for j in range(3))+m[i][3] for i in range(3)]
                    # Keep glTF/OpenXR right-handed coordinates, in metres.
                    v = tuple(round(v[i],6) for i in range(3))
                    if v not in dedup:
                        dedup[v] = len(vertices)
                        vertices.append(v)
                    remap.append(dedup[v])
                ix = [x[0] for x in accessor(primitive["indices"])] if "indices" in primitive else list(range(len(remap)))
                for i in range(0,len(ix),3):
                    tri = (remap[ix[i]],remap[ix[i+1]],remap[ix[i+2]])
                    if len(set(tri)) == 3:
                        triangles.append(tri)
        for child in node.get("children",[]):
            walk(child,m)
    for node in doc["scenes"][doc.get("scene",0)]["nodes"]:
        walk(node,identity())
    return vertices,triangles


def contour(vertices,triangles):
    # Merge nearby vertices before extracting creases and changing silhouettes.
    cells=defaultdict(list)
    ids={}
    for i,v in enumerate(vertices):
        k=tuple(round(x/.004) for x in v)
        cells[k].append(v)
        ids[i]=k
    indices={k:i for i,k in enumerate(cells)}
    points=[tuple(sum(p[a] for p in group)/len(group) for a in range(3)) for group in cells.values()]
    edges=defaultdict(list)
    seen=set()
    for tri in triangles:
        t=[indices[ids[i]] for i in tri]
        key=tuple(sorted(t))
        if len(set(t))<3 or key in seen: continue
        seen.add(key)
        a,b,c=(points[i] for i in t)
        u=[x-y for x,y in zip(b,a)]; v=[x-y for x,y in zip(c,a)]
        normal=[u[1]*v[2]-u[2]*v[1],u[2]*v[0]-u[0]*v[2],u[0]*v[1]-u[1]*v[0]]
        length=math.sqrt(sum(x*x for x in normal))
        if length<1e-10: continue
        normal=tuple(round(127*x/length) for x in normal)
        for i in range(3): edges[tuple(sorted((t[i],t[(i+1)%3])))].append(normal)
    lines=[]
    for (a,b),ns in sorted(edges.items()):
        n=ns[0]; m=ns[1] if len(ns)>1 else tuple(-x for x in n)
        if n!=m: lines.append((a,b,*n,*m))
    return [tuple(round(x*10000) for x in p) for p in points],lines


def main():
    assets=Path(sys.argv[1])
    info=json.loads((ROOT/'mod/assets/controllers/provenance.json').read_text())
    out=['// Generated from MIT WebXR Input Profiles assets using tools/build_controller_references.py.',
         '#pragma once','namespace fc2vr::reference {','struct Point { short x,y,z; };',
         'struct Edge { unsigned short a,b; signed char nx,ny,nz,mx,my,mz; };',
         'struct Mesh { const Point* points; const Edge* edges; unsigned count; };']
    expected={(m["profile"],m["hand"]):m["sha256"] for m in info["models"]}
    models=[]
    for index,(profile,label) in enumerate(MODELS):
        hands=[]
        for side in ('left','right'):
            path=assets/(profile+'-'+side+'.glb')
            assert hashlib.sha256(path.read_bytes()).hexdigest() == expected[profile,side]
            points,edges=contour(*read_glb(path))
            name='mesh'+str(index)+side
            for typ,suffix,rows in [('Point','P',points),('Edge','E',edges)]:
                out.append('inline constexpr '+typ+' '+name+suffix+'[]={')
                for i in range(0,len(rows),8):
                    out.append(','.join('{'+','.join(map(str,row))+'}' for row in rows[i:i+8])+',')
                out.append('};')
            hands.append('{'+name+'P,'+name+'E,'+str(len(edges))+'}')
        models.append('{"'+label+'",{'+','.join(hands)+'}}')
    out+=['struct Model {const char* label; Mesh hand[2];};',
          'inline constexpr Model models[]={',',\n'.join(models), '};','}']
    (ROOT/'mod/assets/controllers/outlines.h').write_text('\n'.join(out)+'\n',encoding='ascii')
if __name__=='__main__': main()
