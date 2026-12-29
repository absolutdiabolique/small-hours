# Small Hours - builds the story-mode route materials: M_SH_Terrain (ground coloured by the route's vertex
# colours: land cover, slope, height), M_SH_Stone (boulders, concrete, guardrail steel) and M_SH_Water (sea
# and lake: depth colour, ripples, surf at the shore).
#   UnrealEditor smallhours.uproject "-ExecCmds=py <path>/sh_build_route_materials.py" -SHQuit
#
# Vertex colours hold the square root of the linear colour (8-bit precision for dark ground); both materials
# square it back.

import unreal

MAT_DIR = "/Game/Environment/Materials"
WATER_NORMAL = "/Engine/Functions/Engine_MaterialFunctions02/ExampleContent/Textures/water_n.water_n"

MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty


def log(msg):
    unreal.log("SHBUILD: " + msg)


def new_material(name):
    path = f"{MAT_DIR}/{name}"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    return tools.create_asset(name, MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())


def expr(mat, cls, x, y, **props):
    e = MEL.create_material_expression(mat, cls, x, y)
    for k, v in props.items():
        e.set_editor_property(k, v)
    return e


def link(a, b, pin_in, pin_out=""):
    MEL.connect_material_expressions(a, pin_out, b, pin_in)


def noise(mat, pos, x, y, scale, levels, lo=0.0, hi=1.0):
    n = expr(mat, unreal.MaterialExpressionNoise, x, y, scale=scale, levels=levels, output_min=lo, output_max=hi, quality=1)
    link(pos, n, "Position")
    return n


def squared_vertex_rgb(mat, x, y):
    vc = expr(mat, unreal.MaterialExpressionVertexColor, x, y)
    rgb = expr(mat, unreal.MaterialExpressionComponentMask, x + 150, y, r=True, g=True, b=True, a=False)
    link(vc, rgb, "")
    sq = expr(mat, unreal.MaterialExpressionMultiply, x + 300, y)
    link(rgb, sq, "A")
    link(rgb, sq, "B")
    return vc, sq


NOISE_TEX = "/Engine/MaterialTemplates/Textures/T_Noise01.T_Noise01"            # soft blotches; linear mean 0.255, sd 0.212
STONE_TEX = "/Engine/EngineMaterials/T_Default_MacroVariation.T_Default_MacroVariation"   # lichen-spotted stone; 0.48, 0.214
MOSS_TEX = "/Engine/StarterContent/Textures/T_ground_Moss_D.T_ground_Moss_D"     # luminance mean 0.154, sd 0.095


class Graph:
    """Small helpers for wiring scalar maths in a material graph."""

    def __init__(self, mat):
        self.mat = mat
        self.y = 0

    def node(self, cls, x=-600, **props):
        self.y += 70
        return expr(self.mat, cls, x, self.y, **props)

    def mul(self, a, b=None, k=None, pin=""):
        m = self.node(unreal.MaterialExpressionMultiply, const_b=k if k is not None else 1.0)
        link(a, m, "A", pin)
        if b is not None:
            link(b, m, "B")
        return m

    def add(self, a, b=None, k=None, pin=""):
        m = self.node(unreal.MaterialExpressionAdd, const_b=k if k is not None else 0.0)
        link(a, m, "A", pin)
        if b is not None:
            link(b, m, "B")
        return m

    def zscore(self, a, mean, sd, pin=""):
        # (a - mean) / sd: a texture's variation centred on zero, one unit per standard deviation
        return self.mul(self.add(a, k=-mean, pin=pin), k=1.0 / sd)

    def factor(self, z, amount, weight=None):
        # 1 + amount * z (* weight): a brightness multiplier around one
        m = self.mul(z, k=amount)
        if weight is not None:
            m = self.mul(m, weight)
        return self.add(m, k=1.0)

    def sat(self, a):
        n = self.node(unreal.MaterialExpressionSaturate)
        link(a, n, "")
        return n

    def mask(self, a, r=False, g=False, b=False):
        n = self.node(unreal.MaterialExpressionComponentMask, r=r, g=g, b=b, a=False)
        link(a, n, "")
        return n

    def append(self, a, b):
        n = self.node(unreal.MaterialExpressionAppendVector)
        link(a, n, "A")
        link(b, n, "B")
        return n

    def tex(self, texture, uv):
        t = self.node(unreal.MaterialExpressionTextureSample, x=-900, texture=texture)
        link(uv, t, "UVs")
        return t

    def scalar_param(self, name, value):
        return self.node(unreal.MaterialExpressionScalarParameter, x=-1200, parameter_name=name, default_value=value)


def build_terrain():
    # Ground colour from the vertex colours (land cover, slope, height), times brightness variation from
    # tiling textures (cheaper than procedural noise over the biggest surface on screen):
    #   * soft blotches at 2.5 m, 7 m and 23 m (T_Noise01 keeps its contrast in every mip, so the ground stays
    #     mottled at any distance), which also bend the normal like a bumpy surface: grass tussocks, ruts and
    #     hummocks that catch a low sun;
    #   * up close, the grain of the engine's moss texture (its luminance only, so the land cover keeps its hue);
    #   * 200 m / 900 m macro variation that also drifts the hue (drier here, greener there);
    #   * on steep ground (road cuts, crags), lichen-spotted stone projected onto the vertical faces.
    # The normal is in world space (the terrain meshes have no useful tangents).
    mat = new_material("M_SH_Terrain")
    mat.set_editor_property("tangent_space_normal", False)
    g = Graph(mat)
    noise_tex = unreal.load_asset(NOISE_TEX)
    stone_tex = unreal.load_asset(STONE_TEX)
    moss_tex = unreal.load_asset(MOSS_TEX)
    _, base = squared_vertex_rgb(mat, -1400, -600)
    wp = expr(mat, unreal.MaterialExpressionWorldPosition, -1900, 0)
    xy = g.mask(wp, r=True, g=True)

    def slope(h0, h1, k):
        d = g.node(unreal.MaterialExpressionSubtract)
        link(h1, d, "A", "R")
        link(h0, d, "B", "R")
        return g.mul(d, k=k)

    near_z = []
    grad = []
    for tile, off, bump, amount in ((250.0, 0.13, 9.0, 0.12), (700.0, 0.41, 22.0, 0.10), (2300.0, 0.77, 0.0, 0.11)):
        uv = g.add(g.mul(xy, k=1.0 / tile), g.node(unreal.MaterialExpressionConstant2Vector, r=off, g=off * 1.7))
        h0 = g.tex(noise_tex, uv)
        near_z.append(g.factor(g.zscore(h0, 0.255, 0.212, "R"), amount))
        if bump > 0.0:
            hx = g.tex(noise_tex, g.add(uv, g.node(unreal.MaterialExpressionConstant2Vector, r=1.0 / 256.0, g=0.0)))
            hy = g.tex(noise_tex, g.add(uv, g.node(unreal.MaterialExpressionConstant2Vector, r=0.0, g=1.0 / 256.0)))
            k = bump * 256.0 / tile
            grad.append(g.append(slope(h0, hx, k), slope(h0, hy, k)))
    f_noise = g.mul(g.mul(near_z[0], near_z[1]), near_z[2])

    # near grain
    moss = g.tex(moss_tex, g.mul(xy, k=1.0 / 160.0))
    lum = g.node(unreal.MaterialExpressionDotProduct)
    link(moss, lum, "A", "RGB")
    w = g.node(unreal.MaterialExpressionConstant3Vector, constant=unreal.LinearColor(0.3, 0.59, 0.11, 1))
    link(w, lum, "B")
    depth = g.node(unreal.MaterialExpressionPixelDepth)
    near = g.sat(g.add(g.mul(depth, k=-1.0 / 5500.0), k=1.27))     # 1 up to 15 m, 0 beyond 70 m
    f_near = g.factor(g.zscore(lum, 0.154, 0.095), 0.30, near)

    # macro variation
    m3 = g.tex(stone_tex, g.mul(xy, k=1.0 / 20000.0))
    xy_sw = g.append(g.mask(xy, g=True), g.mask(xy, r=True))      # swapped axes so the layers don't line up
    m4 = g.tex(stone_tex, g.mul(xy_sw, k=1.0 / 90000.0))
    z3 = g.zscore(m3, 0.48, 0.214, "R")
    z4 = g.zscore(m4, 0.48, 0.214, "R")
    f_macro = g.add(g.add(g.mul(z3, k=0.09), g.mul(z4, k=0.08)), k=1.0)

    # stone on steep faces
    vn = g.node(unreal.MaterialExpressionVertexNormalWS)
    nz = g.mask(vn, b=True)
    steep = g.sat(g.mul(g.add(nz, k=-0.80), k=-5.0))              # 0 below 37 degrees, 1 above 53
    yz = g.mul(g.mask(wp, g=True, b=True), k=1.0 / 320.0)
    xz = g.mul(g.mask(wp, r=True, b=True), k=1.0 / 320.0)
    sa = g.tex(stone_tex, yz)
    sb = g.tex(stone_tex, xz)
    nx = g.mask(vn, r=True)
    ny = g.mask(vn, g=True)
    wa = g.mul(nx, nx)
    wb = g.mul(ny, ny)
    wsum = g.add(g.add(wa, wb), k=0.001)
    stone = g.node(unreal.MaterialExpressionDivide)
    link(g.add(g.mul(sa, wa, pin="R"), g.mul(sb, wb, pin="R")), stone, "A")
    link(wsum, stone, "B")
    f_rock = g.factor(g.zscore(stone, 0.48, 0.214), 0.30, steep)

    var = g.mul(g.mul(f_near, f_noise), g.mul(f_macro, f_rock))
    var_c = g.node(unreal.MaterialExpressionMax, const_b=0.25)
    link(var, var_c, "A")
    col = g.mul(base, var_c)

    # the big macro layer drifts the hue a little: drier and browner here, greener there
    tint = g.node(unreal.MaterialExpressionConstant3Vector, constant=unreal.LinearColor(1.06, 1.0, 0.86, 1.0))
    warm = g.mul(col, tint)
    hue = g.sat(g.add(g.mul(z4, k=0.43), k=0.5))
    final = g.node(unreal.MaterialExpressionLinearInterpolate, x=-200)
    link(col, final, "A")
    link(warm, final, "B")
    link(hue, final, "Alpha")
    MEL.connect_material_property(final, "", MP.MP_BASE_COLOR)

    # bumps: tilt the vertex normal against the slope of the height field
    gsum = g.add(grad[0], grad[1])
    tilt = g.append(g.mul(gsum, k=-1.0), g.node(unreal.MaterialExpressionConstant, r=0.0))
    bent = g.node(unreal.MaterialExpressionNormalize, x=-200)
    link(g.add(vn, tilt), bent, "VectorInput")
    MEL.connect_material_property(bent, "", MP.MP_NORMAL)

    rough = g.node(unreal.MaterialExpressionLinearInterpolate, x=-200, const_a=0.97, const_b=0.80)
    link(g.sat(g.mul(lum, k=2.5)), rough, "Alpha")
    MEL.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    spec = g.node(unreal.MaterialExpressionConstant, x=-200, r=0.3)
    MEL.connect_material_property(spec, "", MP.MP_SPECULAR)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("terrain material built")


def build_stone():
    # Boulders, bridge concrete and guardrail steel on the story roads: a colour parameter times the engine's
    # lichen-spotted stone texture, projected from all three axes (triplanar, weighted by the squared normal),
    # with optional bedding layers. Parameters: Color, Detail (how strong the stone pattern is), Layers,
    # Scale (cm per tile), Roughness, Metallic.
    mat = new_material("M_SH_Stone")
    mat.set_editor_property("used_with_instanced_static_meshes", True)
    mat.set_editor_property("used_with_nanite", True)
    g = Graph(mat)
    stone_tex = unreal.load_asset(STONE_TEX)
    noise_tex = unreal.load_asset(NOISE_TEX)
    color = expr(mat, unreal.MaterialExpressionVectorParameter, -1200, -300, parameter_name="Color",
                 default_value=unreal.LinearColor(0.30, 0.29, 0.27, 1.0))
    detail = g.scalar_param("Detail", 0.6)
    layers = g.scalar_param("Layers", 0.0)
    scale = g.scalar_param("Scale", 250.0)
    rough_p = g.scalar_param("Roughness", 0.85)
    metal_p = g.scalar_param("Metallic", 0.0)

    wp = expr(mat, unreal.MaterialExpressionWorldPosition, -1900, 0)
    uvw = g.node(unreal.MaterialExpressionDivide)
    link(wp, uvw, "A")
    link(scale, uvw, "B")
    tx = g.tex(stone_tex, g.mask(uvw, g=True, b=True))
    ty = g.tex(stone_tex, g.mask(uvw, r=True, b=True))
    tz = g.tex(stone_tex, g.mask(uvw, r=True, g=True))
    tri = g.append(g.append(g.mask(tx, r=True), g.mask(ty, r=True)), g.mask(tz, r=True))
    vn = g.node(unreal.MaterialExpressionVertexNormalWS)
    n2 = g.mul(vn, vn)
    dot = g.node(unreal.MaterialExpressionDotProduct)
    link(tri, dot, "A")
    link(n2, dot, "B")
    f_stone = g.add(g.mul(g.mul(g.zscore(dot, 0.48, 0.214), detail), k=0.45), k=1.0)

    # bedding layers: blotchy noise stretched along the horizontal
    xy = g.mask(wp, r=True, g=True)
    hsum = g.node(unreal.MaterialExpressionDotProduct)
    link(xy, hsum, "A")
    ones = g.node(unreal.MaterialExpressionConstant2Vector, r=0.7, g=0.7)
    link(ones, hsum, "B")
    zz = g.mask(wp, b=True)
    luv = g.append(g.mul(hsum, k=1.0 / 2600.0), g.mul(zz, k=1.0 / 240.0))
    lay = g.tex(noise_tex, luv)
    f_lay = g.add(g.mul(g.mul(g.zscore(lay, 0.255, 0.212, "R"), layers), k=0.22), k=1.0)

    var = g.mul(f_stone, f_lay)
    var_c = g.node(unreal.MaterialExpressionMax, const_b=0.15)
    link(var, var_c, "A")
    col = g.mul(color, var_c)
    MEL.connect_material_property(col, "", MP.MP_BASE_COLOR)
    # lichen and grime are rougher than the bare surface
    rough = g.add(rough_p, g.mul(g.mul(g.zscore(dot, 0.48, 0.214), detail), k=-0.06))
    MEL.connect_material_property(g.sat(rough), "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(metal_p, "", MP.MP_METALLIC)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("stone material built")


def build_water():
    mat = new_material("M_SH_Water")
    tex = unreal.load_asset(WATER_NORMAL)
    vc, base = squared_vertex_rgb(mat, -1500, -500)
    wp = expr(mat, unreal.MaterialExpressionWorldPosition, -1700, 100)
    xy = expr(mat, unreal.MaterialExpressionComponentMask, -1550, 100, r=True, g=True, b=False, a=False)
    link(wp, xy, "")

    def layer(scale, sx, sy, y):
        uv = expr(mat, unreal.MaterialExpressionMultiply, -1350, y, const_b=scale)
        link(xy, uv, "A")
        pan = expr(mat, unreal.MaterialExpressionPanner, -1200, y, speed_x=sx, speed_y=sy)
        link(uv, pan, "Coordinate")
        s = expr(mat, unreal.MaterialExpressionTextureSample, -1000, y, texture=tex,
                 sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        link(pan, s, "UVs")
        return s

    s1 = layer(1.0 / 700.0, 0.010, 0.006, 100)
    s2 = layer(1.0 / 2100.0, -0.005, 0.009, 400)
    s3 = layer(1.0 / 160.0, 0.03, -0.02, 700)
    n12 = expr(mat, unreal.MaterialExpressionAdd, -750, 250)
    link(s1, n12, "A")
    link(s2, n12, "B")
    n123 = expr(mat, unreal.MaterialExpressionAdd, -600, 400)
    link(n12, n123, "A")
    s3w = expr(mat, unreal.MaterialExpressionMultiply, -750, 700, const_b=0.5)
    link(s3, s3w, "A")
    link(s3w, n123, "B")
    flat = expr(mat, unreal.MaterialExpressionMultiply, -450, 400)
    link(n123, flat, "A")
    # 'Chop' (1 calm .. 3 a gale) steepens the ripples.
    chop = expr(mat, unreal.MaterialExpressionScalarParameter, -900, 560, parameter_name="Chop", default_value=1.0)
    kxy = expr(mat, unreal.MaterialExpressionMultiply, -750, 560, const_b=0.55)
    link(chop, kxy, "A")
    one = expr(mat, unreal.MaterialExpressionConstant, -750, 660, r=1.0)
    kxy2 = expr(mat, unreal.MaterialExpressionAppendVector, -650, 560)
    link(kxy, kxy2, "A")
    link(kxy, kxy2, "B")
    k = expr(mat, unreal.MaterialExpressionAppendVector, -600, 620)
    link(kxy2, k, "A")
    link(one, k, "B")
    link(k, flat, "B")
    nrm = expr(mat, unreal.MaterialExpressionNormalize, -300, 400)
    link(flat, nrm, "")

    # Surf: the shore band (vertex alpha) broken up by moving noise.
    t = expr(mat, unreal.MaterialExpressionTime, -1700, 900)
    tv = expr(mat, unreal.MaterialExpressionMultiply, -1550, 900)
    link(t, tv, "A")
    tvec = expr(mat, unreal.MaterialExpressionConstant3Vector, -1700, 1000, constant=unreal.LinearColor(35.0, 22.0, 60.0, 0.0))
    link(tvec, tv, "B")
    moved = expr(mat, unreal.MaterialExpressionAdd, -1400, 900)
    link(wp, moved, "A")
    link(tv, moved, "B")
    fn = noise(mat, moved, -1250, 900, 0.006, 3, -0.4, 1.4)
    foam_raw = expr(mat, unreal.MaterialExpressionMultiply, -1050, 1000)
    link(fn, foam_raw, "A")
    link(vc, foam_raw, "B", "A")   # the vertex colour's alpha pin: the shore band
    # 'Whitecaps' (0 calm .. 1 a gale): breaking crests out on the open water too, where the moving noise peaks.
    caps_p = expr(mat, unreal.MaterialExpressionScalarParameter, -1250, 1150, parameter_name="Whitecaps", default_value=0.0)
    fn2 = noise(mat, moved, -1250, 1250, 0.02, 2, 0.0, 1.0)
    crest = expr(mat, unreal.MaterialExpressionSubtract, -1100, 1250, const_b=0.62)
    link(fn2, crest, "A")
    crest4 = expr(mat, unreal.MaterialExpressionMultiply, -1000, 1250, const_b=4.0)
    link(crest, crest4, "A")
    crest_s = expr(mat, unreal.MaterialExpressionSaturate, -900, 1250)
    link(crest4, crest_s, "")
    caps = expr(mat, unreal.MaterialExpressionMultiply, -800, 1200)
    link(crest_s, caps, "A")
    link(caps_p, caps, "B")
    foam_sum = expr(mat, unreal.MaterialExpressionAdd, -950, 1050)
    link(foam_raw, foam_sum, "A")
    link(caps, foam_sum, "B")
    foam = expr(mat, unreal.MaterialExpressionSaturate, -900, 1000)
    link(foam_sum, foam, "")

    white = expr(mat, unreal.MaterialExpressionConstant3Vector, -500, -300, constant=unreal.LinearColor(0.75, 0.78, 0.78, 1.0))
    col = expr(mat, unreal.MaterialExpressionLinearInterpolate, -250, -400)
    link(base, col, "A")
    link(white, col, "B")
    link(foam, col, "Alpha")
    MEL.connect_material_property(col, "", MP.MP_BASE_COLOR)
    rough = expr(mat, unreal.MaterialExpressionLinearInterpolate, -250, 800, const_a=0.045, const_b=0.6)
    link(foam, rough, "Alpha")
    MEL.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    spec = expr(mat, unreal.MaterialExpressionConstant, -250, 950, r=0.45)
    MEL.connect_material_property(spec, "", MP.MP_SPECULAR)
    up = expr(mat, unreal.MaterialExpressionConstant3Vector, -300, 600, constant=unreal.LinearColor(0.0, 0.0, 1.0, 1.0))
    nfinal = expr(mat, unreal.MaterialExpressionLinearInterpolate, -100, 450)
    link(nrm, nfinal, "A")
    link(up, nfinal, "B")
    link(foam, nfinal, "Alpha")
    MEL.connect_material_property(nfinal, "", MP.MP_NORMAL)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("water material built")


def build_falls():
    # Falling and cascading water (Stigfossen, Haystack Creek, the Weeping Wall): ribbons laid over the rock,
    # U along the stream (downhill), V across. White water streaks pour down them; the edges and the vertex
    # alpha (how hard the stream drops) thin it out to wet rock.
    mat = new_material("M_SH_Falls")
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_MASKED)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("opacity_mask_clip_value", 0.4)
    g = Graph(mat)
    noise_tex = unreal.load_asset(NOISE_TEX)
    vc = expr(mat, unreal.MaterialExpressionVertexColor, -1700, 900)
    uv = expr(mat, unreal.MaterialExpressionTextureCoordinate, -1900, 0)

    def streak(su, sv, speed, y):
        s = expr(mat, unreal.MaterialExpressionMultiply, -1650, y)
        link(uv, s, "A")
        k = expr(mat, unreal.MaterialExpressionConstant2Vector, -1800, y + 80, r=su, g=sv)
        link(k, s, "B")
        pan = expr(mat, unreal.MaterialExpressionPanner, -1500, y, speed_x=speed, speed_y=0.0)
        link(s, pan, "Coordinate")
        t = expr(mat, unreal.MaterialExpressionTextureSample, -1300, y, texture=noise_tex)
        link(pan, t, "UVs")
        return g.zscore(t, 0.255, 0.212, pin="R")

    za = streak(0.5, 3.0, 0.9, 0)
    zb = streak(1.2, 7.0, 1.6, 300)
    z = g.add(za, zb)                                   # mean 0, sd ~1.4
    v = g.mask(uv, g=True)
    c = g.add(g.mul(v, k=2.0), k=-1.0)
    edge = g.add(g.mul(g.mul(c, c), k=-1.0), k=1.0)     # 1 in the middle, 0 at the edges
    strength = g.mul(edge)
    link(vc, strength, "B", "A")   # the vertex colour's alpha: how hard the stream drops
    opacity = g.sat(g.add(g.add(g.mul(z, k=0.22), g.mul(strength, k=0.9)), k=0.05))
    MEL.connect_material_property(opacity, "", MP.MP_OPACITY_MASK)
    foam = g.sat(g.add(g.mul(z, k=0.25), k=0.6))
    col = g.node(unreal.MaterialExpressionLinearInterpolate)
    dark = g.node(unreal.MaterialExpressionConstant3Vector, constant=unreal.LinearColor(0.10, 0.12, 0.12, 1.0))
    white = g.node(unreal.MaterialExpressionConstant3Vector, constant=unreal.LinearColor(0.80, 0.84, 0.86, 1.0))
    link(dark, col, "A")
    link(white, col, "B")
    link(foam, col, "Alpha")
    MEL.connect_material_property(col, "", MP.MP_BASE_COLOR)
    rough = g.node(unreal.MaterialExpressionConstant, r=0.3)
    MEL.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("falls material built")


import sys
ONLY = [a.strip('"\'') for a in sys.argv[1:] + unreal.SystemLibrary.get_command_line().split() if a.strip('"\'').lower().startswith("-shonly=")]
_all = (build_terrain, build_stone, build_water, build_falls)
if ONLY:
    names = ONLY[0].split("=", 1)[1].split(",")
    _all = tuple(f for f in _all if f.__name__.replace("build_", "") in names)
for fn in _all:
    try:
        fn()
    except Exception as e:  # noqa: BLE001
        log(f"EXCEPTION in {fn.__name__}: {type(e)} {e}")
if "-shquit" in unreal.SystemLibrary.get_command_line().lower():
    unreal.SystemLibrary.quit_editor()
