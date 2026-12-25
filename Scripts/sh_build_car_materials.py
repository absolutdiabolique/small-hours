# Small Hours - builds M_SH_Interior, the parameterised material the car's body and cockpit are dressed in
# (vinyl, cloth, leather, plastics, chrome, paint, mirror glass: one material, different parameters).
#
# Safe to run with another editor open on the project: it only creates this one material.
#   UnrealEditor smallhours.uproject "-ExecCmds=py <path>/sh_build_car_materials.py" -SHQuit
# Without it the game falls back to flat-colour materials for the car.

import unreal

MAT_DIR = "/Game/Environment/Materials"
NAME = "M_SH_Interior"
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty


def log(msg):
    unreal.log("SHBUILD: " + msg)


def expr(mat, cls, x, y, **props):
    e = MEL.create_material_expression(mat, cls, x, y)
    for k, v in props.items():
        e.set_editor_property(k, v)
    return e


def link(a, b, pin_in, pin_out=""):
    MEL.connect_material_expressions(a, pin_out, b, pin_in)


def build():
    path = f"{MAT_DIR}/{NAME}"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    mat = unreal.AssetToolsHelpers.get_asset_tools().create_asset(NAME, MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())

    color = expr(mat, unreal.MaterialExpressionVectorParameter, -900, -200, parameter_name="Color",
                 default_value=unreal.LinearColor(0.02, 0.02, 0.02, 1))
    rough = expr(mat, unreal.MaterialExpressionScalarParameter, -900, 100, parameter_name="Roughness", default_value=0.7)
    metal = expr(mat, unreal.MaterialExpressionScalarParameter, -900, 200, parameter_name="Metallic", default_value=0.0)
    spec = expr(mat, unreal.MaterialExpressionScalarParameter, -900, 300, parameter_name="Specular", default_value=0.5)
    grain = expr(mat, unreal.MaterialExpressionScalarParameter, -900, 0, parameter_name="Grain", default_value=0.12)

    # Fine grain in the object's own space (it moves with the car), so vinyl and cloth aren't perfectly flat.
    lp = expr(mat, unreal.MaterialExpressionLocalPosition, -1300, -50)
    n = expr(mat, unreal.MaterialExpressionNoise, -1100, -50, scale=0.6, levels=2, output_min=-1.0, output_max=1.0, quality=1)
    link(lp, n, "Position")
    g = expr(mat, unreal.MaterialExpressionMultiply, -700, -20)
    link(n, g, "A")
    link(grain, g, "B")
    one = expr(mat, unreal.MaterialExpressionAdd, -560, -20, const_b=1.0)
    link(g, one, "A")
    base = expr(mat, unreal.MaterialExpressionMultiply, -400, -150)
    link(color, base, "A")
    link(one, base, "B")
    # Roughness wanders with the same grain.
    gr = expr(mat, unreal.MaterialExpressionMultiply, -560, 120, const_b=0.5)
    link(g, gr, "A")
    r2 = expr(mat, unreal.MaterialExpressionAdd, -420, 120)
    link(rough, r2, "A")
    link(gr, r2, "B")
    r3 = expr(mat, unreal.MaterialExpressionSaturate, -300, 120)
    link(r2, r3, "")

    MEL.connect_material_property(base, "", MP.MP_BASE_COLOR)
    MEL.connect_material_property(r3, "", MP.MP_ROUGHNESS)
    MEL.connect_material_property(metal, "", MP.MP_METALLIC)
    MEL.connect_material_property(spec, "", MP.MP_SPECULAR)
    MEL.recompile_material(mat)
    ok = unreal.EditorAssetLibrary.save_asset(path)
    log(f"{NAME} built, saved {ok}")


try:
    build()
except Exception as e:  # noqa: BLE001
    log(f"EXCEPTION {type(e)} {e}")
if "-shquit" in unreal.SystemLibrary.get_command_line().lower():
    unreal.SystemLibrary.quit_editor()
