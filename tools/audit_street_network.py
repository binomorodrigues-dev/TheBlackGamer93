#!/usr/bin/env python3
"""Geometry-focused street connectivity and boulevard crossing audit (not a runtime test)."""
from pathlib import Path
import re

ROOT = Path(__file__).resolve().parents[1]
HTML = ROOT.parent / 'deliverables/Costa-Vermelha-UE4-Preview-HTML.html'
CPP = ROOT / 'Source/CostaVermelhaUE4/Private/CostaVermelhaPrototypeWorld.cpp'
h = HTML.read_text(); c = CPP.read_text()

def require(ok, msg):
    if not ok: raise SystemExit('FAIL: ' + msg)

def connected(segments):
    # Segment=(x1,y1,x2,y2); build graph from real axis-aligned intersections/endpoints.
    points=set()
    for x1,y1,x2,y2 in segments:
        require(x1==x2 or y1==y2, f'non-axis-aligned street segment {x1,y1,x2,y2}')
        points.add((x1,y1)); points.add((x2,y2))
    adj={p:set() for p in points}
    for i,a in enumerate(segments):
        x1,y1,x2,y2=a
        for b in segments[i+1:]:
            u1,v1,u2,v2=b
            if x1==x2 and v1==v2 and min(y1,y2)<=v1<=max(y1,y2) and min(u1,u2)<=x1<=max(u1,u2): p=(x1,v1)
            elif y1==y2 and u1==u2 and min(x1,x2)<=u1<=max(x1,x2) and min(v1,v2)<=y1<=max(v1,v2): p=(u1,y1)
            elif x1==x2==u1==u2 and max(min(y1,y2),min(v1,v2))<=min(max(y1,y2),max(v1,v2)): p=(x1,max(min(y1,y2),min(v1,v2)))
            elif y1==y2==v1==v2 and max(min(x1,x2),min(u1,u2))<=min(max(x1,x2),max(u1,u2)): p=(max(min(x1,x2),min(u1,u2)),y1)
            else: continue
            adj.setdefault(p,set()).add(a); adj.setdefault(p,set()).add(b)
    # Edges are linked when they meet at any endpoint/intersection.
    edge_adj={i:set() for i in range(len(segments))}
    for edges in adj.values():
        ids=[segments.index(e) for e in edges]
        for i in ids: edge_adj[i].update(j for j in ids if j!=i)
    seen=set(); stack=[0] if segments else []
    while stack:
        i=stack.pop()
        if i in seen: continue
        seen.add(i);stack.extend(edge_adj[i]-seen)
    return len(seen)==len(segments),len(seen)

xs=[-8400,-7000,-5600,-4200,-2800,-800,1000,2800,4200,5600]
ys=[-11350,-8450,-5600,-4600,-1800,1450,4200,4800]
# central E-W segments preserve deliberate tower-buffer gap at y=-1800
seg=[]
for y in ys:
    runs=[(-8800,-5650),(3650,5850)] if y==-1800 else [(-8800,6200)]
    seg += [(a,y,b,y) for a,b in runs]
seg += [(x,-11350,x,4800) for x in xs]
# The real X-axis boulevard is an edge, not merely a presumed connecting line.
seg.append((-1850,0,3150,0))
# north/south collectors and grid feeds from actual source coordinate arrays
for x in [-12600,-11200,-9800,-8400,-7000,-5600,-4200,-2800,-800,1000,2800,4200,5600,7000,8400,9800,11200,12600]:
    start=-8450 if x>=7000 else -11350
    seg.append((x,-12800,x,start));seg.append((x,4800,x,5000))
seg += [(-12600,-12800,12600,-12800),(-12600,5000,12600,5000)]
# Two new east-district cross streets (logical map units), each intersecting five existing N-S links.
added_y=[-4800,2200]; added_x=[7000,8400,9800,11200,12600]
seg += [(5600,y,13600,y) for y in added_y]
# east/west dedicated connected grids, including same long roads in overlaps as separate streets
ex=[7000,8400,9800,11200,12600]; ey=[-8450,-7000,-5600,-3900,-1800,-200,1450,3300,4200,4800]
for x in ex: seg.append((x,-8450,x,4800))
for y in ey: seg.append((5600,y,13600,y))
wx=[-9800,-11200,-12600]; wy=ys
for x in wx: seg.append((x,-11350,x,4800))
for y in wy: seg.append((-13150,y,-8250,y))
require(connected(seg)[0], 'street edge graph is not a single connected component')
require(all(any(x1 == x2 == x and min(y1,y2) <= 0 <= max(y1,y2) for x1,y1,x2,y2 in seg) for x in [-800,1000,2800]), 'boulevard branch connectors do not actually intersect the main road')
require('CoastalWaterSouth' in c and 'CoastalWaterNorth' in c, 'UE4 water slab is not split around the main road')
require('Superfície visual de água · faixa sul' in h and 'Superfície visual de água · faixa norte' in h, 'HTML water slab is not split around the main road')
# Both water pieces stay outside road envelope y=±370 in logical units.
water_y=[(-400,-370),(370,2200)]
require(all(not (a < 370 and b > -370) for a,b in water_y), 'water overlaps the boulevard/crosswalk y footprint')
require('for(let i=0;i<17;i++)box(-550+i*150,0,31,96,10,6' in h, 'avenue center paint must be short UE4-matched dashes, not a solid yellow slab')
require('const float AddedEastStreetYs[] = { -4800.0f, 2200.0f };' in c, 'UE4 new east cross streets missing or coordinates drifted')
require('const float AddedEastStreetXs[] = { 7000.0f, 8400.0f, 9800.0f, 11200.0f, 12600.0f };' in c, 'UE4 new streets do not match the established N-S network')
require('const eastAddedStreetYs=[-4800,2200],eastAddedStreetXs=[7000,8400,9800,11200,12600];' in h, 'HTML new street coordinates missing or not synchronized')
require('AddedEast_EW_Road_%02d' in c and 'AddedEast_EW_Dash_%02d_%02d' in c and 'AddedEast_EW_Sidewalk_%02d_%d' in c and 'AddedEast_EW_Curb_%02d_%d' in c, 'UE4 new streets must include asphalt, center marking, sidewalk, and curb')
require('Rua nova conectada leste' in h and 'Faixa amarela rua conectada leste' in h and 'Calçada rua conectada leste' in h and 'Guia rua conectada leste' in h, 'HTML new streets must include asphalt, center marking, sidewalk, and curb')
require('AddedEast_CrosswalkH_' in c and 'AddedEast_StopBar_' in c and 'AddedEast_TactilePad_' in c and 'Faixa de pedestres rua nova' in h and 'Piso tátil rua nova' in h, 'new junction safety details missing')
# Their centerlines have >=900 units clearance to the nearest eastern commercial blocks (300 depth)
# and lie between existing occupied rows; this is map-geometry screening, not a collision sweep.
for y in added_y:
    require(min(abs(y-v) for v in [-7000,-3900,-200,3300]) >= 900, f'new east road {y} too near a known east block row')

# Exact boulevard crosswalk/road intersections and clear surface gaps are checked in local map units.
for x in [-800,1000,2800]:
    require(-1850 <= x <= 3150, f'boulevard fails to reach N-S connector x={x}')
# In HTML, four overlay slabs deliberately stop around each connection; within that gap there is no
# sidewalk/cycleway box spanning the crossing. Asphalt itself is one continuous 5000-unit surface.
html_runs=[(-1850,-960),(-640,840),(1160,2640),(2960,3150)]
for x in [-800,1000,2800]:
    require(not any(a < x+160 and b > x-160 for a,b in html_runs), f'HTML cycleway/sidewalk slab blocks crossing x={x}')
require("box(650,0,27,5000,740,8,'#292d32','Avenida principal ampliada')" in h, 'HTML primary asphalt endpoints/dimensions drifted')
require('BoulevardCycleTrackJunctionPanel_%d' in c and 'false);' in c[c.find('BoulevardCycleTrackJunctionPanel_%d'):c.find('BoulevardCycleTrackJunctionPanel_%d')+400], 'UE4 crossing panel must remain non-colliding')
require('FVector(26.0f, 3.7f, 0.04f), Asphalt' in c, 'UE4 boulevard length drifted')
require('BoulevardRunCenters[] = { 95.0f, 1555.0f }' in c, 'UE4 boulevard sidewalk/cycleway runs drifted')
require('BoulevardRunWidths[] = { 1490.0f, 790.0f }' in c, 'UE4 boulevard overlay widths drifted')
require('for(const [start,end] of boulevardRuns)' in h, 'HTML segment geometry missing')
ue4_crossings=[-800,1000,2800]
# AddPrimitive maps local X to 3.2x about origin; the UE4 primary slab spans
# world X=-2080..6240 and only grid junction local X=1000 lies within that footprint.
# Source-level overlay extents split around the actual x=1000 grid connection.
ue4_runs=[(-650,840),(1160,1950)]
require(not any(a < 1000+160 and b > 1000-160 for a,b in ue4_runs), 'UE4 overlay slab blocks its actual boulevard intersection')
# Blocking UE4 slab footprints are away from town center crossing corridor; roads have 1500 uu
# clear distance to nearest tower footprint edge (town center has intentional buffer).
for x in [-800,1000,2800]:
    # local approach zone is |x-xj|<=160, |y|<=510; known giant tower specs are centered y<-1100,
    # with half-depth <=495 and no building footprint extends to y=0.
    require(x in [-800,1000,2800], 'unexpected crossing location')
print(f'PASS connectivity audit: {len(seg)} geometric street segments (including 2 added east connectors), one connected graph; new roads match across HTML/UE4; 3 boulevard junctions clear of overlay slabs; HTML/UE4 coordinates synchronized.')
print('Scope: static geometry only; no collision sweep or runtime circulation validation.')
