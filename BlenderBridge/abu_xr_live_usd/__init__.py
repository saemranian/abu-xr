bl_info = {
    "name": "Abu XR Live USD Sync",
    "author": "Abu Ecosystem",
    "version": (0, 1, 1, 5),
    "blender": (4, 2, 0),
    "location": "View3D > Sidebar > Abu XR",
    "description": "Streams Blender meshes, OpenUSD scenes, BG/FG layers, and Semantic IDs live to Abu XR Studio",
    "category": "3D View",
}

import json
import math
import socket
import struct
import time
import bpy
from bpy.app.handlers import persistent
from mathutils import Matrix

MAGIC = b"ABUX"
PROTO_VERSION = 1
MSG_FULL_SYNC = 1
MSG_OBJECT_UPSERT = 2
MSG_TRANSFORM_DELTA = 3
MSG_CLEAR_SCENE = 4
MSG_PING = 5

# Blender Z-up -> Abu XR Y-up (-90 deg around X)
M_Z2Y = Matrix.Rotation(-math.pi / 2.0, 4, "X")
M_Z2Y_INV = M_Z2Y.inverted()

_last_auto_sync_ts = 0.0
_sync_in_progress = False


def _pack_packet(msg_type: int, payload: bytes) -> bytes:
    header = struct.pack("<4sIII", MAGIC, PROTO_VERSION, msg_type, len(payload))
    return header + payload


def _blender_matrix_to_abuxr_col_major(mat_world: Matrix) -> list[float]:
    m = M_Z2Y @ mat_world @ M_Z2Y_INV
    # Column-major 16 floats matching glm::mat4
    return [float(m[r][c]) for c in range(4) for r in range(4)]


def _extract_object_payload(obj, depsgraph) -> bytes:
    eval_obj = obj.evaluated_get(depsgraph)
    mesh = eval_obj.to_mesh()
    mesh.calc_loop_triangles()

    verts_blob = bytearray()
    indices_blob = bytearray()

    # Smooth/corner normals compatible across Blender 4.2+ and 5.x
    uv_layer = mesh.uv_layers.active.data if mesh.uv_layers.active else None
    vert_map = {}
    next_idx = 0

    for tri in mesh.loop_triangles:
        n_face = tri.normal
        for loop_idx, v_idx in zip(tri.loops, tri.vertices):
            v = mesh.vertices[v_idx]
            # Convert vertex pos & normal from Blender Z-up to Abu XR Y-up (x, z, -y)
            px, py, pz = v.co.x, v.co.z, -v.co.y
            nx, ny, nz = n_face.x, n_face.z, -n_face.y
            if uv_layer is not None:
                uv = uv_layer[loop_idx].uv
                u, w = float(uv.x), float(uv.y)
            else:
                u, w = 0.0, 0.0

            key = (v_idx, round(nx, 4), round(ny, 4), round(nz, 4), round(u, 4), round(w, 4))
            idx = vert_map.get(key)
            if idx is None:
                idx = next_idx
                next_idx += 1
                vert_map[key] = idx
                verts_blob.extend(struct.pack("<8f", px, py, pz, nx, ny, nz, u, w))
            indices_blob.extend(struct.pack("<I", idx))

    eval_obj.to_mesh_clear()

    base_color = [0.60, 0.62, 0.66, 1.0]
    roughness = float(getattr(obj, "abu_roughness", 0.5))
    metallic = 0.0
    if obj.data.materials and obj.data.materials[0] is not None:
        mat = obj.data.materials[0]
        col = mat.diffuse_color
        base_color = [float(col[0]), float(col[1]), float(col[2]), float(col[3])]
        roughness = float(getattr(mat, "roughness", roughness))
        metallic = float(getattr(mat, "metallic", 0.0))

    meta = {
        "name": obj.name,
        "semantic_id": int(getattr(obj, "abu_semantic_id", 1)),
        "semantic_label": str(getattr(obj, "abu_semantic_label", "")),
        "layer": str(getattr(obj, "abu_layer", "BG")),
        "roughness": roughness,
        "metallic": metallic,
        "visible": not obj.hide_render,
        "base_color": base_color,
        "transform": _blender_matrix_to_abuxr_col_major(obj.matrix_world),
        "vertex_count": next_idx,
        "index_count": len(indices_blob) // 4,
    }
    meta_bytes = json.dumps(meta).encode("utf-8")
    payload = struct.pack("<I", len(meta_bytes)) + meta_bytes + bytes(verts_blob) + bytes(indices_blob)
    return _pack_packet(MSG_OBJECT_UPSERT, payload)


def push_full_scene_to_abuxr(context, host: str, port: int) -> tuple[bool, int, str]:
    depsgraph = context.evaluated_depsgraph_get()
    mesh_objs = [o for o in context.scene.objects if o.type == "MESH" and not o.hide_viewport]

    stream_bytes = bytearray(_pack_packet(MSG_CLEAR_SCENE, b""))
    for obj in mesh_objs:
        stream_bytes.extend(_extract_object_payload(obj, depsgraph))

    try:
        with socket.create_connection((host, port), timeout=2.0) as sock:
            sock.sendall(stream_bytes)
        return True, len(mesh_objs), f"Synced {len(mesh_objs)} meshes ({len(stream_bytes)} bytes)"
    except Exception as exc:
        return False, 0, f"TCP sync failed: {exc}"


@persistent
def _on_depsgraph_update(scene, depsgraph):
    global _last_auto_sync_ts, _sync_in_progress
    if _sync_in_progress or not getattr(scene, "abuxr_auto_sync", False):
        return
    now = time.monotonic()
    if now - _last_auto_sync_ts < 0.06:  # 60ms throttle (~16 Hz live sync)
        return
    _last_auto_sync_ts = now
    _sync_in_progress = True
    try:
        host = getattr(scene, "abuxr_host", "127.0.0.1")
        port = int(getattr(scene, "abuxr_port", 8090))
        push_full_scene_to_abuxr(bpy.context, host, port)
    finally:
        _sync_in_progress = False


class ABUXR_OT_PushScene(bpy.types.Operator):
    bl_idname = "abuxr.push_scene"
    bl_label = "Push Full Scene to Abu XR"
    bl_description = "Send all visible scene meshes, transforms, BG/FG layers, and Semantic IDs to Abu XR Studio"

    def execute(self, context):
        sc = context.scene
        ok, count, msg = push_full_scene_to_abuxr(context, sc.abuxr_host, sc.abuxr_port)
        self.report({"INFO" if ok else "ERROR"}, msg)
        return {"FINISHED" if ok else "CANCELLED"}


class ABUXR_OT_ExportUsd(bpy.types.Operator):
    bl_idname = "abuxr.export_usda"
    bl_label = "Export .usda Snapshot"
    bl_description = "Export Blender scene to .usda with Abu XR custom layer/semantic attributes"
    filepath: bpy.props.StringProperty(subtype="FILE_PATH", default="abu_xr_stage.usda")

    def invoke(self, context, event):
        context.window_manager.fileselect_add(self)
        return {"RUNNING_MODAL"}

    def execute(self, context):
        for obj in context.scene.objects:
            if obj.type == "MESH":
                obj["abu:layer"] = str(obj.abu_layer)
                obj["abu:semanticId"] = int(obj.abu_semantic_id)
                obj["abu:semanticLabel"] = str(obj.abu_semantic_label)
                obj["abu:roughness"] = float(obj.abu_roughness)
        bpy.ops.wm.usd_export(
            filepath=self.filepath,
            export_custom_properties=True,
            selected_objects_only=False,
        )
        self.report({"INFO"}, f"Exported USD to {self.filepath}")
        return {"FINISHED"}


class ABUXR_PT_SidebarPanel(bpy.types.Panel):
    bl_label = "Abu XR Live USD"
    bl_idname = "ABUXR_PT_sidebar"
    bl_space_type = "VIEW_3D"
    bl_region_type = "UI"
    bl_category = "Abu XR"

    def draw(self, context):
        layout = self.layout
        sc = context.scene

        box = layout.box()
        box.label(text="Abu XR Studio Connection", icon="LINKED")
        box.prop(sc, "abuxr_host")
        box.prop(sc, "abuxr_port")
        box.prop(sc, "abuxr_auto_sync", text="Live Auto-Sync (60ms)")
        box.operator("abuxr.push_scene", icon="EXPORT")
        box.operator("abuxr.export_usda", icon="FILE_3D")

        obj = context.active_object
        if obj is not None:
            obox = layout.box()
            obox.label(text=f"Object: {obj.name}", icon="OBJECT_DATA")
            obox.prop(obj, "abu_layer")
            obox.prop(obj, "abu_semantic_id")
            obox.prop(obj, "abu_semantic_label")
            obox.prop(obj, "abu_roughness")


CLASSES = (
    ABUXR_OT_PushScene,
    ABUXR_OT_ExportUsd,
    ABUXR_PT_SidebarPanel,
)


def register():
    for cls in CLASSES:
        bpy.utils.register_class(cls)

    bpy.types.Scene.abuxr_host = bpy.props.StringProperty(name="Host", default="127.0.0.1")
    bpy.types.Scene.abuxr_port = bpy.props.IntProperty(name="Port", default=8090, min=1024, max=65535)
    bpy.types.Scene.abuxr_auto_sync = bpy.props.BoolProperty(name="Auto Sync", default=False)

    bpy.types.Object.abu_layer = bpy.props.EnumProperty(
        name="Layer",
        items=[
            ("BG", "Background (BG)", "AI-generated background geometry"),
            ("FG", "Foreground (FG)", "AI-generated foreground occlusion geometry"),
            ("SHADOW_CATCHER", "Shadow Catcher", "Receives actor cast shadows"),
            ("REFLECTOR", "Reflector", "Receives actor glossy/wet reflections"),
            ("OCCLUDER", "Occluder", "Virtual gobo casting shadow onto actor"),
        ],
        default="BG",
    )
    bpy.types.Object.abu_semantic_id = bpy.props.IntProperty(name="Semantic ID", default=1, min=1, max=65000)
    bpy.types.Object.abu_semantic_label = bpy.props.StringProperty(name="AI Prompt Tag", default="")
    bpy.types.Object.abu_roughness = bpy.props.FloatProperty(name="Roughness", default=0.5, min=0.0, max=1.0)

    if _on_depsgraph_update not in bpy.app.handlers.depsgraph_update_post:
        bpy.app.handlers.depsgraph_update_post.append(_on_depsgraph_update)


def unregister():
    if _on_depsgraph_update in bpy.app.handlers.depsgraph_update_post:
        bpy.app.handlers.depsgraph_update_post.remove(_on_depsgraph_update)

    for prop in ("abu_layer", "abu_semantic_id", "abu_semantic_label", "abu_roughness"):
        if hasattr(bpy.types.Object, prop):
            delattr(bpy.types.Object, prop)
    for prop in ("abuxr_host", "abuxr_port", "abuxr_auto_sync"):
        if hasattr(bpy.types.Scene, prop):
            delattr(bpy.types.Scene, prop)

    for cls in reversed(CLASSES):
        bpy.utils.unregister_class(cls)


if __name__ == "__main__":
    register()
