# Small Hours - builds M_SH_Lamp: an opaque, unlit, emissive material with a 'Color' parameter, for
# small bright lamps that move (the ghost car's tail lights). Opaque, so it writes motion vectors and
# temporal anti-aliasing doesn't smear it the way it smears an additive one.
#   UnrealEditor smallhours.uproject "-ExecCmds=py <path>/sh_build_fx_materials.py" -SHQuit

import unreal

MAT_DIR = "/Game/Environment/Materials"
MEL = unreal.MaterialEditingLibrary
MP = unreal.MaterialProperty


def log(msg):
    unreal.log("SHBUILD: " + msg)


def build_lamp():
    name = "M_SH_Lamp"
    path = f"{MAT_DIR}/{name}"
    if unreal.EditorAssetLibrary.does_asset_exist(path):
        unreal.EditorAssetLibrary.delete_asset(path)
    tools = unreal.AssetToolsHelpers.get_asset_tools()
    mat = tools.create_asset(name, MAT_DIR, unreal.Material, unreal.MaterialFactoryNew())
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    color = MEL.create_material_expression(mat, unreal.MaterialExpressionVectorParameter, -400, 0)
    color.set_editor_property("parameter_name", "Color")
    color.set_editor_property("default_value", unreal.LinearColor(4.0, 0.1, 0.03, 1.0))
    MEL.connect_material_property(color, "", MP.MP_EMISSIVE_COLOR)
    MEL.recompile_material(mat)
    unreal.EditorAssetLibrary.save_loaded_asset(mat)
    log("lamp material built")


try:
    build_lamp()
except Exception as e:  # noqa: BLE001
    log(f"EXCEPTION {type(e)} {e}")
if "-shquit" in unreal.SystemLibrary.get_command_line().lower():
    unreal.SystemLibrary.quit_editor()
