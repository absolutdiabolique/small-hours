# Small Hours - generates the vegetation meshes from the engine's Procedural Vegetation Editor presets.
#
# Run inside the editor (it needs the editor ticking, so it is driven by a ticker callback):
#   UnrealEditor smallhours.uproject -ExecutePythonScript="<path>/Scripts/sh_build_vegetation.py"
# Writes static meshes to /Game/Environment/Vegetation and quits the editor when started with -SHQuit.

import time
import unreal

DEST = "/Game/Environment/Vegetation"
GRAPHS = "/Game/Environment/Vegetation/Graphs"
TIMEOUT = 2400.0
# The presets are tuned for hero trees; a roadside forest needs far fewer, larger foliage cards, and fewer cards also
# keep the merged mesh small enough to build in minutes rather than hours.
FOLIAGE_THINNING = 3.0

# (keyword in the sample's path, output mesh name)
WANTED = [
    ("Conifer", "SM_PVE_Conifer"),
    ("Deciduous_Tree", "SM_PVE_Deciduous"),
    ("Shrub", "SM_PVE_Shrub"),
    ("Plant", "SM_PVE_Plant"),
]


def log(msg):
    unreal.log("SHBUILD: " + msg)


def sub():
    return unreal.get_editor_subsystem(unreal.ProceduralVegetationEditorSubsystem)


def start():
    s = sub()
    support = s.get_export_support()
    log(f"export support nanite={support.nanite_supported} foliage={support.nanite_foliage_supported} voxels={support.nanite_voxels_supported}")
    samples = list(s.list_assets("/ProceduralVegetationEditor"))
    log(f"samples: {samples}")
    jobs = []
    for key, mesh_name in WANTED:
        match = [p for p in samples if key.lower() in p.lower()]
        if not match:
            log(f"no sample for {key}")
            continue
        jobs.append((match[0], mesh_name))
    return jobs


state = {"jobs": None, "i": 0, "phase": "start", "graph": None, "result": None, "t0": 0.0, "node": None, "done": [], "failed": []}


def thin_foliage(graph):
    tools = unreal.SHWorldTools
    for n in graph.get_editor_property("nodes"):
        st = n.get_settings()
        if type(st).__name__ != "PVFoliageDistributorSettings":
            continue
        spacing = "HormoneBasedSettings.DistributionSettings.InstanceSpacing"
        scale = "HormoneBasedSettings.ScaleSettings.BaseScale"
        density = "ParametricSettings.SpacingSettings.BranchDensity"
        before = [tools.get_property_by_path(st, p) for p in (spacing, scale, density)]
        try:
            tools.set_property_by_path(st, spacing, str(float(before[0]) * FOLIAGE_THINNING))
            tools.set_property_by_path(st, scale, str(float(before[1]) * 1.4))
            tools.set_property_by_path(st, density, str(max(1, int(round(float(before[2]) / FOLIAGE_THINNING)))))
        except Exception as e:
            log(f"thinning failed on {n.get_name()}: {e}")
        after = [tools.get_property_by_path(st, p) for p in (spacing, scale, density)]
        log(f"{n.get_name()}: spacing/scale/density {before} -> {after}")


def begin_job():
    s = sub()
    sample, mesh_name = state["jobs"][state["i"]]
    log(f"job {mesh_name} from {sample}")
    graph = s.create_graph(mesh_name.replace("SM_", "PVG_"), GRAPHS, unreal.load_asset(sample))
    state["graph"] = graph
    entries = s.get_export_settings(graph)
    node = entries[0].node_name
    state["node"] = node
    settings = entries[0].settings.copy()
    try:
        log("export settings: " + ", ".join(f"{p}={settings.get_editor_property(p)}" for p in
                                             ["export_mesh_type", "create_nanite_foliage", "mesh_name", "content_browser_folder", "replace_policy"]))
    except Exception as e:
        log(f"could not print settings: {e}")
    settings.set_editor_property("content_browser_folder", unreal.DirectoryPath(path=DEST))
    settings.set_editor_property("mesh_name", mesh_name)
    settings.set_editor_property("export_mesh_type", unreal.PVExportMeshType.STATIC_MESH)
    settings.set_editor_property("replace_policy", unreal.PVAssetReplacePolicy.REPLACE)
    # Voxelize (the presets' choice) needs experimental voxel support; Preserve Area keeps thin needle and leaf
    # cards from vanishing as Nanite simplifies distant trees.
    settings.set_editor_property("nanite_shape_preservation", unreal.NaniteShapePreservation.PRESERVE_AREA)
    try:
        settings.set_editor_property("create_nanite_foliage", False)
    except Exception as e:
        log(f"create_nanite_foliage not settable: {e}")
    thin_foliage(graph)
    log("settings applied; executing graph")
    ex = s.execute_graph(graph)
    log(f"execute started: {ex}")
    state["result"] = s.export_with_settings(graph, node, settings, True, True)
    log(f"export started: complete={state['result'].is_complete} error={state['result'].error}")
    state["t0"] = time.monotonic()


def finish_job():
    sample, mesh_name = state["jobs"][state["i"]]
    r = state["result"]
    if r.error:
        log(f"FAILED {mesh_name}: {r.error}")
        state["failed"].append(mesh_name)
        return
    for n in r.value.nodes:
        log(f"{mesh_name}: {n.status} {n.message} assets={list(n.created_assets)} warnings={list(n.warnings)}")
        for path in n.created_assets:
            asset = unreal.load_asset(path)
            if isinstance(asset, unreal.StaticMesh):
                b = asset.get_bounding_box()
                log(f"  mesh {path} bounds min={b.min} max={b.max} lods={asset.get_num_lods()}")
    log(f"warnings: {list(r.value.warnings)}")
    state["done"].append(mesh_name)


def on_tick(dt):
    try:
        if state["phase"] == "start":
            state["jobs"] = start()
            state["phase"] = "job"
            return
        if state["phase"] == "job":
            if state["i"] >= len(state["jobs"]):
                state["phase"] = "end"
                return
            if state["result"] is None:
                begin_job()
                return
            if not state["result"].is_complete:
                if time.monotonic() - state["t0"] > TIMEOUT and not state.get("cancelled"):
                    log("timeout; cancelling")
                    state["cancelled"] = True
                    sub().cancel_export(state["graph"])
                return
            log(f"job took {time.monotonic() - state['t0']:.0f}s")
            finish_job()
            state["cancelled"] = False
            unreal.EditorAssetLibrary.save_directory(DEST, only_if_is_dirty=True, recursive=True)
            state["result"] = None
            state["i"] += 1
            return
        if state["phase"] == "end":
            log(f"done={state['done']} failed={state['failed']}")
            state["phase"] = "quit"
            unreal.unregister_slate_post_tick_callback(handle)
            if "-shquit" in unreal.SystemLibrary.get_command_line().lower():
                unreal.SystemLibrary.quit_editor()
    except BaseException as e:
        log(f"EXCEPTION {type(e)} {e}")
        import traceback
        log(traceback.format_exc())
        state["failed"].append(str(e))
        state["result"] = None
        state["i"] += 1 if state["phase"] == "job" else 0
        if state["phase"] == "start":
            state["phase"] = "end"


handle = unreal.register_slate_post_tick_callback(on_tick)
log("vegetation script armed")
