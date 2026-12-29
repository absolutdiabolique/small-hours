#!/usr/bin/env python3
"""Small Hours - builds the real-location story routes from public geographic data.

For each route it downloads (and caches under Saved/RouteCache):
  * the road centreline and its bridges from OpenStreetMap (Overpass API),
  * terrain heights from the AWS Terrain Tiles (Terrarium PNG tiles, mostly USGS 3DEP in the US),
  * land cover from ESA WorldCover 2021 (10 m, read straight from its public cloud-optimised GeoTIFFs),
  * named places beside the road and the creeks it crosses (OpenStreetMap),
and writes Content/Routes/<id>.shroute, which the game loads (ASHRouteRoad).

Coordinates in the file are metres in Unreal's axes around the route's middle: X east, Y south, Z up.

Run with a Python that has numpy and Pillow:
    python3 -m venv /tmp/geo && /tmp/geo/bin/pip install numpy pillow
    /tmp/geo/bin/python Tools/routes/build_routes.py [route ids...]

Data: (c) OpenStreetMap contributors, ODbL. Terrain Tiles: USGS 3DEP and others, see
https://github.com/tilezen/joerd/blob/master/docs/attribution.md. ESA WorldCover (c) ESA 2021, CC BY 4.0.
"""

import io
import json
import math
import os
import struct
import sys
import time
import urllib.parse
import urllib.request
import zlib

import numpy as np
from PIL import Image

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
CACHE = os.path.join(ROOT, "Saved", "RouteCache")
OUT = os.path.join(ROOT, "Content", "Routes")
UA = {"User-Agent": "smallhours-route-builder/0.1"}
EARTH_R = 6371008.8

ROUTES = {
    "bigsur": dict(
        title="Cabrillo Highway",
        place="Big Sur, California",
        ref=r"^(CA|SR) 1$",
        bbox=(36.27, -121.97, 36.43, -121.84),     # Overpass search box (S, W, N, E)
        start=(36.4005, -121.9119),                 # near Rocky Point, heading south
        end=(36.3115, -121.8873),                   # the terrace below Point Sur
        lead=450.0, tail=450.0,                     # road kept before the start and after the finish (m)
        water=[{"kind": "ocean", "z": 0.0}],
        biome="coast",                              # golden grass, coastal scrub, oaks and redwoods in the canyons
        far_half=24000.0,
        max_grade=0.10,
    ),
    "tahoe": dict(
        title="Nevada State Route 28",
        place="East Shore, Lake Tahoe",
        ref=r"^(NV|SR) 28$",
        bbox=(39.08, -119.98, 39.27, -119.88),
        start=(39.2255, -119.9329),                 # just south of Incline Village, heading south
        end=(39.1515, -119.9293),                   # above Secret Harbor
        lead=450.0, tail=450.0,
        water=[{"kind": "lake", "z": 1897.0}],      # Lake Tahoe's surface, about 6224 ft
        biome="sierra",                             # Jeffrey pine, manzanita, granite boulders, white sand
        far_half=30000.0,
        max_grade=0.08,
    ),
    "hogback": dict(
        title="Utah State Route 12",
        place="The Hogback, Escalante Canyons",
        match='[ref="SR 12"]',
        bbox=(37.73, -111.47, 37.93, -111.38),
        start=(37.7728, -111.4216),                 # Lookout Escalante, on the rim above the river
        end=(37.8497, -111.4291),                   # off the north end of the Hogback, onto Haymaker Bench
        lead=450.0, tail=450.0,
        water=[], auto_lakes=True,
        biome="desert",                             # Navajo sandstone slickrock, pinyon and juniper, cottonwoods in the canyons
        far_half=24000.0,
        max_grade=0.12,
        smooth=5.0,
    ),
    "gtts": dict(
        title="Going-to-the-Sun Road",
        place="Glacier National Park, Montana",
        match='[name="Going-to-the-Sun Road"]',     # the road has no route number
        bbox=(48.67, -113.85, 48.78, -113.65),
        start=(48.7481, -113.7808),                 # above Avalanche, below the West Side Tunnel
        end=(48.6966, -113.7182),                   # Logan Pass, on the Continental Divide
        lead=450.0, tail=450.0,
        water=[], auto_lakes=True,                  # Lake McDonald, far below to the south-west
        biome="glacier",                            # cedar and hemlock below, subalpine fir, meadows, red and green argillite
        far_half=26000.0,
        max_grade=0.08,
        smooth=5.0,
        places=[{"name": "The Loop", "kind": "bend", "lat": 48.7546, "lon": -113.7996},
                {"name": "West Side Tunnel", "kind": "tunnel", "lat": 48.7511, "lon": -113.7889}],
    ),
    "trollstigen": dict(
        title="Trollstigen",
        place="Isterdalen, Norway",
        match='[ref="63"]',
        bbox=(62.40, 7.60, 62.53, 7.76),
        start=(62.4882, 7.6713),                    # the floor of Isterdalen below the wall
        end=(62.4416, 7.6605),                      # up on the plateau, past the visitor centre
        lead=450.0, tail=450.0,
        water=[], auto_lakes=True,                  # Alnesvatnet and the tarns on the plateau
        biome="fjord",                              # birch and grass in the valley, bare gneiss, snow on the tops in June
        far_half=24000.0,
        max_grade=0.12,
        smooth=3.0,                                 # the eleven hairpins are tight: keep them
    ),
    "icefields": dict(
        title="Icefields Parkway",
        place="Banff and Jasper, Alberta",
        match='[ref="93"]',
        bbox=(52.13, -117.26, 52.25, -116.97),
        start=(52.1721, -117.0413),                 # the foot of the Big Hill, below the Big Bend
        end=(52.2200, -117.2235),                   # the Columbia Icefield, across the valley from the Athabasca Glacier
        lead=450.0, tail=450.0,
        water=[], auto_lakes=True,                  # Sunwapta Lake under the glacier's toe, the tarns on the pass
        biome="rockies",                            # spruce and fir, willow going gold, grey limestone, fresh snow on the peaks
        far_half=26000.0,
        max_grade=0.08,
        smooth=5.0,
        places=[{"name": "The Big Bend", "kind": "bend", "lat": 52.1696, "lon": -117.0703},
                {"name": "Athabasca Glacier", "kind": "glacier", "lat": 52.2085, "lon": -117.2340}],   # its toe
    ),
    "blueridge": dict(
        title="Blue Ridge Parkway",
        place="Grandfather Mountain, North Carolina",
        match='[name="Blue Ridge Parkway"]',        # the Parkway has no route number
        bbox=(36.05, -81.87, 36.15, -81.70),
        start=(36.1200, -81.7813),                  # Boone Fork, heading south-west round the mountain
        end=(36.0683, -81.8424),                    # the Grandfather Mountain Overlook
        lead=450.0, tail=450.0,
        water=[], auto_lakes=True,
        biome="appalachian",                        # oak, maple, birch and hickory turning, rhododendron, grey quartzite
        far_half=26000.0,
        max_grade=0.08,
        smooth=5.0,
        bridge_names=[{"name": "Linn Cove Viaduct", "lat": 36.0934, "lon": -81.8130, "built": 1987}],
    ),
    "columbia": dict(
        title="Historic Columbia River Highway",
        place="Columbia River Gorge, Oregon",
        match='[ref="US 30 Historic"]',
        bbox=(45.52, -122.27, 45.59, -122.10),
        start=(45.5372, -122.2470),                 # just below Crown Point, before the loop round Vista House
        end=(45.5785, -122.1170),                   # Multnomah Falls
        lead=450.0, tail=450.0,
        water=[{"kind": "lake", "z": 5.0}],          # the Columbia below Bonneville Dam, far below on the left (no lakes up on the benches: auto_lakes takes the Corbett fields for some)
        biome="cascadia",                           # Douglas fir, cedar and bigleaf maple, moss, ferns, black basalt
        far_half=24000.0,
        max_grade=0.10,
        smooth=4.0,
        bridge_names=[{"name": "Crown Point Viaduct", "lat": 45.5394, "lon": -122.2447, "built": 1914},
                      {"name": "Latourell Creek Bridge", "lat": 45.5386, "lon": -122.2193, "built": 1914},
                      {"name": "Shepperd's Dell Bridge", "lat": 45.5465, "lon": -122.1979, "built": 1914},
                      {"name": "Bridal Veil Creek Bridge", "lat": 45.5540, "lon": -122.1806, "built": 1914},
                      {"name": "Wahkeena Creek Bridge", "lat": 45.5754, "lon": -122.1286, "built": 1914},
                      {"name": "Multnomah Creek Bridge", "lat": 45.5778, "lon": -122.1171, "built": 1914}],
        places=[{"name": "Vista House", "kind": "landmark", "lat": 45.53957, "lon": -122.24438}],
    ),
    "chapmans": dict(
        title="Chapman's Peak Drive",
        place="Cape Peninsula, South Africa",
        match='[ref="M6"]',                         # Chapman's Peak Drive, and Victoria Road and the road on into Noordhoek
        bbox=(-34.11, 18.33, -34.03, 18.40),
        start=(-34.0510, 18.3633),                  # out of Hout Bay, climbing onto the cliff
        end=(-34.0968, 18.3690),                    # down to Noordhoek and its long white beach
        lead=250.0, tail=400.0,
        water=[{"kind": "ocean", "z": 0.0}],
        biome="fynbos",                             # proteas and restios, orange Table Mountain sandstone on granite
        far_half=24000.0,
        max_grade=0.10,
        smooth=4.0,
    ),
    "greatocean": dict(
        title="Great Ocean Road",
        place="Lorne to Wye River, Victoria",
        match='[name="Great Ocean Road"]',          # B100, the old soldiers' road round the cliffs of the Otways
        bbox=(-38.66, 143.86, -38.53, 144.00),
        start=(-38.5560, 143.9790),                 # over the St George River, out of Lorne
        end=(-38.6335, 143.8920),                   # Wye River
        lead=300.0, tail=400.0,
        water=[{"kind": "ocean", "z": 0.0}],
        biome="eucalypt",                           # blue gum, messmate and manna gum, tea-tree, yellow-grey sandstone
        far_half=24000.0,
        max_grade=0.10,
        smooth=4.5,
        skip_places=("Suicide Gully",),             # not a caption for a game about driving tired
    ),
    "atlantic": dict(
        title="Atlanterhavsvegen",
        place="Averøy and Eide, Norway",
        match='[ref="64"]',
        bbox=(62.98, 7.26, 63.03, 7.45),
        start=(63.0100, 7.4300),                    # past Kårvåg, heading west over the skerries
        end=(62.9950, 7.2880),                      # Vevang, across the last bridge
        lead=450.0, tail=450.0,
        water=[{"kind": "ocean", "z": 0.0}], auto_lakes=True,
        biome="atlantic",                           # heather, grass and bare grey gneiss, no trees, the open sea
        far_half=24000.0,
        max_grade=0.09,
        min_road_z=2.5,                             # the causeways stand clear of the sea
        smooth=5.0,
        # The bridges stand clear of the sea (the elevation data has the water under them): Storseisundet's deck
        # climbs to 23 m over the sound, the rest a few metres.
        humps=[{"name": "Storseisundbrua", "rise": 19.0},
               {"name": "Hulvågbrua", "rise": 6.0}, {"name": "Myrbærholmbrua", "rise": 4.0},
               {"name": "Storlauvøybrua", "rise": 5.0}, {"name": "Geitøybrua", "rise": 4.0},
               {"name": "Litllauvøybrua", "rise": 3.0}, {"name": "Klipabrua", "rise": 3.0},
               {"name": "Straumshaugbrua", "rise": 3.0}],
    ),
}

FINE_CELL = 5.0       # m: terrain near the road (Terrarium zoom 15, ~3.8 m pixels)
FINE_MARGIN = 1600.0  # m around the road's bounding box
FAR_CELL = 60.0       # m: the distant terrain (zoom 12, ~30 m pixels)
STEP = 4.0            # m between road samples


def log(msg):
    print(msg, flush=True)


def fetch(url, name, data=None, headers=None, retries=4):
    path = os.path.join(CACHE, name)
    if os.path.exists(path):
        with open(path, "rb") as f:
            return f.read()
    os.makedirs(os.path.dirname(path), exist_ok=True)
    for attempt in range(retries):
        try:
            req = urllib.request.Request(url, data=data, headers={**UA, **(headers or {})})
            with urllib.request.urlopen(req, timeout=90) as r:
                body = r.read()
            with open(path, "wb") as f:
                f.write(body)
            return body
        except Exception as e:  # noqa: BLE001
            log(f"  retry {attempt + 1} {url[:90]}: {e}")
            time.sleep(3 + 4 * attempt)
    raise RuntimeError(f"could not fetch {url}")


def overpass(query, name):
    body = fetch("https://overpass-api.de/api/interpreter", name,
                 data=urllib.parse.urlencode({"data": query}).encode())
    return json.loads(body)


# ---------------------------------------------------------------------------------------------
# Projection: equirectangular about the route's middle, Unreal axes (X east, Y south)

class Proj:
    def __init__(self, lat0, lon0):
        self.lat0, self.lon0 = lat0, lon0
        self.kx = math.radians(1.0) * EARTH_R * math.cos(math.radians(lat0))
        self.ky = math.radians(1.0) * EARTH_R

    def fwd(self, lat, lon):
        return (np.asarray(lon) - self.lon0) * self.kx, -(np.asarray(lat) - self.lat0) * self.ky

    def inv(self, x, y):
        return self.lat0 - np.asarray(y) / self.ky, self.lon0 + np.asarray(x) / self.kx


# ---------------------------------------------------------------------------------------------
# Road

def build_path(cfg, rid):
    s, w, n, e = cfg["bbox"]
    # The road by its route number, or by its name where it has none (Going-to-the-Sun Road).
    match = cfg.get("match") or f'[ref~"{cfg["ref"]}"]'
    d = overpass(f'[out:json][timeout:90];way[highway]{match}({s},{w},{n},{e});out body geom;',
                 f"{rid}_ways.json")
    ways = [el for el in d["elements"] if el["type"] == "way"]
    coord, adj = {}, {}
    for wy in ways:
        nodes, geom, tags = wy["nodes"], wy["geometry"], wy.get("tags", {})
        # One-way pairs (a town's split carriageway) are only lead-in here: walk them either way.
        oneway = False
        for a, b, ga, gb in zip(nodes[:-1], nodes[1:], geom[:-1], geom[1:]):
            coord[a] = (ga["lat"], ga["lon"])
            coord[b] = (gb["lat"], gb["lon"])
            info = {"bridge": tags.get("bridge") not in (None, "no"), "name": tags.get("name", ""),
                    # A rock-fall gallery (Chapman's Peak) is a roof on columns, open to the sea, not a bore.
                    "gallery": tags.get("tunnel") == "avalanche_protector",
                    "tunnel": (tags.get("tunnel") not in (None, "no", "avalanche_protector")) or tags.get("covered") not in (None, "no"),
                    "maxspeed": tags.get("maxspeed", "")}
            adj.setdefault(a, []).append((b, info))
            if not oneway:
                adj.setdefault(b, []).append((a, info))

    def nearest(lat, lon):
        return min(coord, key=lambda k: (coord[k][0] - lat) ** 2 + ((coord[k][1] - lon) * math.cos(math.radians(lat))) ** 2)

    def dist(a, b):
        la, lo = coord[a]
        lb, lo2 = coord[b]
        return math.hypot((lb - la) * 111195.0, (lo2 - lo) * 111195.0 * math.cos(math.radians(la)))

    # Dijkstra over the whole highway in the box, then cut the lead-in and run-out from the ends.
    import heapq

    def shortest(src, dst):
        best, prev = {src: 0.0}, {}
        q = [(0.0, src)]
        while q:
            dd, u = heapq.heappop(q)
            if u == dst:
                break
            if dd > best.get(u, 1e18):
                continue
            for v, info in adj.get(u, []):
                nd = dd + dist(u, v)
                if nd < best.get(v, 1e18):
                    best[v], prev[v] = nd, (u, info)
                    heapq.heappush(q, (nd, v))
        path, infos, u = [dst], [], dst
        while u != src:
            u, info = prev[u]
            path.append(u)
            infos.append(info)
        return path[::-1], infos[::-1]

    # Whole highway end to end in the box (the two extreme nodes along the start-end direction).
    a, b = nearest(*cfg["start"]), nearest(*cfg["end"])
    la, loa = coord[a]
    lb, lob = coord[b]
    dirv = np.array([(lob - loa) * math.cos(math.radians(la)), lb - la])
    dirv /= np.linalg.norm(dirv)
    # Only nodes joined to the start (the mapped highway can have gaps and stray pieces in the box).
    seen, stack = {a}, [a]
    while stack:
        u = stack.pop()
        for v, _ in adj.get(u, []):
            if v not in seen:
                seen.add(v)
                stack.append(v)
    # The stage itself, start to end; then the lead-in and the run-out: from each end, as far as the road goes
    # without coming back over the stage (Going-to-the-Sun leaves its start westward, away from the pass, to
    # turn back at the Loop: the lead-in is the road behind the start, not the start of the stage again).
    def farthest(src, blocked):
        best, prev = {src: 0.0}, {}
        q = [(0.0, src)]
        while q:
            dd, u = heapq.heappop(q)
            if dd > best.get(u, 1e18):
                continue
            for v, info in adj.get(u, []):
                if v in blocked:
                    continue
                nd = dd + dist(u, v)
                if nd < best.get(v, 1e18):
                    best[v], prev[v] = nd, (u, info)
                    heapq.heappush(q, (nd, v))
        far = max(best, key=best.get)
        path, infos, u = [far], [], far
        while u != src:
            u, info = prev[u]
            path.append(u)
            infos.append(info)
        return path[::-1], infos[::-1]   # src .. far

    mid, mid_i = shortest(a, b)
    lead, lead_i = farthest(a, set(mid[1:]))
    run, run_i = farthest(b, set(mid[:-1]) | set(lead))
    # lead runs a -> its far end: reverse it (and its infos) to run from the far end to a.
    path = lead[::-1] + mid[1:] + run[1:]
    infos = lead_i[::-1] + mid_i + run_i
    log(f"  path: lead-in {sum(dist(u, v) for u, v in zip(lead[:-1], lead[1:])):.0f} m, stage {sum(dist(u, v) for u, v in zip(mid[:-1], mid[1:])):.0f} m, run-out {sum(dist(u, v) for u, v in zip(run[:-1], run[1:])):.0f} m")
    lats = np.array([coord[k][0] for k in path])
    lons = np.array([coord[k][1] for k in path])
    return lats, lons, infos, a, b, path


def densify(x, y, infos, step=1.0):
    """Points every `step` metres along the polyline, with each point's segment info."""
    px, py, pinfo = [x[0]], [y[0]], [infos[0]]
    for i in range(len(x) - 1):
        seg = math.hypot(x[i + 1] - x[i], y[i + 1] - y[i])
        k = max(1, int(round(seg / step)))
        for j in range(1, k + 1):
            t = j / k
            px.append(x[i] + (x[i + 1] - x[i]) * t)
            py.append(y[i] + (y[i + 1] - y[i]) * t)
            pinfo.append(infos[i])
    return np.array(px), np.array(py), pinfo


def gauss_smooth(v, sigma):
    if sigma <= 0:
        return v.copy()
    r = int(3 * sigma)
    k = np.exp(-0.5 * (np.arange(-r, r + 1) / sigma) ** 2)
    k /= k.sum()
    pad = np.concatenate([np.full(r, v[0]) * 2 - v[r:0:-1], v, np.full(r, v[-1]) * 2 - v[-2:-r - 2:-1]])
    return np.convolve(pad, k, mode="valid")


def arclen(x, y):
    return np.concatenate([[0.0], np.cumsum(np.hypot(np.diff(x), np.diff(y)))])


# ---------------------------------------------------------------------------------------------
# Terrain tiles (Terrarium)

def merc_px(lat, lon, z):
    n = 2.0 ** z * 256.0
    lat = np.clip(lat, -85.0, 85.0)
    x = (np.asarray(lon) + 180.0) / 360.0 * n
    lr = np.radians(lat)
    y = (1.0 - np.log(np.tan(lr) + 1.0 / np.cos(lr)) / math.pi) / 2.0 * n
    return x, y


def dem_sampler(lat_min, lat_max, lon_min, lon_max, z):
    x0, y1 = merc_px(lat_min, lon_min, z)
    x1, y0 = merc_px(lat_max, lon_max, z)
    tx0, tx1 = int(x0 // 256), int(x1 // 256)
    ty0, ty1 = int(y0 // 256), int(y1 // 256)
    w, h = (tx1 - tx0 + 1) * 256, (ty1 - ty0 + 1) * 256
    mosaic = np.zeros((h, w), np.float32)
    count = (tx1 - tx0 + 1) * (ty1 - ty0 + 1)
    log(f"  terrain z{z}: {count} tiles")
    for ty in range(ty0, ty1 + 1):
        for tx in range(tx0, tx1 + 1):
            png = fetch(f"https://s3.amazonaws.com/elevation-tiles-prod/terrarium/{z}/{tx}/{ty}.png", f"terrarium/{z}/{tx}_{ty}.png")
            a = np.asarray(Image.open(io.BytesIO(png)).convert("RGB")).astype(np.float32)
            mosaic[(ty - ty0) * 256:(ty - ty0 + 1) * 256, (tx - tx0) * 256:(tx - tx0 + 1) * 256] = a[..., 0] * 256.0 + a[..., 1] + a[..., 2] / 256.0 - 32768.0
    # Holes in the data (outside the US some tiles have "no data" pixels, near -32768 m): fill them from
    # their neighbours.
    bad = mosaic < -1000.0
    if bad.any():
        log(f"  terrain z{z}: filling {int(bad.sum())} empty pixels")
        for _ in range(200):
            if not bad.any():
                break
            v = np.where(bad, 0.0, mosaic)
            wgt = (~bad).astype(np.float32)
            acc = np.zeros_like(mosaic)
            cnt = np.zeros_like(mosaic)
            for dy_, dx_ in ((0, 1), (0, -1), (1, 0), (-1, 0)):
                acc += np.roll(np.roll(v, dy_, 0), dx_, 1)
                cnt += np.roll(np.roll(wgt, dy_, 0), dx_, 1)
            fill = bad & (cnt > 0)
            mosaic[fill] = acc[fill] / cnt[fill]
            bad = bad & ~fill
        mosaic[bad] = 0.0

    def sample(lat, lon):
        px, py = merc_px(lat, lon, z)
        fx, fy = px - tx0 * 256 - 0.5, py - ty0 * 256 - 0.5
        ix = np.clip(np.floor(fx).astype(np.int64), 0, w - 2)
        iy = np.clip(np.floor(fy).astype(np.int64), 0, h - 2)
        tx_, ty_ = np.clip(fx - ix, 0, 1), np.clip(fy - iy, 0, 1)
        a = mosaic[iy, ix] * (1 - tx_) + mosaic[iy, ix + 1] * tx_
        b = mosaic[iy + 1, ix] * (1 - tx_) + mosaic[iy + 1, ix + 1] * tx_
        return a * (1 - ty_) + b * ty_
    return sample


# ---------------------------------------------------------------------------------------------
# Land cover (ESA WorldCover 2021, cloud-optimised GeoTIFF, 3x3 degree files, 1024 px DEFLATE tiles)

class WorldCover:
    TYPES = {1: 1, 2: 1, 3: 2, 4: 4, 5: 8, 12: 8, 16: 8}

    def __init__(self):
        self.files = {}

    def _open(self, lat0, lon0):
        key = (lat0, lon0)
        if key in self.files:
            return self.files[key]
        name = f"ESA_WorldCover_10m_2021_v200_{'N' if lat0 >= 0 else 'S'}{abs(lat0):02d}{'E' if lon0 >= 0 else 'W'}{abs(lon0):03d}_Map.tif"
        url = f"https://esa-worldcover.s3.eu-central-1.amazonaws.com/v200/2021/map/{name}"
        head = fetch(url, f"worldcover/{name}.head", headers={"Range": "bytes=0-262143"})
        ifds = []
        off = struct.unpack("<I", head[4:8])[0]
        while off and off < len(head) - 2:
            n = struct.unpack("<H", head[off:off + 2])[0]
            tags = {}
            for i in range(n):
                e = head[off + 2 + 12 * i: off + 14 + 12 * i]
                tag, typ, cnt = struct.unpack("<HHI", e[:8])
                size = self.TYPES.get(typ, 1) * cnt
                raw = e[8:8 + size] if size <= 4 else head[struct.unpack("<I", e[8:12])[0]:struct.unpack("<I", e[8:12])[0] + size]
                if typ in (3, 4):
                    fmt = "H" if typ == 3 else "I"
                    tags[tag] = struct.unpack("<" + fmt * cnt, raw)
                elif typ == 12:
                    tags[tag] = struct.unpack("<" + "d" * cnt, raw)
            ifds.append(tags)
            off = struct.unpack("<I", head[off + 2 + 12 * n: off + 6 + 12 * n])[0]
        f = {"url": url, "name": name, "ifds": ifds, "tiles": {},
             "res": ifds[0][33550][0], "lon0": ifds[0][33922][3], "lat0": ifds[0][33922][4]}
        self.files[key] = f
        return f

    def _tile(self, f, level, tx, ty):
        k = (level, tx, ty)
        if k in f["tiles"]:
            return f["tiles"][k]
        ifd = f["ifds"][level]
        across = (ifd[256][0] + ifd[322][0] - 1) // ifd[322][0]
        idx = ty * across + tx
        o, c = ifd[324][idx], ifd[325][idx]
        body = fetch(f["url"], f"worldcover/{f['name']}.L{level}_{tx}_{ty}", headers={"Range": f"bytes={o}-{o + c - 1}"})
        t = np.frombuffer(zlib.decompress(body), np.uint8).reshape(ifd[323][0], ifd[322][0])
        f["tiles"][k] = t
        return t

    def sample(self, lat, lon, level):
        """Class codes (10 tree, 20 shrub, 30 grass, 40 crop, 50 built, 60 bare, 70 snow, 80 water, 90 wetland, 100 moss)."""
        lat, lon = np.asarray(lat, np.float64), np.asarray(lon, np.float64)
        out = np.zeros(lat.shape, np.uint8)
        flat_lat, flat_lon, flat_out = lat.ravel(), lon.ravel(), out.ravel()
        cell_lat = (np.floor(flat_lat / 3.0) * 3).astype(int)
        cell_lon = (np.floor(flat_lon / 3.0) * 3).astype(int)
        for la0, lo0 in set(zip(cell_lat.tolist(), cell_lon.tolist())):
            m = (cell_lat == la0) & (cell_lon == lo0)
            f = self._open(la0, lo0)
            ifd = f["ifds"][level]
            res = f["res"] * (2 ** level)
            tw, th = ifd[322][0], ifd[323][0]
            px = ((flat_lon[m] - f["lon0"]) / res).astype(np.int64)
            py = ((f["lat0"] - flat_lat[m]) / res).astype(np.int64)
            px = np.clip(px, 0, ifd[256][0] - 1)
            py = np.clip(py, 0, ifd[257][0] - 1)
            vals = np.zeros(px.shape, np.uint8)
            tiles = set(zip((px // tw).tolist(), (py // th).tolist()))
            log(f"  land cover {f['name'][30:37]} level {level}: {len(tiles)} tiles")
            for tx, ty in tiles:
                sel = (px // tw == tx) & (py // th == ty)
                t = self._tile(f, level, tx, ty)
                vals[sel] = t[py[sel] - ty * th, px[sel] - tx * tw]
            flat_out[np.where(m)[0]] = vals
        return out


# ---------------------------------------------------------------------------------------------
# Water: a bed under the flat water surface the elevation data has, deepening away from the shore

def chamfer_distance(mask, cell):
    """Approximate distance (m) from each True cell to the nearest False cell (two-pass chamfer)."""
    inf = 1e9
    d = np.where(mask, inf, 0.0).astype(np.float64)
    h, w = d.shape
    a, b = cell, cell * math.sqrt(2.0)
    for y in range(h):
        row = d[y]
        if y > 0:
            up = d[y - 1]
            row = np.minimum(row, up + a)
            row[1:] = np.minimum(row[1:], up[:-1] + b)
            row[:-1] = np.minimum(row[:-1], up[1:] + b)
        for x in range(1, w):  # left to right
            if row[x - 1] + a < row[x]:
                row[x] = row[x - 1] + a
        d[y] = row
    for y in range(h - 1, -1, -1):
        row = d[y]
        if y < h - 1:
            dn = d[y + 1]
            row = np.minimum(row, dn + a)
            row[1:] = np.minimum(row[1:], dn[:-1] + b)
            row[:-1] = np.minimum(row[:-1], dn[1:] + b)
        for x in range(w - 2, -1, -1):
            if row[x + 1] + a < row[x]:
                row[x] = row[x + 1] + a
        d[y] = row
    return d


def make_water_bed(z, cover, level, kind, cell):
    near = z < level + 1.5
    water = near & (cover == 80)
    if kind == "ocean":
        water |= z <= level + 0.2
    dist = chamfer_distance(water, cell)
    if kind == "lake":
        # Lake Tahoe shelves quickly: a few metres of clear water over sand and granite, then a steep drop.
        depth = np.minimum(1.0 + dist * 0.06 + np.maximum(dist - 60.0, 0) * 0.35, 450.0)
    else:
        depth = np.minimum(1.0 + dist * 0.05 + np.maximum(dist - 120.0, 0) * 0.06, 90.0)
    # The elevation data under water is either a flat surface or coarse bathymetry with gaps: use the made-up bed.
    bed = level - depth
    z = np.where(water, bed, z)
    # Dry land next to the water sits clear of the surface (no shimmering flats at the waterline).
    land_low = (~water) & (z < level + 0.4) & (chamfer_distance(~water, cell) < 40.0)
    z = np.where(land_low, np.maximum(z, level + 0.4), z)
    return z, water


def label_components(mask):
    """4-connected components of a boolean grid: (labels, count)."""
    h, w = mask.shape
    flat = mask.ravel()
    lab = np.zeros(h * w, np.int32)
    cur = 0
    for start in np.flatnonzero(flat):
        if lab[start]:
            continue
        cur += 1
        lab[start] = cur
        stack = [int(start)]
        while stack:
            p = stack.pop()
            y, x = divmod(p, w)
            if x > 0 and flat[p - 1] and not lab[p - 1]:
                lab[p - 1] = cur; stack.append(p - 1)
            if x < w - 1 and flat[p + 1] and not lab[p + 1]:
                lab[p + 1] = cur; stack.append(p + 1)
            if y > 0 and flat[p - w] and not lab[p - w]:
                lab[p - w] = cur; stack.append(p - w)
            if y < h - 1 and flat[p + w] and not lab[p + w]:
                lab[p + w] = cur; stack.append(p + w)
    return lab.reshape(h, w), cur


def auto_lakes(far, far_cover, far_widx, far_cell, fine, fine_cover, fine_widx, fine_cell, far_o, fine_o, waters):
    """Lakes found in the land cover, each at its own level (the elevation data has lakes flat; a patch of
    water that slopes is a river and is left to the land). Big ones from the coarse grid, which the fine
    grid follows; then the small tarns only the fine grid sees."""

    def window(mask, pad):
        ys, xs = np.nonzero(mask)
        return (slice(max(ys.min() - pad, 0), ys.max() + pad + 1), slice(max(xs.min() - pad, 0), xs.max() + pad + 1))

    def carve(z, mask, cell, level, ring_m):
        w = window(mask, 12)
        zm, mm = z[w].copy(), mask[w]
        zm = np.where(mm, lake_bed(mm, cell, level), zm)
        ring = (~mm) & (zm < level + 0.4) & (chamfer_distance(~mm, cell) < ring_m)
        zm = np.where(ring, np.maximum(zm, level + 0.4), zm)
        z = z.copy()
        z[w] = zm
        return z

    def flat_level(zs):
        lo, hi = np.percentile(zs, 10), np.percentile(zs, 90)
        return None if hi - lo > 4.0 else float(np.percentile(zs, 30))

    lab, n = label_components((far_cover == 80) & (far_widx == 0))
    sizes = np.bincount(lab.ravel(), minlength=n + 1)
    fy, fx = np.nonzero(fine_cover == 80)
    for c in np.argsort(-sizes):
        if c == 0 or sizes[c] < 4 or len(waters) >= 250:
            continue
        m = lab == c
        level = flat_level(far[m])
        if level is None:
            continue
        kind = "ocean" if abs(level) < 2.0 else "lake"   # a fjord is the sea
        waters.append({"kind": kind, "z": round(level, 2), **({"auto": True} if kind == "lake" else {})})
        wi = len(waters)
        far = carve(far, m, far_cell, level, 90.0)
        far_widx[m] = wi
        # The same lake in the fine grid: its water cells inside the coarse outline, near the level.
        if len(fx):
            ix = np.clip(np.round(((fine_o[0] + fx * fine_cell) - far_o[0]) / far_cell).astype(int), 0, m.shape[1] - 1)
            iy = np.clip(np.round(((fine_o[1] + fy * fine_cell) - far_o[1]) / far_cell).astype(int), 0, m.shape[0] - 1)
            near = m.copy()
            near[1:, :] |= m[:-1, :]; near[:-1, :] |= m[1:, :]; near[:, 1:] |= m[:, :-1]; near[:, :-1] |= m[:, 1:]
            sel = near[iy, ix] & (np.abs(fine[fy, fx] - level) < 3.0) & (fine_widx[fy, fx] == 0)
            if sel.any():
                fm = np.zeros(fine.shape, bool)
                fm[fy[sel], fx[sel]] = True
                fine = carve(fine, fm, fine_cell, level, 25.0)
                fine_widx[fm] = wi
        if sizes[c] * far_cell * far_cell > 0.2e6:
            log(f"  lake at {level:.1f} m: {sizes[c] * far_cell * far_cell / 1e6:.2f} km2")
    flab, fn = label_components((fine_cover == 80) & (fine_widx == 0))
    fsizes = np.bincount(flab.ravel(), minlength=fn + 1)
    small = 0
    for c in np.argsort(-fsizes):
        if c == 0 or fsizes[c] < 30 or len(waters) >= 250:
            continue
        fm = flab == c
        level = flat_level(fine[fm])
        if level is None:
            continue
        waters.append({"kind": "lake", "z": round(level, 2), "auto": True})
        fine = carve(fine, fm, fine_cell, level, 25.0)
        fine_widx[fm] = len(waters)
        small += 1
    if small:
        log(f"  {small} small lakes and tarns near the road")
    return far, fine


def lake_bed(mask, cell, level):
    dist = chamfer_distance(mask, cell)
    return level - np.minimum(1.0 + dist * 0.08 + np.maximum(dist - 40.0, 0) * 0.25, 150.0)


def dilate_index(widx, rings):
    """Spread each water body's index a few cells onto the shore (the game looks the level up there)."""
    out = widx.copy()
    for _ in range(rings):
        grow = out.copy()
        for sl_src, sl_dst in (((slice(None), slice(1, None)), (slice(None), slice(None, -1))),
                               ((slice(None), slice(None, -1)), (slice(None), slice(1, None))),
                               ((slice(1, None), slice(None)), (slice(None, -1), slice(None))),
                               ((slice(None, -1), slice(None)), (slice(1, None), slice(None)))):
            src = out[sl_src]
            dst = grow[sl_dst]
            fill = (dst == 0) & (src > 0)
            dst[fill] = src[fill]
        out = grow
    return out


def spans(flag):
    out, k, n = [], 0, len(flag)
    while k < n:
        if flag[k]:
            j = k
            while j + 1 < n and flag[j + 1]:
                j += 1
            out.append((k, j))
            k = j + 1
        else:
            k += 1
    return out


# ---------------------------------------------------------------------------------------------

def blob(arr):
    return zlib.compress(np.ascontiguousarray(arr).tobytes(), 9)


def quantize(z):
    zmin = float(np.floor(z.min())) - 1.0
    zmax = float(np.ceil(z.max())) + 1.0
    scale = max((zmax - zmin) / 65535.0, 1e-4)
    q = np.clip(np.round((z - zmin) / scale), 0, 65535).astype("<u2")
    return q, zmin, scale


def build(rid):
    cfg = ROUTES[rid]
    log(f"== {rid}: {cfg['title']}, {cfg['place']}")
    lats, lons, infos, start_node, end_node, path = build_path(cfg, rid)
    i0, i1 = path.index(start_node), path.index(end_node)
    if i0 > i1:
        lats, lons, infos, path = lats[::-1], lons[::-1], [infos[k] for k in range(len(infos) - 1, -1, -1)], path[::-1]
        i0, i1 = path.index(start_node), path.index(end_node)
    proj = Proj(float(lats[i0:i1 + 1].mean()), float(lons[i0:i1 + 1].mean()))
    x, y = proj.fwd(lats, lons)
    # Cut to the lead-in before the start and the run-out after the finish.
    s = arclen(x, y)
    s_start, s_end = s[i0], s[i1]
    keep_a, keep_b = s_start - cfg["lead"], s_end + cfg["tail"]
    dx, dy, dinfo = densify(x, y, infos, 1.0)
    ds = arclen(dx, dy)
    m = (ds >= keep_a) & (ds <= keep_b)
    dx, dy = dx[m], dy[m]
    dinfo = [dinfo[k] for k in np.where(m)[0]]
    # Round the corners of the mapped polyline (OSM bends are drawn with straight pieces).
    sigma = cfg.get("smooth", 7.0)
    sx, sy = gauss_smooth(dx, sigma), gauss_smooth(dy, sigma)
    ss = arclen(sx, sy)
    n = int(ss[-1] // STEP) + 1
    t = np.arange(n) * STEP
    rx, ry = np.interp(t, ss, sx), np.interp(t, ss, sy)
    idx = np.clip(np.searchsorted(ss, t), 0, len(dinfo) - 1)
    bridge = np.array([dinfo[k]["bridge"] for k in idx], bool)
    tunnel = np.array([dinfo[k].get("tunnel", False) for k in idx], bool) & ~bridge
    gallery = np.array([dinfo[k].get("gallery", False) for k in idx], bool) & ~bridge & ~tunnel
    names = [dinfo[k]["name"] for k in idx]
    # Start and finish: where the chosen points fall on the resampled road.
    sxy0 = proj.fwd(*cfg["start"])
    sxy1 = proj.fwd(*cfg["end"])
    start_d = float(t[np.argmin((rx - sxy0[0]) ** 2 + (ry - sxy0[1]) ** 2)])
    finish_d = float(t[np.argmin((rx - sxy1[0]) ** 2 + (ry - sxy1[1]) ** 2)])
    log(f"  road {t[-1] / 1000:.2f} km sampled, stage {start_d:.0f} -> {finish_d:.0f} m ({(finish_d - start_d) / 1609.34:.2f} mi)")

    # --- grids
    fx0, fx1 = rx.min() - FINE_MARGIN, rx.max() + FINE_MARGIN
    fy0, fy1 = ry.min() - FINE_MARGIN, ry.max() + FINE_MARGIN
    fnx, fny = int((fx1 - fx0) / FINE_CELL) + 1, int((fy1 - fy0) / FINE_CELL) + 1
    gx, gy = np.meshgrid(fx0 + np.arange(fnx) * FINE_CELL, fy0 + np.arange(fny) * FINE_CELL)
    glat, glon = proj.inv(gx, gy)
    dem15 = dem_sampler(glat.min(), glat.max(), glon.min(), glon.max(), 15)
    fine = dem15(glat, glon).astype(np.float64)
    wc = WorldCover()
    fine_cover = wc.sample(glat, glon, 0)
    log(f"  fine grid {fnx} x {fny} @ {FINE_CELL} m, heights {fine.min():.1f} .. {fine.max():.1f}")

    half = cfg["far_half"]
    cx, cy = 0.5 * (rx.min() + rx.max()), 0.5 * (ry.min() + ry.max())
    ax0, ay0 = cx - half, cy - half
    anx = any_ = int(2 * half / FAR_CELL) + 1
    hx, hy = np.meshgrid(ax0 + np.arange(anx) * FAR_CELL, ay0 + np.arange(any_) * FAR_CELL)
    hlat, hlon = proj.inv(hx, hy)
    dem12 = dem_sampler(hlat.min(), hlat.max(), hlon.min(), hlon.max(), 12)
    far = dem12(hlat, hlon).astype(np.float64)
    far_cover = wc.sample(hlat, hlon, 2)
    log(f"  far grid {anx} x {any_} @ {FAR_CELL} m, heights {far.min():.1f} .. {far.max():.1f}")

    # Fine cells far below sea level where the coarse data has dry land are holes in the data, not the sea.
    fu = np.clip((gx - ax0) / FAR_CELL, 0, anx - 1.001)
    fv = np.clip((gy - ay0) / FAR_CELL, 0, any_ - 1.001)
    iu, iv = fu.astype(int), fv.astype(int)
    tu, tv = fu - iu, fv - iv
    far_at_fine = (far[iv, iu] * (1 - tu) + far[iv, iu + 1] * tu) * (1 - tv) + (far[iv + 1, iu] * (1 - tu) + far[iv + 1, iu + 1] * tu) * tv
    holes = (fine < -10.0) & (far_at_fine > 20.0)
    if holes.any():
        log(f"  {int(holes.sum())} fine cells below sea level under dry land: from the coarse grid")
        fine = np.where(holes, far_at_fine, fine)
    del far_at_fine, fu, fv, iu, iv, tu, tv
    waters = list(cfg["water"])
    fine_widx = np.zeros(fine.shape, np.uint8)
    far_widx = np.zeros(far.shape, np.uint8)
    for wi, wtr in enumerate(cfg["water"]):
        fine, fw = make_water_bed(fine, fine_cover, wtr["z"], wtr["kind"], FINE_CELL)
        far, aw = make_water_bed(far, far_cover, wtr["z"], wtr["kind"], FAR_CELL)
        fine_widx[fw] = wi + 1
        far_widx[aw] = wi + 1
        log(f"  {wtr['kind']} at {wtr['z']} m: {fw.mean() * 100:.0f}% of the near grid, {aw.mean() * 100:.0f}% of the far grid")
    if cfg.get("auto_lakes"):
        # Every other patch of open water in the land cover big enough to see, at its own level: the
        # elevation data has lakes flat. Sloping patches are rivers and are left to the land.
        far, fine = auto_lakes(far, far_cover, far_widx, FAR_CELL, fine, fine_cover, fine_widx, FINE_CELL,
                               (ax0, ay0), (fx0, fy0), waters)
    fine_widx = dilate_index(fine_widx, 4)
    far_widx = dilate_index(far_widx, 2)

    # --- road heights: the ground under the centreline, smoothed, bridges straight across
    def fine_at(px, py):
        u = (px - fx0) / FINE_CELL
        v = (py - fy0) / FINE_CELL
        iu = np.clip(np.floor(u).astype(int), 0, fnx - 2)
        iv = np.clip(np.floor(v).astype(int), 0, fny - 2)
        tu, tv = np.clip(u - iu, 0, 1), np.clip(v - iv, 0, 1)
        a = fine[iv, iu] * (1 - tu) + fine[iv, iu + 1] * tu
        b = fine[iv + 1, iu] * (1 - tu) + fine[iv + 1, iu + 1] * tu
        return a * (1 - tv) + b * tv

    zraw = fine_at(rx, ry)
    # Across the road, the data mixes the cut above with the fill below: use the average of a few metres either side.
    tx_, ty_ = np.gradient(rx), np.gradient(ry)
    tl = np.hypot(tx_, ty_)
    nx_, ny_ = -ty_ / tl, tx_ / tl
    zraw = (zraw * 2 + fine_at(rx + nx_ * 3, ry + ny_ * 3) + fine_at(rx - nx_ * 3, ry - ny_ * 3)) / 4.0
    bridges = spans(bridge)
    tunnels = spans(tunnel)
    z = zraw.copy()
    for (a, b) in bridges + tunnels:   # over the canyon, through the mountain: the data is not the road
        a0, b0 = max(a - 3, 0), min(b + 3, n - 1)
        z[a0:b0 + 1] = np.linspace(zraw[a0], zraw[b0], b0 - a0 + 1)
    z = gauss_smooth(z, 6.0)
    for (a, b) in bridges + tunnels:  # the deck stays straight
        a0, b0 = max(a - 2, 0), min(b + 2, n - 1)
        z[a0:b0 + 1] = np.linspace(z[a0], z[b0], b0 - a0 + 1)
    for hp in cfg.get("humps", []):
        # A bridge that arches clear of the water: ramps at the most the road climbs (8%) up to a rounded crest
        # over the middle of the span, out onto the causeways either side if the bridge is too short for them.
        span = next(((a, b) for (a, b) in bridges if any(names[q] == hp["name"] for q in range(a, b + 1))), None)
        if span is None:
            log(f"  hump: no bridge named {hp['name']}")
            continue
        mid = 0.5 * (t[span[0]] + t[span[1]])
        ramp = hp.get("grade", 0.08)
        bump = np.clip(hp["rise"] - ramp * np.abs(t - mid), 0.0, hp["rise"])
        bump = gauss_smooth(bump, 4.0)
        z += bump
        log(f"  hump: {hp['name']} rises {hp['rise']:.0f} m over {t[span[1]] - t[span[0]]:.0f} m of bridge, ramps {2 * hp['rise'] / ramp:.0f} m end to end")
    g = cfg["max_grade"] * STEP
    for k in range(1, n):
        z[k] = np.clip(z[k], z[k - 1] - g, z[k - 1] + g)
    for k in range(n - 2, -1, -1):
        z[k] = np.clip(z[k], z[k + 1] - g, z[k + 1] + g)
    floor = cfg.get("min_road_z")
    if floor is not None:
        # Causeways: the elevation data sags under a narrow embankment between skerries; the road stays dry.
        low = int((z < floor).sum())
        z = np.maximum(z, floor)
        log(f"  road raised to {floor:.1f} m at {low} samples")
    cut = zraw - z
    log(f"  road height {z.min():.1f} .. {z.max():.1f} m; ground minus road: mean {cut.mean():.1f}, rms {np.sqrt((cut ** 2).mean()):.1f} m")
    bridge_list = []
    for (a, b) in bridges:
        road_name = max(set(names), key=names.count)
        nm = next((names[q] for q in range(a, b + 1) if names[q] and names[q] != road_name and "Highway" not in names[q]), "")
        built = 0
        for bn in cfg.get("bridge_names", []):
            bx, by = proj.fwd(bn["lat"], bn["lon"])
            if float(np.min((rx[a:b + 1] - bx) ** 2 + (ry[a:b + 1] - by) ** 2)) < 120.0 ** 2:
                nm, built = bn["name"], bn.get("built", 0)
        below = float((z[a:b + 1] - fine_at(rx[a:b + 1], ry[a:b + 1])).max())
        bridge_list.append({"d0": float(t[a]), "d1": float(t[b]), "name": nm, "height": below, **({"built": built} if built else {})})
        log(f"  bridge {nm or '(unnamed)'}: {t[a]:.0f} - {t[b]:.0f} m, {t[b] - t[a]:.0f} m long, {below:.0f} m above the ground")
    gallery_list = []
    for (a, b) in spans(gallery):
        gallery_list.append({"d0": float(t[a]), "d1": float(t[b])})
        log(f"  gallery: {t[a]:.0f} - {t[b]:.0f} m, {t[b] - t[a]:.0f} m long")
    tunnel_list = []
    for (a, b) in tunnels:
        cover = float((fine_at(rx[a:b + 1], ry[a:b + 1]) - z[a:b + 1]).max())
        tunnel_list.append({"d0": float(t[a]), "d1": float(t[b]), "cover": cover})
        log(f"  tunnel: {t[a]:.0f} - {t[b]:.0f} m, {t[b] - t[a]:.0f} m long, up to {cover:.0f} m of rock above")

    # --- named places along the road
    s_, w_, n_, e_ = cfg["bbox"]
    feats = overpass(
        f'[out:json][timeout:90];('
        f'nwr[natural~"^(beach|peak|cape|bay|cliff|saddle|waterfall|glacier)$"][name]({s_},{w_},{n_},{e_});'
        f'nwr[waterway=waterfall][name]({s_},{w_},{n_},{e_});'
        f'nwr[tourism=viewpoint][name]({s_},{w_},{n_},{e_});'
        f'nwr[man_made=lighthouse]({s_},{w_},{n_},{e_});'
        f'nwr[leisure~"^(park|nature_reserve)$"][name]({s_},{w_},{n_},{e_});'
        f'nwr[boundary=protected_area][name]({s_},{w_},{n_},{e_});'
        f'way[waterway~"^(river|stream)$"][name]({s_},{w_},{n_},{e_});'
        f');out tags center geom;', f"{rid}_features.json")
    features = []
    for el in feats["elements"]:
        tg = el.get("tags", {})
        nm = tg.get("name", "")
        if nm in cfg.get("skip_places", ()):
            continue
        if el["type"] == "way" and "waterway" in tg:
            # Where does the stream pass under the road?
            g_ = el.get("geometry", [])
            if len(g_) < 2:
                continue
            wx, wy = proj.fwd(np.array([p["lat"] for p in g_]), np.array([p["lon"] for p in g_]))
            best = None
            for q in range(len(wx) - 1):
                d2 = (rx - wx[q]) ** 2 + (ry - wy[q]) ** 2
                kk = int(np.argmin(d2))
                if d2[kk] < 40.0 ** 2 and (best is None or d2[kk] < best[1]):
                    best = (kk, d2[kk])
            if best:
                features.append({"name": nm, "kind": "stream", "d": float(t[best[0]]), "x": float(rx[best[0]]), "y": float(ry[best[0]]), "off": 0.0})
            continue
        c = el.get("center") or ({"lat": el["lat"], "lon": el["lon"]} if "lat" in el else None)
        if not c and el.get("geometry"):
            # A way returned with its geometry has no centre: take the point of it nearest the road.
            g_ = el["geometry"]
            gx_, gy_ = proj.fwd(np.array([p["lat"] for p in g_]), np.array([p["lon"] for p in g_]))
            best_q = min(range(len(g_)), key=lambda q: float(np.min((rx - gx_[q]) ** 2 + (ry - gy_[q]) ** 2)))
            c = g_[best_q]
        if not c:
            continue
        px_, py_ = proj.fwd(c["lat"], c["lon"])
        d2 = (rx - px_) ** 2 + (ry - py_) ** 2
        kk = int(np.argmin(d2))
        off = float(math.sqrt(d2[kk]))
        kind = tg.get("natural") or tg.get("tourism") or tg.get("man_made") or tg.get("leisure") or tg.get("boundary") or ""
        if tg.get("waterway") == "waterfall":
            kind = "waterfall"
        if any(w in nm for w in ("Path", "Trail", "Route")):
            continue   # a footpath mapped as the thing it leads to
        limit = 3000.0 if kind in ("lighthouse", "cape", "peak", "bay", "glacier") else 600.0
        if kind in ("park", "nature_reserve", "protected_area", "waterfall"):
            limit = 1500.0
        if off > limit:
            continue
        f = {"name": nm or kind.title(), "kind": kind, "d": float(t[kk]), "x": float(px_), "y": float(py_), "off": off}
        if kind == "cliff" and el.get("geometry"):
            # Where the cliff runs along the road (the Weeping Wall): the stretch of road within 80 m of it.
            g_ = el["geometry"]
            cx_, cy_ = proj.fwd(np.array([p["lat"] for p in g_]), np.array([p["lon"] for p in g_]))
            ds_ = []
            for q in range(len(cx_)):
                d2 = (rx - cx_[q]) ** 2 + (ry - cy_[q]) ** 2
                kq = int(np.argmin(d2))
                if d2[kq] < 80.0 ** 2:
                    ds_.append(float(t[kq]))
            if ds_:
                f["d0"], f["d1"] = min(ds_), max(ds_)
        features.append(f)
    for pl in cfg.get("places", []):
        px_, py_ = proj.fwd(pl["lat"], pl["lon"])
        d2 = (rx - px_) ** 2 + (ry - py_) ** 2
        kk = int(np.argmin(d2))
        features.append({"name": pl["name"], "kind": pl["kind"], "d": float(t[kk]), "x": float(px_), "y": float(py_), "off": float(math.sqrt(d2[kk]))})
    features.sort(key=lambda f: f["d"])
    for f in features:
        log(f"  place {f['d']:6.0f} m  {f['kind']:15s} {f['name']}  ({f['off']:.0f} m off)")

    # --- streams and rivers near the road (the game draws the falls where they drop steeply)
    glat0, glon0 = proj.inv(fx0, fy1)
    glat1, glon1 = proj.inv(fx1, fy0)
    sd = overpass(f'[out:json][timeout:90];way[waterway~"^(river|stream)$"]({glat0},{glon0},{glat1},{glon1});out tags geom;', f"{rid}_streams.json")
    streams = []
    for el in sd["elements"]:
        g_ = el.get("geometry", [])
        if len(g_) < 2:
            continue
        wx, wy = proj.fwd(np.array([p["lat"] for p in g_]), np.array([p["lon"] for p in g_]))
        ex, ey, _ = densify(wx, wy, [None] * (len(wx) - 1), 8.0)
        inside = (ex > fx0 + 50) & (ex < fx1 - 50) & (ey > fy0 + 50) & (ey < fy1 - 50)
        if inside.sum() < 6:
            continue
        ex, ey = ex[inside], ey[inside]
        pts = np.round(np.stack([ex, ey], axis=1).ravel(), 1).tolist()
        sname = el.get("tags", {}).get("name", "")
        if sname in cfg.get("skip_places", ()):
            sname = ""
        streams.append({"name": sname, "river": el.get("tags", {}).get("waterway") == "river", "pts": pts})
    log(f"  {len(streams)} streams, {sum(len(s_['pts']) // 2 for s_ in streams)} points")

    # --- write
    fq, fzmin, fscale = quantize(fine)
    aq, azmin, ascale = quantize(far)
    flags = bridge.astype(np.float64) + 2.0 * tunnel.astype(np.float64)   # 1 bridge deck, 2 in a tunnel
    samples = np.stack([rx, ry, z, flags], axis=1).astype("<f4")
    blobs = [("samples", blob(samples)), ("fine", blob(fq)), ("fine_cover", blob(fine_cover)),
             ("far", blob(aq)), ("far_cover", blob(far_cover)),
             ("fine_water", blob(fine_widx)), ("far_water", blob(far_widx))]
    header = {
        "version": 1, "id": rid, "title": cfg["title"], "place": cfg["place"],
        "origin": {"lat": proj.lat0, "lon": proj.lon0},
        "step": STEP, "count": int(n), "start": start_d, "finish": finish_d,
        "fine": {"x0": fx0, "y0": fy0, "cell": FINE_CELL, "nx": fnx, "ny": fny, "zmin": fzmin, "zscale": fscale},
        "far": {"x0": ax0, "y0": ay0, "cell": FAR_CELL, "nx": anx, "ny": any_, "zmin": azmin, "zscale": ascale},
        "water": waters, "biome": cfg["biome"], "bridges": bridge_list, "tunnels": tunnel_list, "galleries": gallery_list, "features": features,
        "streams": streams,
        "blobs": {},
        "attribution": "Road and places (c) OpenStreetMap contributors (ODbL). Terrain: AWS Terrain Tiles (USGS 3DEP and others). Land cover: ESA WorldCover 2021 (CC BY 4.0).",
    }
    off = 0
    for name, data in blobs:
        header["blobs"][name] = {"offset": off, "size": len(data)}
        off += len(data)
    hb = json.dumps(header, separators=(",", ":")).encode()
    os.makedirs(OUT, exist_ok=True)
    path_out = os.path.join(OUT, f"{rid}.shroute")
    with open(path_out, "wb") as fo:
        fo.write(b"SHRT")
        fo.write(struct.pack("<II", 1, len(hb)))
        fo.write(hb)
        for _, data in blobs:
            fo.write(data)
    log(f"  wrote {os.path.relpath(path_out, ROOT)} ({os.path.getsize(path_out) / 1e6:.1f} MB)")


if __name__ == "__main__":
    for rid in (sys.argv[1:] or list(ROUTES)):
        build(rid)
