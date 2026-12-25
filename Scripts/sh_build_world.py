# Small Hours - builds the NightRoad map: a Landscape fitted to the road, plus the ground and asphalt materials.
#
# Run inside the editor after sh_build_vegetation.py (the console command form avoids -ExecutePythonScript,
# which quits the editor as soon as the script returns):
#   UnrealEditor smallhours.uproject "-ExecCmds=py <path>/sh_build_world.py" -SHQuit
# The road, trees, lights and sky are still built at runtime by the game mode; the map holds the terrain.

import os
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


def build_ground_material():
    """Forest floor: the engine's moss texture at two scales, broken up by large-scale colour noise, darker and
    browner on slopes. Coordinates are world-space, so the landscape needs no paint layers."""
    mat = new_material("M_SH_Ground")
    mat.set_editor_property("used_with_instanced_static_meshes", True)   # also dresses the boulders,
    mat.set_editor_property("used_with_nanite", True)                    # which are Nanite meshes
    wp = expr(mat, unreal.MaterialExpressionWorldPosition, -1600, 0)
    xy = expr(mat, unreal.MaterialExpressionComponentMask, -1400, 0, r=True, g=True, b=False, a=False)
    link(wp, xy, "")
    moss = unreal.load_asset(MOSS)
    uv1 = expr(mat, unreal.MaterialExpressionDivide, -1200, -200, const_b=380.0)
    link(xy, uv1, "A")
    uv2 = expr(mat, unreal.MaterialExpressionDivide, -1200, 100, const_b=1530.0)
    link(xy, uv2, "A")
    t1 = expr(mat, unreal.MaterialExpressionTextureSample, -1000, -200, texture=moss)
    link(uv1, t1, "UVs")
    t2 = expr(mat, unreal.MaterialExpressionTextureSample, -1000, 100, texture=moss)
    link(uv2, t2, "UVs")
    mix = expr(mat, unreal.MaterialExpressionLinearInterpolate, -750, -50, const_alpha=0.45)
    link(t1, mix, "A", "RGB")
    link(t2, mix, "B", "RGB")

    # Large patches: greener moss, brown needle litter, pale dry grass.
    macro = noise(mat, wp, -1000, 400, 0.00025, 4)
    green = expr(mat, unreal.MaterialExpressionConstant3Vector, -1000, 600, constant=unreal.LinearColor(0.80, 0.95, 0.62, 1))
    brown = expr(mat, unreal.MaterialExpressionConstant3Vector, -1000, 750, constant=unreal.LinearColor(0.78, 0.58, 0.38, 1))
    tint = expr(mat, unreal.MaterialExpressionLinearInterpolate, -750, 500)
    link(green, tint, "A")
    link(brown, tint, "B")
    link(macro, tint, "Alpha")
    col = expr(mat, unreal.MaterialExpressionMultiply, -550, 100)
    link(mix, col, "A")
    link(tint, col, "B")

    # Slopes: darker earth.
    vn = expr(mat, unreal.MaterialExpressionVertexNormalWS, -1000, 900)
    nz = expr(mat, unreal.MaterialExpressionComponentMask, -850, 900, r=False, g=False, b=True, a=False)
    link(vn, nz, "")
    steep = expr(mat, unreal.MaterialExpressionSubtract, -700, 900, const_a=0.93)
    link(nz, steep, "B")
    steep_s = expr(mat, unreal.MaterialExpressionMultiply, -550, 900, const_b=7.0)
    link(steep, steep_s, "A")
    steep_c = expr(mat, unreal.MaterialExpressionSaturate, -420, 900)
    link(steep_s, steep_c, "")
    earth = expr(mat, unreal.MaterialExpressionMultiply, -420, 300, const_b=0.45)
    link(col, earth, "A")
    final = expr(mat, unreal.MaterialExpressionLinearInterpolate, -250, 200)
    link(col, final, "A")
    link(earth, final, "B")
    link(steep_c, final, "Alpha")
    dark = expr(mat, unreal.MaterialExpressionMultiply, -100, 200, const_b=0.55)
    link(final, dark, "A")

    # Rock on the steep faces (rock cuts, cliffs, crags): layered grey-brown stone, the layers stretched
    # horizontally like bedding planes.
    # The edge of the rock is broken up with noise, so it never follows the landscape's triangles.
    rk_n = noise(mat, wp, -1000, 1000, 0.006, 2)
    rk_nn = expr(mat, unreal.MaterialExpressionMultiply, -850, 1000, const_b=0.10)
    link(rk_n, rk_nn, "A")
    rk0 = expr(mat, unreal.MaterialExpressionSubtract, -700, 1100, const_a=0.80)
    link(nz, rk0, "B")
    rk = expr(mat, unreal.MaterialExpressionAdd, -620, 1050)
    link(rk0, rk, "A")
    link(rk_nn, rk, "B")
    rk_s = expr(mat, unreal.MaterialExpressionMultiply, -550, 1100, const_b=3.0)
    link(rk, rk_s, "A")
    rk_c = expr(mat, unreal.MaterialExpressionSaturate, -420, 1100)
    link(rk_s, rk_c, "")
    squash = expr(mat, unreal.MaterialExpressionConstant3Vector, -1500, 1300, constant=unreal.LinearColor(0.25, 0.25, 2.5, 1))
    spos = expr(mat, unreal.MaterialExpressionMultiply, -1300, 1300)
    link(wp, spos, "A")
    link(squash, spos, "B")
    strata = noise(mat, spos, -1100, 1300, 0.004, 3)
    grain = noise(mat, wp, -1100, 1500, 0.03, 2)
    s1 = expr(mat, unreal.MaterialExpressionMultiply, -900, 1300, const_b=0.7)
    link(strata, s1, "A")
    s2 = expr(mat, unreal.MaterialExpressionAdd, -780, 1300, const_b=0.5)
    link(s1, s2, "A")
    g1 = expr(mat, unreal.MaterialExpressionMultiply, -900, 1500, const_b=0.4)
    link(grain, g1, "A")
    g2 = expr(mat, unreal.MaterialExpressionAdd, -780, 1500, const_b=0.75)
    link(g1, g2, "A")
    stone = expr(mat, unreal.MaterialExpressionConstant3Vector, -780, 1700, constant=unreal.LinearColor(0.075, 0.070, 0.062, 1))
    r1 = expr(mat, unreal.MaterialExpressionMultiply, -620, 1400)
    link(stone, r1, "A")
    link(s2, r1, "B")
    rock = expr(mat, unreal.MaterialExpressionMultiply, -480, 1450)
    link(r1, rock, "A")
    link(g2, rock, "B")
    out = expr(mat, unreal.MaterialExpressionLinearInterpolate, -60, 400)
    link(dark, out, "A")
    link(rock, out, "B")
    link(rk_c, out, "Alpha")
    MEL.connect_material_property(out, "", MP.MP_BASE_COLOR)

    rough = expr(mat, unreal.MaterialExpressionLinearInterpolate, -250, 450, const_a=0.93, const_b=0.80)
    link(rk_c, rough, "Alpha")
    MEL.connect_material_property(rough, "", MP.MP_ROUGHNESS)
    spec = expr(mat, unreal.MaterialExpressionConstant, -250, 550, r=0.3)
    MEL.connect_material_property(spec, "", MP.MP_SPECULAR)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("ground material built")
    return mat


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


state = {"phase": 0, "ticks": 0, "land": None, "world": None}


def les():
    return unreal.get_editor_subsystem(unreal.LandscapeEditorSubsystem)


def step():
    p = state["phase"]
    if p == 0:
        build_asphalt_material()
        ground = build_ground_material()
        unreal.EditorLoadingAndSavingUtils.new_blank_map(False)
        world = unreal.get_editor_subsystem(unreal.UnrealEditorSubsystem).get_editor_world()
        state["world"] = world
        build_dir = os.path.join(unreal.Paths.project_saved_dir(), "SHBuild")
        os.makedirs(build_dir, exist_ok=True)
        hm = os.path.abspath(os.path.join(build_dir, "terrain.r16"))
        lay = unreal.SHWorldTools.write_terrain_heightmap(world, hm)
        log(f"heightmap {hm} ok={lay.ok} at {lay.location}, {lay.components_x}x{lay.components_y} components")
        if not lay.ok:
            raise RuntimeError("heightmap failed")
        # The importer needs the size of a non-square raw heightmap from a sidecar file.
        import json
        with open(os.path.join(build_dir, "terrain.json"), "w") as f:
            json.dump({"width": lay.components_x * lay.quads_per_component + 1,
                       "height": lay.components_y * lay.quads_per_component + 1, "bpp": 16}, f)
        land = les().create_landscape(lay.location, unreal.Rotator(0, 0, 0), unreal.Vector(lay.quad_size, lay.quad_size, lay.scale_z),
                                      unreal.IntPoint(lay.components_x, lay.components_y), 1, lay.quads_per_component, ground, 2)
        land.set_actor_label("Terrain")
        les().import_heightmap_from_file(land, "Layer", hm, False, False)
        state["land"] = land
        state["hm"] = hm
        log(f"landscape created, resolution {les().get_landscape_resolution(land)}")
        state["phase"] = 1
        return
    if p == 1:
        state["ticks"] += 1
        if state["ticks"] < 60:
            return
        # Exporting the merged result runs any pending edit-layer merge, so the saved textures are current.
        check = state["hm"].replace("terrain.r16", "terrain_merged.r16")
        les().export_heightmap_to_file(state["land"], "", check, True)
        with open(state["hm"], "rb") as a, open(check, "rb") as b:
            log(f"merged heightmap matches import: {a.read() == b.read()}")
        state["phase"] = 2
        state["ticks"] = 0
        return
    if p == 2:
        state["ticks"] += 1
        if state["ticks"] < 30:
            return
        ok = unreal.EditorLoadingAndSavingUtils.save_map(state["world"], MAP_PATH)
        log(f"map saved to {MAP_PATH}: {ok}")
        state["phase"] = 3
        return
    if p == 3:
        unreal.unregister_slate_post_tick_callback(handle)
        log("world build done")
        if "-shquit" in unreal.SystemLibrary.get_command_line().lower():
            unreal.SystemLibrary.quit_editor()
        state["phase"] = 4


def on_tick(dt):
    if state["phase"] >= 4:
        return
    try:
        step()
    except BaseException as e:
        import traceback
        log(f"EXCEPTION {type(e)} {e}\n{traceback.format_exc()}")
        state["phase"] = 3


handle = unreal.register_slate_post_tick_callback(on_tick)
log("world script armed")
