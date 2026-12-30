# Generates projects/Demo/assets/scenes/main.scene.json: the Snow Lab, a blocked-out science museum (building kit and
# prop shelves in sheltered galleries, an open-sky build template, exhibits, a sunken pool), snowing. Run: python3 tools/gen_main_lab.py
import json, math, copy
import os
ROOT=os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', 'projects', 'Demo', 'assets', 'scenes') + os.sep
fp=json.load(open(ROOT+'FirstPerson.scene.json'))
ents=[]; n=[0]
def nid():
    n[0]+=1; return '5c1e%012x' % n[0]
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

# ---- Ground, 2 m thick, around a sunken pool (x -5..5, z 16..22) south of the entrance ----
box('Ground',-45,-2,-45, 45,0,16, mat=PAVE, tint=(200,200,205,255))
box('Ground',-45,-2,22, 45,0,45, mat=PAVE, tint=(200,200,205,255))
box('Ground',-45,-2,16, -5,0,22, mat=PAVE, tint=(200,200,205,255))
box('Ground',5,-2,16, 45,0,22, mat=PAVE, tint=(200,200,205,255))
box('PoolFloor',-5,-2.2,16, 5,-1.4,22, mat=TILE, tint=(90,140,160,255))
ent('PoolSteps',(0,-0.7,17),(2,1.4,2),'builtin:stairs',STONE,(170,170,175,255),shape='hull')
water=ent('Pool',(0,-0.875,19),(10,1.05,6),'builtin:cube',POND,static=False,trigger=True,shadow=False,
          extra={'WaterVolume':{'density':1000.0,'drag':2.5,'angularDrag':1.5,'current':[0,0,0]}})  # its top: the water's surface; things float or sink

# ---- The hall: x -14..14, z -22..8, walls 5 m; covered galleries (west kit, east props) and exhibits (north) ----
H=5.0
box('WallWest',-14.5,0,-22.5, -14,H,8.5, mat=BLOCK, tint=(225,225,220,255))
box('WallEast',14,0,-22.5, 14.5,H,8.5, mat=BLOCK, tint=(225,225,220,255))
box('WallNorth',-14.5,0,-23, 14.5,H,-22.5, mat=BLOCK, tint=(225,225,220,255))
box('WallSouth',-14.5,0,8, -3,H,8.5, mat=BLOCK, tint=(225,225,220,255))
box('WallSouth',3,0,8, 14.5,H,8.5, mat=BLOCK, tint=(225,225,220,255))
box('Lintel',-3,4,8, 3,H,8.5, mat=BLOCK, tint=(225,225,220,255))
box('HallFloor',-14,0,-22.5, 14,0.05,8, mat=TILE, tint=(205,205,200,255))
for x0,x1 in ((-14,-9),(9,14)):  # gallery roofs, and their columns
    box('GalleryRoof',x0,4.0,-22.5, x1,4.3,8, mat=BLOCK, tint=(200,200,195,255))
for z in (-15,-9,-3,3):
    for x in (-9,9): ent('Column',(x,2.0,z),(0.6,4.0,0.6),'builtin:cylinder',STONE,(215,215,210,255))
box('ExhibitRoof',-9,4.0,-22.5, 9,4.3,-15, mat=BLOCK, tint=(200,200,195,255))
for x in (-6,-2,2,6): ent('Column',(x,2.0,-15),(0.6,4.0,0.6),'builtin:cylinder',STONE,(215,215,210,255))

# ---- The build template: an open-sky platform with a curb, empty: yours ----
box('BuildArea',-7,0.05,-13, 7,0.2,3, mat=BLOCK, tint=(150,175,205,255))
for (x0,z0,x1,z1) in ((-7.3,-13.3,7.3,-13),(-7.3,3,7.3,3.3),(-7.3,-13,-7,3),(7,-13,7.3,3)):
    box('Curb',x0,0.05,z0,x1,0.35,z1, mat=STONE, tint=(240,200,60,255))
sign('Build here! Pad: A grab / place, hold B delete, D-pad left undo',(-5.5,0.65,4.6),6.0)

# ---- West gallery: the building kit (static pieces: grab them with A, they stay where you put them) ----
for i in range(4): ent('WallPanel',(-13.3+0.55*i,1.5,-18),(0.25,3,4),mat=BLOCK,tint=(230,230,225,255))
for i in range(4): ent('FloorTile',(-11.2,0.15+0.22*i,-11.5),(3,0.2,3),mat=BLOCK,tint=(190,190,200,255))
for i in range(2): ent('Ramp',(-12.6+2.4*i,0.55,-6.5),(2,1,3),'builtin:wedge',BLOCK,(200,210,225,255),shape='hull')
for i in range(2): ent('Stairs',(-12.6+2.4*i,0.55,-2.5),(2,1,2),'builtin:stairs',BLOCK,(200,210,225,255),shape='hull')
for i in range(5): ent('Pillar',(-13.2+0.9*i,1.55,1.5),(0.6,3,0.6),'builtin:cylinder',STONE,(220,220,215,255))
for i in range(3): ent('Block',(-12.8+1.3*i,0.55,5.2),(1,1,1),mat=BLOCK,tint=(240,180,90,255))
sign('Building kit: aim, A to grab (hold: whole thing), A to place',(-9.8,0.65,-21.0),5.0)

# ---- East gallery: prop shelves (pickups: grab in Play, move with the pad tools) ----
# Densities (kg/m³) as a whole thing, light enough to carry: hollow crates, empty barrels, balls and cones float in
# the pool (water 1000), glass beakers sink.
def rack(z):
    for y in (0.05,1.0,1.95): box('Shelf',11.8,y,z-2, 13.6,y+0.08,z+2, mat=WOOD, tint=(170,130,90,255))
    for dz in (-1.95,1.95):
        for x in (11.85,13.55): box('ShelfPost',x-0.05,0,z+dz-0.05, x+0.05,2.05,z+dz+0.05, mat=WOOD, tint=(120,90,60,255), body=None)
    return z
glow=['materials/GlowCyan.mat.json','materials/GlowGreen.mat.json','materials/GlowMagenta.mat.json','materials/GlowAmber.mat.json']
for k,z in enumerate((-17,-9,-1,6)):
    rack(z)
    for j in range(3): # bottom: crates and barrels
        if k%2==0: prop('Crate',(12.7,0.45,z-1.3+1.3*j),(0.7,0.7,0.7),mat=WOOD,tint=(216,170+15*j,97,255),density=150)['Destructible']=breakable('Crate',300)
        else: prop('Barrel',(12.7,0.53,z-1.3+1.3*j),(0.6,0.85,0.6),'builtin:cylinder',STONE,(150,110,70,255),160)
    for j in range(4): # middle: balls and cones
        if k%2==0: prop('Ball',(12.7,1.3,z-1.5+1.0*j),(0.45,0.45,0.45),'builtin:sphere','',(230,80+40*j,70,255),150,'sphere')
        else: prop('Cone',(12.7,1.38,z-1.5+1.0*j),(0.4,0.6,0.4),'builtin:cone','',(250,120,30,255),300)
    for j in range(5): # top: glowing beakers
        prop('Beaker',(12.7,2.22,z-1.6+0.8*j),(0.22,0.36,0.22),'builtin:cylinder',glow[(j+k)%4],density=1800)
sign('Prop shelves: E / X picks up in Play; A grabs while editing',(9.8,0.65,-21.0),5.0)

# ---- North: the exhibits (sheltered), lit ----
box('ExhibitFloor',-9,0.05,-22.5, 9,0.12,-15, mat=TILE, tint=(60,65,80,255))
for x,tag,model,mat,tint,scale,lc in ((-5,'Planet','builtin:sphere','',(60,110,200,255),(1.2,1.2,1.2),(120,160,255)),
                                      (0,'Reactor','builtin:cylinder','materials/GlowCyan.mat.json',(255,255,255,255),(0.8,1.6,0.8),(80,220,255)),
                                      (5,'Volcano','builtin:cone','materials/Sandstone.mat.json',(170,110,80,255),(1.4,1.3,1.4),(255,140,60))):
    ent('Plinth',(x,0.6,-19),(1.6,1.0,1.6),mat=TILE,tint=(235,235,240,255))
    ent(tag,(x,1.1+scale[1]/2,-19),scale,model,mat,tint)
    light(tag+'Light',(x,3.6,-18.2),lc,8.0,7.0)
    ent('Bench',(x,0.25,-16.4),(1.8,0.4,0.5),mat=WOOD,tint=(150,110,70,255))
sign('Exhibits: snow falls on the open middle, not under the roofs',(0,0.65,-14.2),4.0)

# ---- Outside, west of the entrance: things to break (a brick wall, a glass pane, heavy balls to throw at them) ----
wall=ent('BrickWall',(-10,1.0,12),(4,2,0.25),mat=STONE,tint=(180,95,75,255),static=False,extra={'Destructible':breakable('BrickWall',400,0.2,'ground')})
wall['RigidBody']['density']=1800.0 # what its bricks weigh once they come loose (static until then)
ent('GlassFrame',(-6.0,0.1,12),(2.2,0.2,0.3),mat=WOOD,tint=(120,90,60,255))
ent('GlassPane',(-6.0,0.95,12),(2.0,1.5,0.05),mat='materials/PolishedTiles.mat.json',tint=(190,225,235,255),static=False,
    extra={'Destructible':breakable('GlassPane',40,0.25)})['RigidBody']['density']=2500.0
for j in range(3): prop('Cannonball',(-8.0+0.6*j,0.3,9.6),(0.5,0.5,0.5),'builtin:sphere','',(60,60,66,255),180,'sphere')
for j in range(2): # Bomb.prefab.json's own: picked up, the fuse is lit (bomb.swag)
    b=prop('Bomb',(-7.6+0.5*j,0.2,10.4),(0.35,0.35,0.35),'builtin:sphere','',(45,45,50,255),250,'sphere')
    b['Script']={'path':'bomb.swag','args':{}}
sign('Breakables: hold E to wind up a throw (or shove a crate off a shelf). Bombs: picking one up lights it',(-12.6,0.65,9.6),4.0)

# ---- Gallery lamps ----
for z in (-18,-10,-2,5):
    light('GalleryLamp',(-11.5,3.6,z),(255,214,170),6.0,9.0)
    light('GalleryLamp',(11.5,3.6,z),(200,220,255),6.0,9.0)

# ---- Outside: snowy pines, benches by the pool ----
for (x,z,s) in ((-20,14,1.0),(-24,4,1.3),(-19,-12,1.1),(-25,-24,1.4),(20,12,1.2),(25,0,1.0),(21,-16,1.3),(26,-28,1.1),(-12,28,1.2),(10,30,1.4),(0,34,1.0)):
    ent('PineTrunk',(x,0.6*s,z),(0.35*s,1.2*s,0.35*s),'builtin:cylinder',WOOD,(110,80,55,255))
    ent('Pine',(x,1.2*s+1.6*s,z),(2.2*s,3.2*s,2.2*s),'builtin:cone','',(40,85,55,255),shape='hull')
for x in (-7.5,7.5): ent('Bench',(x,0.25,19),(0.5,0.4,2.2),mat=WOOD,tint=(150,110,70,255))
sign('The pool: throw things in, crates and balls float',(-6.5,0.65,14.5),4.0)

# ---- The player: the first-person one (walk, look, E / X use and pick up), from FirstPerson.scene ----
src={e['Id']:e for e in fp['entities']}
player=next(e for e in fp['entities'] if e.get('Tag')=='FirstPersonPlayer')
kids=[e for e in fp['entities'] if e.get('Parent')==player['Id']]
p=copy.deepcopy(player); p['Id']=nid(); p['Transform']['position']=[0,1.0,6.0]; ents.append(p)
for k in kids:
    c=copy.deepcopy(k); c['Id']=nid(); c['Parent']=p['Id']; ents.append(c)

world={
 'sky':{'cloudCover':0.7,'cloudSpeed':1.0,'date':[2026,12,21],'drivesLight':True,'enabled':True,'latitude':47.6,'longitude':-122.3,
        'sunSize':1.0,'timeOfDay':13.5,'timeRunning':False,'timeScale':60.0,'utcOffset':-8.0},
 'fogColor':[200,206,215,255],'fogDensity':0.006,'fogHeight':40,
 'weather':{'enabled':True,'rain':0.0,'underClouds':False,'wetness':0.0,'slant':[0.8,0.3],'snow':0.35,'snowCover':0.7,
            'snowDepth':0.2,'flakeDensity':2.0,'windStreaks':0.4,'snowSides':0.5,'snowDrifts':1.0,'sprayAmount':1.0,'meltWater':0.8},
}
json.dump({'version':2,'world':world,'entities':ents}, open(ROOT+'main.scene.json','w'), indent=1)
print(len(ents),'entities')
