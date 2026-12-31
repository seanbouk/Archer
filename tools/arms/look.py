"""Stills or the film of art/arms.blend, through his eyes, or from outside.

    blender -b art/arms.blend -P tools/arms/look.py -- OUT (1,20,40 | film | 204-240) [bright] [side | far | front] [small] [part k/n]

side: the arms close to. far, front: all of him, on a floor of metre squares.
"""
import bpy, math, sys
from mathutils import Vector
a = sys.argv[sys.argv.index("--") + 1:]
s = bpy.context.scene; ob = bpy.data.objects
if "bright" in a: s.world.node_tree.nodes["Background"].inputs[0].default_value = (.35, .37, .42, 1)
outside = [v for v in ("side", "far", "front") if v in a]
ob["body"].hide_render = ob["quiver"].hide_render = not outside
if outside:
    c = ob.new("outside", bpy.data.cameras.new("outside")); s.collection.objects.link(c); s.camera = c; ob["cave"].hide_render = True
    at, to = dict(side=((1.75, -.45, .25), (0, .2, -.2)), far=((4.6, .2, -.35), (0, 1.0, -.72)), front=((3.0, 4.2, .2), (0, 1.0, -.75)))[outside[0]]
    c.location = at; c.rotation_euler = (Vector(to) - Vector(at)).to_track_quat("-Z", "Y").to_euler(); c.data.clip_start = .3
    c.data.angle = math.radians(40)
    if "side" not in a:
        n = 12; me = bpy.data.meshes.new("floor"); q = [(x, y) for x in range(-n, n) for y in range(-n, n)]
        me.from_pydata([(x + i, y + j, -1.5) for x, y in q for i, j in ((0, 0), (1, 0), (1, 1), (0, 1))], [], [tuple(range(k * 4, k * 4 + 4)) for k in range(len(q))])
        for i, v in enumerate((.30, .36)):
            m = bpy.data.materials.new(f"floor{i}"); m.use_nodes = True; b = m.node_tree.nodes["Principled BSDF"]; b.inputs["Base Color"].default_value = (v, v, v, 1); b.inputs["Roughness"].default_value = 1; me.materials.append(m)
        for p, (x, y) in zip(me.polygons, q): p.material_index = (x + y) & 1
        o = ob.new("floor", me); s.collection.objects.link(o)
        l = ob.new("sun", bpy.data.lights.new("sun", "SUN")); l.data.energy = 2.0; l.rotation_euler = (.5, .4, 0); s.collection.objects.link(l)
if "small" in a: s.render.resolution_percentage = 50
s.render.image_settings.file_format = "PNG"
fr = range(s.frame_start, s.frame_end + 1) if a[1] == "film" else range(*(int(x) + i for i, x in enumerate(a[1].split("-")))) if "-" in a[1] else [int(x) for x in a[1].split(",")]
if "part" in a: k, n = a[a.index("part") + 1].split("/"); fr = list(fr)[int(k)::int(n)]
for f in fr:
    s.frame_set(f); s.render.filepath = f"{a[0]}/{f:04d}.png"; bpy.ops.render.render(write_still=True)
