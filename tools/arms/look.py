"""Stills or the film of art/arms.blend. blender -b art/arms.blend -P tools/arms/look.py -- OUT [frames as 1,20,40 | film] [bright]"""
import bpy, sys
a = sys.argv[sys.argv.index("--") + 1:]
s = bpy.context.scene
if "bright" in a: s.world.node_tree.nodes["Background"].inputs[0].default_value = (.35, .37, .42, 1)
if "side" in a:
    c = bpy.data.objects.new("side", bpy.data.cameras.new("side")); s.collection.objects.link(c); s.camera = c
    c.location = (1.5, -.35, .35); c.rotation_euler = (1.35, 0, 1.22); c.data.clip_start = .3; bpy.data.objects["cave"].hide_render = True
if "small" in a: s.render.resolution_percentage = 50
s.render.image_settings.file_format = "PNG"
fr = range(s.frame_start, s.frame_end + 1) if a[1] == "film" else [int(x) for x in a[1].split(",")]
if "part" in a: k, n = a[a.index("part") + 1].split("/"); fr = list(fr)[int(k)::int(n)]
for f in fr:
    s.frame_set(f); s.render.filepath = f"{a[0]}/{f:04d}.png"; bpy.ops.render.render(write_still=True)
