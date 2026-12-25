# Small Hours - rebuilds only M_SH_Asphalt, the road material (with its Wetness parameter for rain).
# The same function is in sh_build_world.py; this runs it alone, in a minute, without touching the map.
#   UnrealEditor smallhours.uproject "-ExecCmds=py <path>/sh_build_road_material.py" -SHQuit

import unreal

MAP_PATH = "/Game/Maps/NightRoad"
MAT_DIR = "/Game/Environment/Materials"
MOSS = "/Engine/StarterContent/Textures/T_ground_Moss_D.T_ground_Moss_D"

# The Landscape's size, position and height range come from the game code (ASHRoad's Landscape constants),
# through unreal.SHWorldTools.write_terrain_heightmap.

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


def build_asphalt_material():
    """Road surfaces: a 'Color' parameter (the road code tints it per surface) broken up by fine aggregate noise
    and larger patches of wear and repair, with matching roughness so wet-looking dark patches catch the lights."""
    mat = new_material("M_SH_Asphalt")
    wp = expr(mat, unreal.MaterialExpressionWorldPosition, -1400, 0)
    color = expr(mat, unreal.MaterialExpressionVectorParameter, -800, -300, parameter_name="Color",
                 default_value=unreal.LinearColor(0.03, 0.03, 0.032, 1))
    fine = noise(mat, wp, -1100, 0, 0.09, 2, 0.0, 1.0)
    mid = noise(mat, wp, -1100, 250, 0.006, 3, 0.0, 1.0)
    coarse = noise(mat, wp, -1100, 500, 0.0012, 3, 0.0, 1.0)
    a = expr(mat, unreal.MaterialExpressionMultiply, -850, 0, const_b=0.30)
    link(fine, a, "A")
    b = expr(mat, unreal.MaterialExpressionMultiply, -850, 250, const_b=0.25)
    link(mid, b, "A")
    c = expr(mat, unreal.MaterialExpressionMultiply, -850, 500, const_b=0.30)
    link(coarse, c, "A")
    ab = expr(mat, unreal.MaterialExpressionAdd, -650, 100)
    link(a, ab, "A")
    link(b, ab, "B")
    abc = expr(mat, unreal.MaterialExpressionAdd, -500, 200)
    link(ab, abc, "A")
    link(c, abc, "B")
    var = expr(mat, unreal.MaterialExpressionAdd, -350, 200, const_b=0.55)
    link(abc, var, "A")
    base = expr(mat, unreal.MaterialExpressionMultiply, -200, -100)
    link(color, base, "A")
    link(var, base, "B")
    # Real asphalt is darker than the tint suggests once headlights hit it at night exposure.
    dim = expr(mat, unreal.MaterialExpressionMultiply, -80, -100, const_b=0.5)
    link(base, dim, "A")
    # Roughness: worn, polished patches are smoother.
    r = expr(mat, unreal.MaterialExpressionLinearInterpolate, -200, 300, const_a=0.80, const_b=0.95)
    link(coarse, r, "Alpha")
    rf = expr(mat, unreal.MaterialExpressionAdd, -50, 350)
    link(r, rf, "A")
    fr = expr(mat, unreal.MaterialExpressionMultiply, -200, 450, const_b=-0.10)
    link(fine, fr, "A")
    link(fr, rf, "B")
    # Wetness (0 dry .. 1 soaked, set by the game in rain): darker, smoother, more specular. Wet
    # asphalt at night swallows the headlights and mirrors the few lights there are; the polished
    # patches go smoothest first, like standing water.
    wet = expr(mat, unreal.MaterialExpressionScalarParameter, -800, 750, parameter_name="Wetness", default_value=0.0)
    wet_dark = expr(mat, unreal.MaterialExpressionLinearInterpolate, 60, -100, const_a=1.0, const_b=0.5)
    link(wet, wet_dark, "Alpha")
    dimw = expr(mat, unreal.MaterialExpressionMultiply, 200, -100)
    link(dim, dimw, "A")
    link(wet_dark, dimw, "B")
    MEL.connect_material_property(dimw, "", MP.MP_BASE_COLOR)
    puddle = expr(mat, unreal.MaterialExpressionLinearInterpolate, 60, 500, const_a=0.06, const_b=0.3)
    link(coarse, puddle, "Alpha")
    rw = expr(mat, unreal.MaterialExpressionLinearInterpolate, 200, 350)
    link(rf, rw, "A")
    link(puddle, rw, "B")
    link(wet, rw, "Alpha")
    MEL.connect_material_property(rw, "", MP.MP_ROUGHNESS)
    specw = expr(mat, unreal.MaterialExpressionLinearInterpolate, 60, 650, const_a=0.15, const_b=0.5)
    link(wet, specw, "Alpha")
    MEL.connect_material_property(specw, "", MP.MP_SPECULAR)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("asphalt material built")
    return mat


try:
    build_asphalt_material()
except Exception as e:  # noqa: BLE001
    log(f"EXCEPTION {type(e)} {e}")
if "-shquit" in unreal.SystemLibrary.get_command_line().lower():
    unreal.SystemLibrary.quit_editor()
