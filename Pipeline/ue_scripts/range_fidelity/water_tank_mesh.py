"""Build a metre-scale riveted service-yard reservoir as one glTF mesh with six finishes."""
from collections import defaultdict
import json, math
from pathlib import Path
import numpy as np

OUT = Path("/mnt/c/Users/confido_employee/ue_assets_world/waterworks")
TAU=2*math.pi
SURFACES=("Tank","Frame","Footing","Zinc","Valve","Cast")
geo=defaultdict(lambda:[[],[],[],[]])
def vec(*v): return np.array(v, dtype=float)
def unit(v): return v/max(np.linalg.norm(v),1e-12)
def up(a): return vec(math.cos(a),math.sin(a),0.)
def face(mat, points, uv=None, normals=None):
    p=np.asarray(points)
    normal=unit(np.cross(p[1]-p[0],p[2]-p[0]))
    if uv is None:
        u=unit(p[1]-p[0]); v=np.cross(normal,u)
        uv=[(np.dot(i,u),-np.dot(i,v)) for i in p]
    positions,ns,st,index=geo[mat]
    start=len(positions)
    for i,point in enumerate(p):
        x,y,z=point; positions.append((x,z,-y))
        x,y,z=normal if normals is None else normals[i]; ns.append((x,z,-y))
        st.append(uv[i])
    for i in range(1,len(points)-1): index.extend((start,start+i,start+i+1))
def rod(a,b,r,mat="Frame",sides=12,square=False):
    a=np.asarray(a); b=np.asarray(b); axis=unit(b-a)
    ref=vec(0,1,0) if abs(axis[2])>.85 else vec(0,0,1)
    u=unit(np.cross(axis,ref)); v=np.cross(axis,u)
    if square: sides=4
    start=[]; end=[]; norms=[]
    for i in range(sides):
        angle=TAU*i/sides+(math.pi/4 if square else 0)
        n=u*math.cos(angle)+v*math.sin(angle)
        start.append(a+r*n); end.append(b+r*n); norms.append(n)
    for i in range(sides):
        j=(i+1)%sides
        face(mat,[start[i],start[j],end[j],end[i]],normals=None if square else [norms[i],norms[j],norms[j],norms[i]])
    face(mat,start[::-1]); face(mat,end)
def rings(mat, profile,n=96,shell=False):
    for row,((r0,z0),(r1,z1)) in enumerate(zip(profile,profile[1:])):
        for i in range(n):
            a=up(TAU*i/n); b=up(TAU*(i+1)/n)
            na=unit(a*(z1-z0)+vec(0,0,r0-r1)); nb=unit(b*(z1-z0)+vec(0,0,r0-r1))
            points=[a*r0+vec(0,0,z0),b*r0+vec(0,0,z0),b*r1+vec(0,0,z1),a*r1+vec(0,0,z1)]
            uv=[(i/n,1),( (i+1)/n,1),((i+1)/n,0),(i/n,0)] if shell else None
            face(mat,points,uv,[na,nb,nb,na])
def hoop(r,z,t,mat="Zinc",facets=8):
    profile=[(r+t*math.cos(TAU*j/facets),z+t*math.sin(TAU*j/facets)) for j in range(facets+1)]
    rings(mat,profile,80)
def box(center,size,mat):
    c=np.asarray(center); h=np.asarray(size)*.5
    corners=[c+h*vec(x,y,z) for z in (-1,1) for x,y in [(-1,-1),(1,-1),(1,1),(-1,1)]]
    for seq in [(3,2,1,0),(4,5,6,7),(0,1,5,4),(1,2,6,5),(2,3,7,6),(3,0,4,7)]:
        face(mat,[corners[j] for j in seq])
def tank():
    corners=[vec(x,y,0) for x,y in [(-1,-1),(1,-1),(1,1),(-1,1)]]
    def leg(c,z): return c*(1.81-.053*z)+vec(0,0,z)
    for i,c in enumerate(corners):
        d=corners[(i+1)%4]
        foot=leg(c,0)
        box(foot+vec(0,0,.02),(.78,.78,.52),"Footing")
        box(foot+vec(0,0,.302),(.47,.47,.045),"Cast")
        rod(leg(c,.32),leg(c,8.15),.142,"Frame",square=True)
        for dx in (-.165,.165):
            for dy in (-.165,.165):
                v=foot+vec(dx,dy,.324)
                rod(v,v+vec(0,0,.053),.032,"Zinc",6)
        for lo,hi in ((.48,4.14),(4.14,7.93)):
            rod(leg(c,lo),leg(d,hi),.038,"Frame",square=True)
            rod(leg(d,lo),leg(c,hi),.038,"Frame",square=True)
            rod(leg(c,hi),leg(d,hi),.072,"Frame",square=True)
    # Feed riser, floor elbow, flange pairs and the external cast-iron valve wheel.
    rod((0,0,.21),(0,0,7.34),.157,"Frame",24)
    rod((0,0,.4),(0,-1.98,.4),.16,"Frame",20)
    rod((0,-1.98,-.15),(0,-1.98,.40),.16,"Frame",20)
    for z in (.83,.91,1.39,1.46,3.2,5.94):
        rod((0,0,z),(0,0,z+.042),.22,"Cast",30)
        for j in range(8):
            v=.193*up(j*TAU/8)+vec(0,0,z+.042)
            rod(v,v+vec(0,0,.025),.019,"Zinc",6)
    rod((0,0,1.1),(0,-.43,1.1),.07,"Cast",16)
    wheel=[vec(.265*math.cos(i*TAU/32),-.45,1.1+.265*math.sin(i*TAU/32)) for i in range(32)]
    for i in range(32): rod(wheel[i],wheel[(i+1)%32],.017,"Valve",8)
    for p in wheel[::8]: rod((0,-.45,1.1),p,.015,"Valve")
    # The bowl, stamped tank courses, folded eaves and raised roof seams.
    rings("Frame",[(.18,6.85),(.65,7.0),(1.66,7.42),(2.46,8.04)])
    rings("Tank",[(2.46,8.04),(2.46,11.34)],128,True)
    for z in (8.045,9.145,10.245,11.335): hoop(2.46,z,.018,"Frame")
    rings("Zinc",[(2.53,11.30),(2.57,11.37),(2.53,11.43),(.22,12.32),(.15,12.35)])
    for i in range(28):
        n=up(i*TAU/28)
        rod(n*2.51+vec(0,0,11.44),n*.22+vec(0,0,12.334),.012,"Zinc",6)
    rod((0,0,12.27),(0,0,12.66),.17,"Cast",32)
    rings("Zinc",[(.26,12.64),(.26,12.69),(.025,12.78)])
    # Rolled edge and two guard rails around a steel maintenance walkway.
    rings("Frame",[(2.46,7.99),(2.86,7.99),(2.86,8.095),(2.46,8.095)])
    for i in range(32):
        n=up(TAU*i/32)
        rod(2.79*n+vec(0,0,8.08),2.79*n+vec(0,0,9.01),.024,"Zinc",10)
        if i%4==0: rod(2.82*n+vec(0,0,8.02),1.85*n+vec(0,0,7.41),.044,"Frame",square=True)
    for z in (8.50,9.01): hoop(2.79,z,.027)
    # Outer ladder, standoff brackets and the curved upper safety cage.
    for x in (-.235,.235):
        rod((x,-2.69,.24),(x,-2.69,9.06),.026,"Zinc",12)
    for z in np.arange(.4,8.98,.29):
        rod((-.235,-2.69,z),(.235,-2.69,z),.017,"Zinc",10)
    for z in (2.,4.14,6.0,7.92):
        for x in (-.235,.235):
            rod((x,-2.69,z),(x,-(1.81-.053*z),z),.032,"Frame",square=True)
        rod(leg(corners[0],z),leg(corners[1],z),.045,"Frame",square=True)
    cage=lambda a,z: vec(.34*math.cos(a),-2.69-.52*math.sin(a),z)
    for z in np.arange(3.30,8.95,.85):
        for j in range(16): rod(cage(j*math.pi/16,z),cage((j+1)*math.pi/16,z),.013,"Zinc",6)
    for j in (1,4,8,12,15): rod(cage(j*math.pi/16,3.3),cage(j*math.pi/16,8.95),.012,"Zinc",6)

def export():
    gltf={"asset":{"version":"2.0"},"bufferViews":[],"accessors":[],"images":[],"textures":[],"materials":[]}
    data=bytearray(); prim=[]
    def add(values,typ,dtype):
        array=np.asarray(values,dtype=dtype)
        while len(data)%4: data.append(0)
        gltf["bufferViews"].append({"buffer":0,"byteOffset":len(data),"byteLength":array.nbytes})
        data.extend(array.tobytes())
        gltf["accessors"].append({"bufferView":len(gltf["bufferViews"])-1,"count":len(array),"type":typ,"componentType":5126 if dtype=="<f4" else 5125,"min":np.atleast_1d(array.min(axis=0)).tolist(),"max":np.atleast_1d(array.max(axis=0)).tolist()})
        return len(gltf["accessors"])-1
    def tex(filename):
        i=len(gltf["images"]); gltf["images"].append({"name":Path(filename).stem,"uri":filename})
        gltf["textures"].append({"source":i}); return {"index":i}
    for mat in SURFACES:
        pbr={}; m={"name":"Waterworks_"+mat,"pbrMetallicRoughness":pbr}
        if mat in ("Tank","Frame","Footing"):
            pbr.update(baseColorTexture=tex(mat+"_Base.jpg"),metallicRoughnessTexture=tex(mat+"_ORM.png"))
            m["normalTexture"]=tex(mat+"_Normal.png")
        else:
            rgb,metal,rough={"Zinc":((.34,.38,.36),.76,.49),"Valve":((.31,.056,.025),.38,.61),"Cast":((.095,.103,.093),.68,.57)}[mat]
            pbr.update(baseColorFactor=[*rgb,1],metallicFactor=metal,roughnessFactor=rough)
        pi=len(gltf["materials"]); gltf["materials"].append(m)
        vs,ns,uv,idx=geo[mat]
        prim.append({"material":pi,"attributes":{"POSITION":add(vs,"VEC3","<f4"),"NORMAL":add(ns,"VEC3","<f4"),"TEXCOORD_0":add(uv,"VEC2","<f4")},"indices":add(idx,"SCALAR","<u4")})
    gltf.update(buffers=[{"uri":"Reservoir.bin","byteLength":len(data)}],meshes=[{"name":"SM_AlderCreekReservoir","primitives":prim}],nodes=[{"mesh":0,"name":"SM_AlderCreekReservoir"}],scenes=[{"nodes":[0]}],scene=0)
    (OUT/"Reservoir.bin").write_bytes(data); (OUT/"Reservoir.gltf").write_text(json.dumps(gltf))
if __name__=="__main__":
    tank(); export(); print(sum(len(v[3])//3 for v in geo.values()),"triangles")
