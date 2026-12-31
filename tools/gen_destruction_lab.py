# Generates projects/Demo/assets/scenes/Destruction.scene.json: the Destruction Lab. A two-storey brick house to bring
# down (ground-floor walls anchored to the ground, everything above resting on them, so knock out the walls and the
# floors fall and shatter), sledgehammers, bombs, a crate tower, a glass row. Run: python3 tools/gen_destruction_lab.py
import sys, os
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from levelkit import *
begin('de57')

def breakable(asset, strength, spread=0.25, anchor='none'):
    return {'asset':'fracture/%s.fracture.json' % asset,'strength':strength,'spread':spread,'anchor':anchor,'effect':''}
BRICK=(178,92,72,255); CONCRETE=(170,168,162,255)

def part(tag, x0,y0,z0,x1,y1,z1, asset, strength, ground, density, tint=BRICK, spread=0.25):
    """A piece of the house: on the ground it's static and its bottom row holds on; above, it rests on what's under it."""
    e=box(tag, x0,y0,z0,x1,y1,z1, mat=STONE, tint=tint, static=False, body='static' if ground else 'dynamic',
          extra={'Destructible':breakable(asset, strength, spread, 'ground' if ground else 'none')})
    e['RigidBody']['density']=density
    return e

# ---- Ground ----
box('Ground',-40,-2,-40, 40,0,40, mat=PAVE, tint=(185,185,180,255))

# ---- The house: 6 x 6 m, two storeys of 3 m, 0.3 m brick walls, concrete floors (x -3..3, z -15..-9) ----
def storey(y, ground):
    part('WallBack', -3,y,-15, 3,y+3,-14.7, 'HouseWall', 2500, ground, 1800)
    part('WallLeft', -3,y,-14.7, -2.7,y+3,-9.3, 'HouseSide', 2500, ground, 1800)
    part('WallRight', 2.7,y,-14.7, 3,y+3,-9.3, 'HouseSide', 2500, ground, 1800)
    if ground: # the door: two pieces of wall and a concrete beam resting across them
        part('WallFront', -3,y,-9.3, -0.7,y+2.6,-9.0, 'HouseFront', 2500, True, 1800)
        part('WallFront', 0.7,y,-9.3, 3,y+2.6,-9.0, 'HouseFront', 2500, True, 1800)
        part('Lintel', -3,y+2.6,-9.3, 3,y+3,-9.0, 'HouseLintel', 2500, False, 2200, CONCRETE)
    else:
        part('WallFront', -3,y,-9.3, 3,y+3,-9.0, 'HouseWall', 2500, False, 1800)
    part('Floor' if y+3 < 6 else 'Roof', -3,y+3,-15, 3,y+3.3,-9, 'HouseSlab', 4000, False, 2400, CONCRETE, 0.2)
storey(0.0, True)
storey(3.3, False)
sign('The house: ground-floor walls hold up everything above. Knock them out (sledgehammer: LMB, bombs: pick up, throw)',(-4.5,0.65,-6.5),5.0)

# ---- The armoury: sledgehammers on a table, bombs in a tray ----
box('Table',-2.2,0,-2.6, 2.2,0.8,-1.6, mat=WOOD, tint=(150,110,70,255))
for x in (-1.4,-0.4):
    hammer=json.load(open(ROOT+'../prefabs/Sledgehammer.prefab.json'))['entities']
    ids={e['Id']:nid() for e in hammer}
    for e in copy.deepcopy(hammer):
        e['Id']=ids[e['Id']]
        if 'Parent' in e: e['Parent']=ids[e['Parent']]
        else: e['Transform']['position']=[x,0.9,-2.1]; e['Transform']['rotation']=quat_y(90)
        ents.append(e)
for j in range(4):
    b=prop('Bomb',(0.6+0.35*j,0.98,-2.1),(0.35,0.35,0.35),'builtin:sphere','',(45,45,50,255),250,'sphere')
    b['Script']={'path':'bomb.swag','args':{}}
sign('Sledgehammer: pick up (E, both hands), LMB / RT swings. Bomb: picking it up lights it',(2.8,0.65,-2.1),4.0)

# ---- A crate tower and a row of glass, west ----
for i in range(5):
    for j in range(2):
        c=prop('Crate',(-12+0.75*j,0.35+0.7*i,-8),(0.7,0.7,0.7),mat=WOOD,tint=(216,175,97,255),density=150)
        c['Destructible']=breakable('Crate',300,0.35)
for k in range(3):
    ent('GlassFrame',(-12,0.1,-14+2.6*k-2.6),(2.2,0.2,0.3),mat=WOOD,tint=(120,90,60,255))
    g=ent('GlassPane',(-12,0.95,-14+2.6*k-2.6),(2.0,1.5,0.05),mat=TILE,tint=(190,225,235,255),static=False,yaw=90,
          extra={'Destructible':breakable('GlassPane',40,0.25)})
    g['RigidBody']['density']=2500.0

# ---- A lone brick wall to practise on, east ----
w=ent('BrickWall',(10,1.0,-10),(4,2,0.25),mat=STONE,tint=BRICK,static=False,extra={'Destructible':breakable('BrickWall',400,0.2,'ground')})
w['RigidBody']['density']=1800.0

# ---- The office block, east: a Structure (it holds itself up, and comes down under its own weight) ----
# 12 x 8 m, three storeys of concrete columns and floor slabs, brick walls round the back and sides, an open shop front,
# a balcony off the first floor held up only by the slab beside it. Every part is a child of 'OfficeBlock', whose
# Structure links what touches, holds it all where it stands, and works out what each part carries: knock out ground
# floor columns and the load moves to the rest until one gives way, and what loses its support comes down.
office=ent('OfficeBlock',(20,0,-28),model=None,body=None,extra={'Structure':{'carries':4000.0,'crumble':0.5,'delay':0.3,'overhang':1.6}})
OX,OZ=14.0,-32.0; STOREY=3.5; COLS=[OX+4*i for i in range(4)]; ROWS=[OZ+4*j for j in range(3)]
def opart(tag, x0,y0,z0,x1,y1,z1, asset, strength, density, tint=CONCRETE, spread=0.25):
    e=box(tag, x0-20,y0,z0+28,x1-20,y1,z1+28, mat=STONE, tint=tint, static=False, body='dynamic', parent=office['Id'],
          extra={'Destructible':breakable(asset, strength, spread, 'ground')})
    e['RigidBody']['density']=density
    return e
for k in range(3):
    y=k*STOREY
    for x in COLS:
        for z in ROWS: opart('OfficeColumn', x-0.2,y,z-0.2, x+0.2,y+3.2,z+0.2, 'OfficeColumn', 4000, 2400)
    for i in range(3):
        for j in range(2): opart('OfficeFloor' if k<2 else 'OfficeRoof', COLS[i],y+3.2,ROWS[j], COLS[i+1],y+3.5,ROWS[j+1], 'OfficeSlab', 6000, 2400, spread=0.2)
    for i in range(3): # walls between the columns: the back, and the front above the shop
        opart('OfficeWall', COLS[i]+0.2,y,ROWS[0]-0.125, COLS[i+1]-0.2,y+3.2,ROWS[0]+0.125, 'OfficeWall', 2500, 1800, BRICK)
        if k>0: opart('OfficeWall', COLS[i]+0.2,y,ROWS[2]-0.125, COLS[i+1]-0.2,y+3.2,ROWS[2]+0.125, 'OfficeWall', 2500, 1800, BRICK)
    for x in (COLS[0],COLS[3]): # the sides
        for j in range(2):
            e=opart('OfficeWall', x-0.125,y,ROWS[j]+0.2, x+0.125,y+3.2,ROWS[j+1]-0.2, 'OfficeWall', 2500, 1800, BRICK)
            e['Transform']['scale']=[3.6,3.2,0.25]; e['Transform']['rotation']=quat_y(90) # the wall asset is cut 3.6 wide: turned
opart('OfficeBalcony', COLS[1]+0.5,STOREY+3.2,ROWS[2], COLS[2]-0.5,STOREY+3.45,ROWS[2]+1.5, 'OfficeBalcony', 3000, 2400)
sign('The office block: a Structure. Columns carry the floors; take out enough of them and the rest give way under the weight',(OX+6,0.65,ROWS[2]+3.5),5.0)

for (x,z) in ((-6,-6),(6,-6),(0,4)): light('Lamp',(x,4.0,z),(255,225,190),5.0,12.0)
player((0,1.0,2.0))

world={
 'sky':{'cloudCover':0.3,'cloudSpeed':1.0,'date':[2026,6,21],'drivesLight':True,'enabled':True,'latitude':47.6,'longitude':-122.3,
        'sunSize':1.0,'timeOfDay':15.0,'timeRunning':False,'timeScale':60.0,'utcOffset':-8.0},
 'fogColor':[205,210,220,255],'fogDensity':0.004,'fogHeight':40,
}
save('Destruction.scene.json', world)
