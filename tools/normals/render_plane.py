"""Step 2: a real subdivided plane, displaced, seen from a set of angles.
blender -b -P render_plane.py -- <dir with height.npy, albedo.png> <part> <parts> [max views]
The camera orbits; the light is fixed to it, like the arrow. Texture frame: x right, y up, z out of the wall.
Direction 0 = you stand to the right of it, 90 = above it. Writes views/<tilt>_<dir>_{colour,eye,held}.npy (linear light)."""
import bpy, json, math, os, sys
import numpy as np
from mathutils import Matrix, Vector
a = sys.argv[sys.argv.index("--") + 1:]; d, part, parts = a[0], int(a[1]), int(a[2]); limit = int(a[3]) if len(a) > 3 else 999
TILTS, AROUND, DIST, RES = (0, 15, 30, 45, 60, 75), 8, 3.0, 640
HELD = Vector((0.35, -0.25, -0.5))            # the arrow, from the eye: right, down, forward (metres; the wall tile is 1 m)
h = np.load(os.path.join(d, "height.npy")); N = h.shape[0]
bpy.ops.wm.read_factory_settings(use_empty=True); sc = bpy.context.scene
i = np.arange(N + 1); X, Y = np.meshgrid(i / N - .5, .5 - i / N); Z = h[np.ix_(i % N, i % N)]
co = np.stack([X, Y, Z], -1).reshape(-1, 3).astype(np.float32); v = np.arange((N + 1) ** 2).reshape(N + 1, N + 1)
quads = np.stack([v[1:, :-1], v[1:, 1:], v[:-1, 1:], v[:-1, :-1]], -1).reshape(-1, 4)
me = bpy.data.meshes.new("rock"); me.vertices.add(len(co)); me.vertices.foreach_set("co", co.ravel())
me.loops.add(quads.size); me.loops.foreach_set("vertex_index", quads.ravel().astype(np.int32))
me.polygons.add(len(quads)); me.polygons.foreach_set("loop_start", np.arange(0, quads.size, 4, dtype=np.int32))
uv = me.uv_layers.new(name="uv"); uv.data.foreach_set("uv", (co[quads.ravel(), :2] + .5).ravel())
me.update(calc_edges=True); me.shade_smooth()
for x in (-1, 0, 1):                          # neighbours, so the edges are hidden and shadowed as they would be in a wall
    for y in (-1, 0, 1):
        o = bpy.data.objects.new(f"tile{x}{y}", me); o.location = (x, y, 0); sc.collection.objects.link(o)
def material(name):
    m = bpy.data.materials.new(name); m.use_nodes = True; t = m.node_tree; t.nodes.clear()
    return m, t, t.nodes.new("ShaderNodeOutputMaterial")
clay, t, out = material("clay"); b = t.nodes.new("ShaderNodeBsdfDiffuse"); b.inputs[0].default_value = (1, 1, 1, 1); t.links.new(b.outputs[0], out.inputs[0])
colour, t, out = material("colour"); e = t.nodes.new("ShaderNodeEmission"); im = t.nodes.new("ShaderNodeTexImage"); im.image = bpy.data.images.load(os.path.abspath(os.path.join(d, "albedo.png")))
t.links.new(im.outputs[0], e.inputs[0]); t.links.new(e.outputs[0], out.inputs[0]); me.materials.append(clay)
cam = bpy.data.objects.new("cam", bpy.data.cameras.new("cam")); sc.collection.objects.link(cam); sc.camera = cam
cam.data.angle = 2 * math.atan(.80 / DIST)
sun = bpy.data.objects.new("arrow", bpy.data.lights.new("arrow", "SUN")); sun.data.energy = math.pi; sun.data.angle = .02; sc.collection.objects.link(sun)
sc.render.engine = "CYCLES"; c = sc.cycles; c.samples = 8; c.max_bounces = 0; c.use_denoising = False; c.use_adaptive_sampling = False
try:
    pr = bpy.context.preferences.addons["cycles"].preferences
    for kind in ("OPTIX", "CUDA"):
        try: pr.compute_device_type = kind; pr.get_devices(); break
        except TypeError: pass
    for x in pr.devices: x.use = x.type != "CPU"
    if any(x.use for x in pr.devices): c.device = "GPU"
except Exception as ex: print("CPU:", ex)
sc.render.use_persistent_data = True; sc.render.resolution_x = sc.render.resolution_y = RES
sc.view_settings.view_transform = "Raw"; s = sc.render.image_settings; s.file_format = "OPEN_EXR"; s.color_depth = "16"; s.color_mode = "RGB"
views = [(t, k * 360 // AROUND) for t in TILTS for k in range(AROUND if t else 1)]
os.makedirs(os.path.join(d, "views"), exist_ok=True); tmp = os.path.abspath(os.path.join(d, "views", f"tmp{part}.exr"))
def pose(t, k):
    t, k = math.radians(t), math.radians(k); z = Vector((math.sin(t) * math.cos(k), math.sin(t) * math.sin(k), math.cos(t)))
    x = Vector((0, 1, 0)).cross(z).normalized(); y = z.cross(x)
    m = Matrix((x, y, z)).transposed().to_4x4(); m.translation = z * DIST; return m
def shoot(path):
    sc.render.filepath = tmp; bpy.ops.render.render(write_still=True)
    g = bpy.data.images.load(tmp); g.colorspace_settings.name = "Non-Color"; p = np.empty(RES * RES * 4, np.float32); g.pixels.foreach_get(p); bpy.data.images.remove(g)
    np.save(path, p.reshape(RES, RES, 4)[::-1, :, :3].astype(np.float16))
for t, k in views[part::parts][:limit]:
    m = pose(t, k); cam.matrix_world = m; f = os.path.join(d, "views", f"{t}_{k}_")
    flat = lambda l: max(0.0, l.normalized().z)
    eye, held = m.translation.copy(), m @ HELD
    corners = [[(q := m.inverted() @ Vector((x, y, 0))) and (q.x / -q.z / .80 * DIST * .5 + .5) * RES, (.5 - q.y / -q.z / .80 * DIST * .5) * RES] for x, y in ((-.5, .5), (.5, .5), (.5, -.5), (-.5, -.5))]
    json.dump(dict(tilt=t, dir=k, corners=corners, flat=dict(eye=flat(eye), held=flat(held))), open(f + "view.json", "w"))
    me.materials[0] = colour; c.samples = 8; shoot(f + "colour.npy"); me.materials[0] = clay
    for name, l in (("eye", eye), ("held", held)):
        sun.matrix_world = l.to_track_quat("Z", "Y").to_matrix().to_4x4(); shoot(f + name + ".npy")
if os.path.exists(tmp): os.remove(tmp)
if part == 0 and limit > 99:
    cam.matrix_world = pose(45, 0); bpy.ops.file.pack_all(); bpy.ops.wm.save_as_mainfile(filepath=os.path.abspath(os.path.join(d, "plane.blend")))
print("device", c.device)
