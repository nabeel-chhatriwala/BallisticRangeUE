"""Bake the tank's unique lap joints, chalking, oxide bleed, lettering and PBR response."""
from pathlib import Path
import numpy as np
from PIL import Image, ImageDraw, ImageFont

out = Path("/mnt/c/Users/confido_employee/ue_assets_world/waterworks")
rng = np.random.default_rng(712)
font = "/usr/share/fonts/truetype/dejavu/DejaVuSans-Bold.ttf"
mono = "/usr/share/fonts/truetype/dejavu/DejaVuSansMono.ttf"

def noise(w, h, nx, ny):
    # The cylinder wraps horizontally. Pad the coarse noise with its own edge samples.
    samples = rng.integers(0, 256, (ny, nx), dtype=np.uint8)
    padded = np.pad(samples, ((0,0),(2,2)), mode="wrap")
    im = Image.fromarray(padded).resize((round(w*(nx+4)/nx), h), Image.Resampling.BICUBIC)
    left = round(2*w/nx)
    return np.asarray(im.crop((left,0,left+w,h))).astype(np.float32)/255

def mix(color, paint, amount):
    return color + (np.asarray(paint, np.float32) - color)*np.asarray(amount)[...,None]

def save_maps(name, color, rough, metal, height, strength):
    Image.fromarray(np.uint8(np.clip(color,0,255))).save(out/(name+"_Base.jpg"), quality=96, subsampling=0)
    one = np.ones_like(height)
    orm = np.stack([one, np.broadcast_to(rough,height.shape), np.broadcast_to(metal,height.shape)],axis=-1)
    Image.fromarray(np.uint8(np.clip(orm,0,1)*255)).save(out/(name+"_ORM.png"))
    dy,dx=np.gradient(height)
    n=np.stack([-dx*strength,dy*strength,one],axis=-1)
    n /= np.linalg.norm(n,axis=-1,keepdims=True)
    Image.fromarray(np.uint8((n*.5+.5)*255)).save(out/(name+"_Normal.png"))

def shell():
    w,h=4096,1024
    y,x=np.ogrid[:h,:w]
    broad=noise(w,h,25,6)
    medium=noise(w,h,191,43)
    grain=noise(w,h,1400,360)
    rain=noise(w,h,295,9)
    base=np.array([166,184,168])+((broad-.5)*22+(medium-.5)*10+(grain-.5)*6+(rain-.5)*13)[...,None]
    lower=np.clip((y/h-.7)*3,0,1)
    base=mix(base,[117,125,111],lower*(.2+.3*rain))
    # An old brick-red district band and two narrow pinstripes.
    stripe=((y/h>.727)&(y/h<.824))|((y/h>.70)&(y/h<.709))|((y/h>.84)&(y/h<.845))
    base=mix(base,[143,66,43],stripe*(.76+.20*medium))
    lettering=Image.new("L",(w,h)); draw=ImageDraw.Draw(lettering)
    for center in (w//8,3*w//8,5*w//8,7*w//8):
        for label,yp,sz,face in [("ALDER CREEK",.32,95,font),("W A T E R   D I S T R I C T",.46,30,mono),("07",.585,91,font)]:
            draw.text((center,h*yp),label,anchor="mm",font=ImageFont.truetype(face,sz),fill=255)
        draw.line((center-62,h*.515,center+62,h*.515),fill=225,width=4)
    ink=np.asarray(lettering).astype(np.float32)/255
    base=mix(base,[39,61,61],ink*(.74+.22*medium))
    course=np.mod(y+1,h/3); row=(y//(h/3)) % 2
    joint=np.minimum(course,h/3-course)
    vertical=np.mod(x+row*128,256); seam=np.minimum(vertical,256-vertical)
    edge=np.maximum(np.exp(-joint/2),np.exp(-seam/2.3))
    bead=np.maximum(np.exp(-((joint-2.5)/2.1)**2),np.exp(-((seam-2)/2.2)**2))
    nailsx=np.abs((x+16)%32-16)
    nailsy=np.minimum(abs(course-8),abs(course-(h/3-8)))
    stud=np.clip(1-np.sqrt(nailsx**2+nailsy**2)/3.5,0,1)
    run=np.maximum(np.exp(-course/(13+60*rain))*np.clip((rain-.45)*2.8,0,1), np.exp(-seam/7)*np.clip((medium-.36)*1.4,0,1))
    oxide=np.clip(.62*edge+.75*run+.45*stud+.28*lower*np.clip((medium-.55)*3,0,1),0,.9)*(.45+.55*grain)
    base=mix(base,[107,61,38],oxide)
    rough=np.clip(.59+.15*broad+.15*oxide-.07*ink,0,1)
    height=.7*medium+.5*grain+1.55*bead+2.4*stud
    save_maps("Tank",base,rough,.035+.14*edge,height,.65)

def stock():
    n=1024
    broad=noise(n,n,13,15); chip=noise(n,n,123,94); detail=noise(n,n,670,630)
    stain=noise(n,n,130,8)
    rust=np.clip((broad*.5+chip*.29+stain*.21-.495)*5,0,1)
    painted=np.array([92,108,101])+((broad-.5)*22+(detail-.5)*22)[...,None]
    color=mix(painted,[111,66,40],rust)
    save_maps("Frame",color,.55+.28*rust+.1*detail,.28-.25*rust,1.6*chip+.65*detail,.9)
    concrete=np.array([147,145,132])+((broad-.5)*25+(chip-.5)*25+(detail-.5)*40)[...,None]
    save_maps("Footing",concrete,.77+.2*chip,0.,1.4*chip+detail*1.5,.9)
if __name__ == "__main__":
    shell(); stock()
