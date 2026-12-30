# Shared by the Demo's level generators (gen_main_lab.py, gen_destruction_lab.py): entity helpers that write
# scene JSON the engine loads, materials, and the first-person player copied from FirstPerson.scene.json.
import json, math, copy
import os
ROOT=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'projects', 'Demo', 'assets', 'scenes') + os.sep
fp=json.load(open(ROOT+'FirstPerson.scene.json'))
ents=[]; n=[0]; prefix=['5c1e']
def begin(id_prefix):
    """A new level: its entities' ids start with id_prefix (4 hex digits, unique per level)."""
    ents.clear(); n[0]=0; prefix[0]=id_prefix
def nid():
    n[0]+=1; return prefix[0] + '%012x' % n[0]
def quat_y(deg):
    a=math.radians(deg)/2; return [0.0, round(math.sin(a),6), 0.0, round(math.cos(a),6)]
def ent(tag, pos, scale=(1,1,1), model='builtin:cube', mat='', tint=(255,255,255,255), yaw=0, static=True,
        body='static', shape='box', trigger=False, shadow=True, parent=None, extra=None):
    e={'Id':nid(),'Tag':tag,'Transform':{'position':[round(v,4) for v in pos],'rotation':quat_y(yaw),'scale':[round(v,4) for v in scale]}}
    if model:
        mr={'material':mat,'model':model,'tint':list(tint)}
        if static: mr['static']=True
        if not shadow: mr['castShadow']=False
        e['MeshRenderer']=mr
    if body:
        e['RigidBody']={'density':1.0,'friction':0.6,'lockRotation':False,'restitution':0.0,'type':body}
        e['Collider']={'halfExtents':[0.5,0.5,0.5],'radius':0.5,'shape':shape,'trigger':trigger}
    if parent: e['Parent']=parent
    if extra: e.update(extra)
    ents.append(e); return e
def box(tag, x0,y0,z0,x1,y1,z1, **k):  # an axis-aligned block by its corners
    return ent(tag, ((x0+x1)/2,(y0+y1)/2,(z0+z1)/2), (x1-x0,y1-y0,z1-z0), **k)
def prop(tag, pos, scale, model='builtin:cube', mat='', tint=(255,255,255,255), density=100.0, shape='box', yaw=0):
    e=ent(tag,pos,scale,model,mat,tint,yaw=yaw,static=False,body='dynamic',shape=shape)
    e['RigidBody']['density']=density
    e['Pickup']={'holdOffset':[0,0,0],'holdRotation':[0,0,0],'name':tag,'twoHanded':max(scale)>0.9}
    return e
# Breakables (the Destruction plugin): each points at a fracture asset in fracture/ (made in Fracture mode, Shift+6).
def breakable(asset, strength, spread=0.35, anchor='none'):
    return {'asset':'fracture/%s.fracture.json' % asset,'strength':strength,'spread':spread,'anchor':anchor,'effect':''}
def light(tag,pos,color,intensity=6.0,rng=9.0,bulb=True):
    e=ent(tag,pos,(0.25,0.25,0.25),'builtin:sphere' if bulb else None,'',tuple(color[:3])+(255,),static=False,body=None,shadow=False)
    e['Light']={'color':list(color[:3])+[255],'flicker':0,'intensity':intensity,'radius':0.1,'range':rng}
    return e
def sign(text,pos,radius=4.0):
    ent('Sign',pos,(0.12,1.3,0.12),'builtin:cube','materials/Wood.mat.json',(170,140,100,255),body=None)
    ent('SignBoard',(pos[0],pos[1]+0.75,pos[2]),(1.0,0.5,0.08),'builtin:cube','',(235,225,190,255),body=None,
        extra={'Script':{'path':'sign.swag','args':{'text':text,'radius':radius}}})

STONE='materials/Stone.mat.json'; WOOD='materials/Wood.mat.json'; BLOCK='engine:materials/Blockout.mat.json'
TILE='materials/PolishedTiles.mat.json'; PAVE='materials/WetPavers.mat.json'; POND='materials/Pond.material.glsl'

def player(pos):
    """The first-person player (walk, look, E / X use and pick up) from FirstPerson.scene, with its children."""
    src=next(e for e in fp['entities'] if e.get('Tag')=='FirstPersonPlayer')
    kids=[e for e in fp['entities'] if e.get('Parent')==src['Id']]
    p=copy.deepcopy(src); p['Id']=nid(); p['Transform']['position']=list(pos); ents.append(p)
    for k in kids:
        c=copy.deepcopy(k); c['Id']=nid(); c['Parent']=p['Id']; ents.append(c)
    return p

def save(name, world):
    json.dump({'version':2,'world':world,'entities':ents}, open(ROOT+name,'w'), indent=1)
    print(name, len(ents), 'entities')
