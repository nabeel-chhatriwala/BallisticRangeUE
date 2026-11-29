"""Sample clustered flora beside the footpaths and around the waterworks, in landscape coordinates."""
from pathlib import Path
import json, math, random
import numpy as np
from PIL import Image
root=Path("/mnt/c/Users/confido_employee")
here=root/"ue_assets_world/waterworks"
data=root/"ue_scripts/terrain/data"
meta=json.loads((data/"meta.json").read_text())["near"]
heights=np.fromfile(root/"ue_assets_env2/packed_data/near_smooth.r16",dtype="<u2").reshape((meta["size"],)*2)
env=np.array(Image.open(root/"ue_assets_env2/packed_data/T_Env2_NearMask.png"))
splat=np.array(Image.open(root/"BallisticRange/range/data/splat_near.png"))
places=json.loads((root/"ue_scripts/range/dump/places.json").read_text())
rng=random.Random(1721)
def sample(im,x,z):
    return im[int((z+232)*im.shape[0]/256),int((x+128)*im.shape[1]/256)].astype(float)/255.
def height(x,z):
    ix=(22.-z)*4; iy=(x+128.)*4; i=int(ix); j=int(iy)
    a,b=ix-i,iy-j
    q=heights[j:j+2,i:i+2].astype(float)
    return float(((1-b)*((1-a)*q[0,0]+a*q[0,1])+b*((1-a)*q[1,0]+a*q[1,1])-32768)*4./128)
plants=[]
def patch(x,z,length,width,yaw,count,verge=False):
    for _ in range(count):
        t,s=rng.gauss(0,.43),rng.gauss(0,.43)
        if t*t+s*s>1: continue
        along=t*length; cross=s*width
        gx=x+along*math.sin(yaw)+cross*math.cos(yaw)
        gz=z+along*math.cos(yaw)-cross*math.sin(yaw)
        wet,wear,rut,longgrass=sample(env,gx,gz)
        _,soil,stone,forest=sample(splat,gx,gz)
        if max(wear,rut)>.36 or forest>.48 or max(soil,stone)>.64: continue
        if any(abs(p["xf"][-3]-gx)<1.2 and abs(p["xf"][-1]-gz)<1.2 for p in places): continue
        roll=rng.random()
        species="dandelion_01" if roll<.16 else "nettle_plant" if roll<.20 and not verge else "grass_medium_02"
        cm=rng.uniform(10,25) if verge else rng.uniform(18,50)
        if species=="dandelion_01": cm*=.68
        if species=="nettle_plant": cm*=1.18
        plants.append([species,rng.randrange(3),round(-gz*100,2),round(gx*100,2),round(height(gx,gz),2),round(cm,2),rng.randrange(360)])
for along in range(5,99,3):
    # Foot trails have a mown shoulder between the dirt and the taller, irregular grass.
    for sign,x in [(-1,-12+min(along,95)*.081),(1,14-min(along,95)*.015)]:
        if rng.random()<.17: continue
        patch(x+sign*rng.uniform(1.15,2),-along+rng.uniform(-1.5,1.5),rng.uniform(1.1,3.2),.73,.05,rng.randint(9,19),True)
for x,z in [(37,-65),(38.2,-68.7),(40.5,-68),(40.1,-72.3),(36,-70.7),(33,-66.4),(29.3,-68),(35.5,-55),(30.5,-79),(24,-38),(24.6,-34),(22.6,-23),(18.8,-15)]:
    patch(x,z,3.5,1.9,rng.uniform(0,3),rng.randint(24,55))
(here/"plants.json").write_text(json.dumps(plants))
(here/"site.json").write_text(json.dumps({"x":6920,"y":3370,"z":height(33.7,-69.2)}))
print("plants",len(plants),"site height cm",height(33.7,-69.2))
