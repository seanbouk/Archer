"""Builds art/arms.blend from nothing: both arms, the bow and the arrow, rigged, with a first pass at every animation
on one timeline, in a piece of the real cave with the arrow as the only light.

    "C:/Program Files/Blender Foundation/Blender 5.2/blender.exe" -b -P tools/arms/build_arms.py [-- --force]

Once the .blend has been worked on by hand it's the source, not this: it won't write over one without --force.
The eye is at the middle of everything: x right, y forward, z up, metres. 30 frames a second.
"""
import math, os, random, sys
import bpy
from mathutils import Euler, Matrix, Quaternion, Vector

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", ".."))
OUT = os.path.join(ROOT, "art", "arms.blend")
if os.path.exists(OUT) and "--force" not in sys.argv: raise SystemExit("art/arms.blend exists: --force to write over it")
V = Vector
rad = math.radians

bpy.ops.wm.read_factory_settings(use_empty=True)
scene = bpy.context.scene
scene.render.fps = 30

# ---------------------------------------------------------------- sizes
SHOULDER, ELBOW, WRIST, KNUCKLE, FINGER, TIP = 0.0, 0.29, 0.55, 0.635, 0.675, 0.71     # along the straight arm, y
AX, AY, AZ = 0.19, -0.06, -0.21         # the shoulder; the arm lies straight ahead of it in the rest pose
FLOOR, ANKLE, KNEE, HIP = -1.50, -1.42, -1.03, -0.63   # the eye is 1.5 m up
BOW = V((0, 0.5, -0.21))        # the grip, in the rest pose
BRACE, HALF, REST = 0.15, 0.50, 0.03        # string to grip at rest; half the string; the arrow's height over the hand
NOCK = BOW + V((0, -BRACE, REST))
ARROW = 0.70
FULL = 0.33                     # how far the string is pulled at full draw
HOOK, HOOK_AT = 0.036, -0.012         # the string bends above the top finger and below the bottom one: half the gap, and its middle from the nock
GRIP_R = V((0.026, -0.080, -0.012))         # wrist from the nock: the string's in the crook of the fingers. He sees it lying across them; from outside the hand hides it
GRIP_L = V((-0.030, -0.088, -0.012))        # and from the bow's grip


def material(name, col, emit=0.0):
    m = bpy.data.materials.new(name)
    m.diffuse_color = (*col, 1)
    m.use_nodes = True
    b = m.node_tree.nodes["Principled BSDF"]
    b.inputs["Base Color"].default_value = (*col, 1); b.inputs["Roughness"].default_value = 0.95
    b.inputs["Specular IOR Level"].default_value = 0.0
    if emit: b.inputs["Emission Color"].default_value = (*col, 1); b.inputs["Emission Strength"].default_value = emit
    return m


MATS = {k: material(k, *v) for k, v in dict(
    skin=((0.62, 0.36, 0.22),), sleeve=((0.30, 0.27, 0.22),), leather=((0.17, 0.08, 0.04),), wood=((0.36, 0.19, 0.08),), string=((0.70, 0.62, 0.46),),
    iron=((0.20, 0.20, 0.22),), rag=((0.10, 0.07, 0.05),), feather=((0.65, 0.60, 0.52),), flame=((1.0, 0.42, 0.08), 9.0), core=((1.0, 0.85, 0.45), 14.0)).items()}


# ---------------------------------------------------------------- meshes: lofted rings, quads, a weight a ring
class Mesh:
    def __init__(self, name): self.name, self.v, self.f, self.m, self.w = name, [], [], [], []

    def ring(self, c, u, v, n, w, turn=0.5):
        """n points round c, on the ellipse with half-axes u and v; w: {bone: weight}"""
        i = len(self.v)
        for k in range(n):
            a = 2 * math.pi * (k + turn) / n
            self.v.append(V(c) + V(u) * math.cos(a) + V(v) * math.sin(a)); self.w.append(w)
        return list(range(i, i + n))

    def loft(self, rings, mat, caps=(False, False)):
        mat = [mat] * (len(rings) - 1) if isinstance(mat, str) else mat
        for a, b, m in zip(rings, rings[1:], mat):
            for k in range(len(a)):
                j = (k + 1) % len(a)
                self.f.append((a[k], a[j], b[j], b[k])); self.m.append(m)
        for on, r, m in ((caps[0], rings[0][::-1], mat[0]), (caps[1], rings[-1], mat[-1])):
            if on:
                for k in range(1, len(r) - 2, 2): self.f.append((r[0], r[k], r[k + 1], r[k + 2])); self.m.append(m)

    def make(self, rig):
        me = bpy.data.meshes.new(self.name)
        me.from_pydata(self.v, [], self.f)
        names = sorted(set(self.m))
        for n in names: me.materials.append(MATS[n])
        for p, m in zip(me.polygons, self.m): p.material_index = names.index(m); p.use_smooth = True
        ob = bpy.data.objects.new(self.name, me); scene.collection.objects.link(ob)
        for i, w in enumerate(self.w):
            for b, x in w.items():
                g = ob.vertex_groups.get(b) or ob.vertex_groups.new(name=b)
                g.add([i], x, "REPLACE")
        import bmesh
        bm = bmesh.new(); bm.from_mesh(me); bmesh.ops.recalc_face_normals(bm, faces=bm.faces); bm.to_mesh(me); bm.free()
        ob.parent = rig; ob.modifiers.new("rig", "ARMATURE").object = rig
        print(f"{self.name}: {len(me.vertices)} vertices, {len(me.polygons)} quads")
        return ob


def arm_mesh(s):
    """s = 1 the right arm, -1 the left. Palm inwards, thumb up."""
    S = ".R" if s > 0 else ".L"
    m = Mesh("arm" + S)
    at = lambda y, x=0, z=0: V((s * (AX + x), AY + y, AZ + z))
    X, Z = V((s, 0, 0)), V((0, 0, 1))
    b = lambda **k: {n + S: w for n, w in k.items()}
    R = lambda y, rx, rz, w, n=6, x=0, z=0: m.ring(at(y, x, z), X * rx, Z * rz, n, w)
    # sleeve, rolled at the forearm; then skin, or the bracer on the bow arm
    m.loft([R(-0.05, .062, .066, b(upper_arm=1)), R(0.20, .055, .058, b(upper_arm=1)), R(ELBOW, .052, .056, b(upper_arm=.5, forearm=.5)), R(ELBOW + .07, .052, .053, b(forearm=1)), R(ELBOW + .085, .044, .045, b(forearm=1))], "sleeve")
    low = [R(ELBOW + .075, .040, .043, b(forearm=1)), R(ELBOW + .16, .034, .036, b(forearm=1)), R(WRIST - .015, .023, .029, b(forearm=.7, hand=.3))]
    m.loft(low, "leather" if s < 0 else "skin")
    # the hand: wrist, heel, knuckles; two joints of fingers as one; the thumb
    palm = [low[-1], R(WRIST + .03, .021, .040, b(hand=1)), R(KNUCKLE, .018, .043, b(hand=.6, fingers1=.4))]
    f1, f2 = R(FINGER, .014, .040, b(fingers1=.5, fingers2=.5)), R(TIP, .010, .033, b(fingers2=1))
    m.loft(palm + [f1, f2], "skin", (False, True))
    t = lambda y, x, z, r, w: m.ring(at(y, x, z), X * r, V((0, -.45, .9)) * r, 4, w)
    m.loft([t(WRIST + .022, -.006, .026, .019, b(hand=1)), t(WRIST + .050, -.012, .048, .014, b(thumb1=.6, thumb2=.4)), t(WRIST + .083, -.014, .058, .010, b(thumb2=1))], "skin", (False, True))
    return m


def bow_mesh():
    m = Mesh("bow")
    X = V((1, 0, 0))
    def R(z, y, rx, ry, w): return m.ring(BOW + V((0, y, z)), X * rx, V((0, ry, 0)), 4, w)
    # a short flatbow: the grip wrapped, a flint let into its side for striking arrows on
    m.loft([R(-.065, 0, .017, .020, {"bow": 1}), R(.0, .004, .016, .020, {"bow": 1}), R(.065, 0, .017, .020, {"bow": 1})], "leather")
    for s, n in ((1, "up"), (-1, "low")):
        m.loft([R(s * .06, 0, .020, .013, {"bow": 1}), R(s * .17, -.004, .024, .010, {f"limb_{n}1": 1}), R(s * .32, -.045, .019, .008, {f"limb_{n}1": .5, f"limb_{n}2": .5}), R(s * (HALF + .015), -BRACE - .004, .009, .007, {f"limb_{n}2": 1})], "wood", (False, True))
        c = lambda z, w: m.ring(BOW + V((0, -BRACE, z)), X * .0022, V((0, .0022, 0)), 4, w)
        m.loft([c(s * HALF, {f"string_{n}": 1}), c(REST + HOOK_AT + s * HOOK, {"draw": 1})], "string")
    m.loft([c(REST + HOOK_AT + HOOK, {"draw": 1}), c(REST + HOOK_AT - HOOK, {"draw": 1})], "string")       # and the stretch the fingers hold
    f = m.ring(BOW + V((.018, 0, .075)), V((.006, 0, 0)), V((0, .012, 0)), 4, {"bow": 1}); g = m.ring(BOW + V((.018, 0, .115)), V((.006, 0, 0)), V((0, .010, 0)), 4, {"bow": 1})
    m.loft([f, g], "iron", (True, True))
    return m


def arrow_mesh():
    m = Mesh("arrow")
    w = {"arrow": 1}
    R = lambda y, r: m.ring(NOCK + V((0, y, 0)), V((r, 0, 0)), V((0, 0, r)), 4, w)
    m.loft([R(0, .0045), R(ARROW - .08, .0045)], "wood", (True, False))
    m.loft([R(ARROW - .09, .008), R(ARROW - .065, .015), R(ARROW - .025, .014), R(ARROW - .01, .006)], "rag", (True, True))
    m.loft([R(ARROW - .012, .006), R(ARROW + .025, .001)], "iron")
    for a in (90, 210, 330):                                    # the fletching
        d = V((math.cos(rad(a)), 0, math.sin(rad(a))))
        i = len(m.v)
        for y, r in ((.022, .004), (.100, .004), (.085, .014), (.030, .019)): m.v.append(NOCK + V((0, y, 0)) + d * r); m.w.append(w)
        m.f.append((i, i + 1, i + 2, i + 3)); m.m.append("feather")
    return m


def body_mesh():
    """everyone else but the arms: only for seeing what he's up to from outside. The game never draws it."""
    m = Mesh("body")
    def R(x, y, z, rx, ry, w, n=8): return m.ring(V((x, y, z)), V((rx, 0, 0)), V((0, ry, 0)), n, w)
    m.loft([R(0, -.08, -.70, .10, .08, {"hips": 1}), R(0, -.08, -.62, .165, .11, {"hips": 1}), R(0, -.08, -.52, .145, .10, {"hips": .5, "spine": .5}),
            R(0, -.07, -.40, .165, .11, {"spine": .5, "chest": .5}), R(0, -.07, -.27, .185, .115, {"chest": 1}), R(0, -.07, -.175, .145, .085, {"chest": 1}), R(0, -.07, -.15, .055, .05, {"chest": 1})], "sleeve", (True, False))
    m.loft([R(0, -.07, -.17, .05, .05, {"chest": .5, "head": .5}), R(0, -.06, -.09, .052, .055, {"head": 1}), R(0, -.075, -.055, .068, .088, {"head": 1}), R(0, -.09, .03, .078, .098, {"head": 1}), R(0, -.10, .09, .066, .082, {"head": 1}), R(0, -.10, .125, .03, .04, {"head": 1})], "skin", (False, True))
    m.loft([R(0, -.125, -.05, .070, .062, {"head": 1}), R(0, -.115, .04, .086, .092, {"head": 1}), R(0, -.105, .10, .074, .088, {"head": 1}), R(0, -.105, .137, .034, .04, {"head": 1})], "leather", (True, True))     # hair
    for s, S in ((1, ".R"), (-1, ".L")):
        x = s * .09
        b = lambda **k: {n + S: w for n, w in k.items()}
        m.loft([R(x, -.08, HIP + .03, .082, .092, {"hips": .6, "thigh" + S: .4}, 6), R(x, -.08, HIP - .12, .080, .088, b(thigh=1), 6), R(x, -.08, KNEE, .056, .060, b(thigh=.5, shin=.5), 6)], "rag")
        m.loft([R(x, -.08, KNEE, .056, .060, b(thigh=.5, shin=.5), 6), R(x, -.09, KNEE - .13, .054, .062, b(shin=1), 6), R(x, -.09, ANKLE + .03, .040, .046, b(shin=1), 6), R(x, -.08, ANKLE - .01, .042, .055, b(shin=.3, foot=.7), 6)], "leather")
        c = lambda y, z, rx, rz: m.ring(V((x, y, z)), V((rx, 0, 0)), V((0, 0, rz)), 4, b(foot=1))
        m.loft([c(-.15, FLOOR + .040, .045, .056), c(-.04, FLOOR + .048, .056, .068), c(.06, FLOOR + .030, .060, .042), c(.12, FLOOR + .022, .045, .031)], "leather", (True, True))
        a = lambda y, r: m.ring(V((s * (AX - .03 + y), AY, AZ + .012)), V((0, r, 0)), V((0, 0, r * 1.05)), 6, {"shoulder" + S: 1})
        m.loft([a(-.05, .075), a(.03, .070), a(.075, .045)], "sleeve", (True, True))
    b = [R(0, -.08, z, .163, .118, {"hips": .7, "spine": .3}) for z in (-.575, -.535)]
    m.loft(b, "rag")                                           # the belt
    return m


MOUTH, BUTT = V((.225, .07, -.545)), V((.235, -.39, -.825))        # the quiver's two ends: on the belt at his right hip, open end forward
QUP = (MOUTH - BUTT).normalized()
SPARE = MOUTH + QUP * .15 + V((-.008, 0, .012))                # the nock of the arrow he'll take


def quiver_mesh():
    m = Mesh("quiver"); w = {"quiver": 1}
    X = V((1, 0, 0)); Y = QUP.cross(X).normalized()
    R = lambda k, r: m.ring(BUTT.lerp(MOUTH, k), X * r, Y * r, 8, w)
    m.loft([R(0, .043), R(.05, .046), R(.93, .046), R(.94, .050), R(1, .050), R(1, .040), R(.9, .038)], ["leather", "leather", "rag", "rag", "rag", "rag"], (True, True))
    for x, y, d in ((-.018, .012, .0), (.016, .016, -.02), (.0, -.018, -.01), (.022, -.006, .012)):     # a few arrows, feathers out
        a = MOUTH + X * x + Y * y; r4 = lambda k, r: m.ring(a + QUP * k, X * r, Y * r, 4, w)
        m.loft([r4(-.05, .0045), r4(.15 + d, .0045)], "wood", (False, True))
        for t in (90, 210, 330):
            e = X * math.cos(rad(t)) + Y * math.sin(rad(t)); i = len(m.v)
            for k, q in ((.128, .004), (.05, .004), (.065, .014), (.12, .019)): m.v.append(a + QUP * (k + d) + e * q); m.w.append(w)
            m.f.append((i, i + 1, i + 2, i + 3)); m.m.append("feather")
    return m


# ---------------------------------------------------------------- the rig
arm = bpy.data.armatures.new("rig"); rig = bpy.data.objects.new("rig", arm); scene.collection.objects.link(rig)
bpy.context.view_layer.objects.active = rig
bpy.ops.object.mode_set(mode="EDIT")
UP = V((0, 0, 1))


def bone(name, head, tail, parent=None, up=UP, deform=True):
    e = arm.edit_bones.new(name)
    e.head, e.tail = head, tail
    e.align_roll(up)
    e.use_deform = deform
    if parent: e.parent = arm.edit_bones[parent]
    return e


F = V((0, 1, 0))
bone("root", (0, -.1, -.5), (0, .0, -.5), deform=False)
# hips - spine - neck, and on the neck the head and (so it can turn without taking your eyes with it) the chest
bone("hips", (0, -.08, HIP), (0, -.08, -.54), "root", F)
bone("quiver", MOUTH.lerp(BUTT, .25), MOUTH.lerp(BUTT, .25) + F * .06, "hips")
bone("spine", (0, -.08, -.54), (0, -.07, -.40), "hips", F)
bone("torso", (0, -.07, -.40), (0, -.07, -.20), "spine", F, deform=False)
bone("chest", (0, -.07, -.40), (0, -.07, -.20), "torso", F)
bone("head", (0, -.07, -.13), (0, -.07, .10), "torso", F)
bone("view", (0, 0, 0), (0, .1, 0), "head", deform=False)       # where you look from; what you hold hangs off this
for s, S in ((1, ".R"), (-1, ".L")):
    x = s * .09
    bone("thigh" + S, (x, -.08, HIP), (x, -.075, KNEE), "hips", F); bone("shin" + S, (x, -.075, KNEE), (x, -.08, ANKLE), "thigh" + S, F)
    bone("foot" + S, (x, -.08, ANKLE), (x, .08, FLOOR + .02), "shin" + S)
    bone("shoulder" + S, (s * .03, AY, AZ + .02), (s * AX, AY, AZ), "chest")
for s, S in ((1, ".R"), (-1, ".L")):
    p = lambda y, x=0, z=0: V((s * (AX + x), AY + y, AZ + z))
    bone("upper_arm" + S, p(SHOULDER), p(ELBOW, z=-.012), "shoulder" + S)
    bone("forearm" + S, p(ELBOW, z=-.012), p(WRIST), "upper_arm" + S)
    bone("hand" + S, p(WRIST), p(KNUCKLE), "forearm" + S)
    bone("fingers1" + S, p(KNUCKLE), p(FINGER), "hand" + S)
    bone("fingers2" + S, p(FINGER), p(TIP), "fingers1" + S)
    bone("thumb1" + S, p(WRIST + .022, -.006, .026), p(WRIST + .050, -.012, .048), "hand" + S, V((s, 0, 0)))
    bone("thumb2" + S, p(WRIST + .050, -.012, .048), p(WRIST + .083, -.014, .058), "thumb1" + S, V((s, 0, 0)))
    e = V((.95, -.25, -.55)) if s > 0 else V((-.60, .10, -.70))         # what each elbow points at
    bone("elbow" + S, e, e + F * .06, "view", deform=False)
bone("bow", BOW, BOW + F * .12, "view")
bone("draw", NOCK, NOCK + F * .05, "bow")
for s, n in ((1, "up"), (-1, "low")): bone(f"hook_{n}", NOCK + V((0, 0, HOOK_AT + s * HOOK)), NOCK + V((0, .02, HOOK_AT + s * HOOK)), "draw", deform=False)
for s, n in ((1, "up"), (-1, "low")):
    a, b, c = BOW + V((0, 0, s * .06)), BOW + V((0, -.045, s * .32)), BOW + V((0, -BRACE, s * HALF))
    bone(f"limb_{n}1", a, b, "bow", V((0, -1, 0))); bone(f"limb_{n}2", b, c, f"limb_{n}1", V((0, -1, 0)))
    bone(f"string_{n}", c, NOCK + V((0, 0, HOOK_AT + s * HOOK)), f"limb_{n}2", F)
bone("hand_ik.L", BOW + GRIP_L, BOW + GRIP_L + F * .06, "bow", deform=False)
bone("grip.R", NOCK + GRIP_R, NOCK + GRIP_R + F * .03, "draw", deform=False)
bone("hand_ik.R", NOCK + GRIP_R, NOCK + GRIP_R + F * .06, "view", deform=False)
bone("arrow_on_string", NOCK, NOCK + F * .04, "draw", deform=False)
W = V((AX, AY + WRIST, AZ))
bone("arrow_in_hand", W - GRIP_R, W - GRIP_R + F * .04, "hand.R", deform=False)
bone("arrow", NOCK, NOCK + F * .2, "root")
bpy.ops.object.mode_set(mode="POSE")
P = rig.pose.bones
for b in P: b.rotation_mode = "XYZ"
P["hips"].rotation_mode = "QUATERNION"
for S, pole in ((".L", rad(-90)), (".R", rad(-90))):
    c = P["forearm" + S].constraints.new("IK"); c.target = rig; c.subtarget = "hand_ik" + S; c.chain_count = 2
    c.pole_target = rig; c.pole_subtarget = "elbow" + S; c.pole_angle = pole
    c = P["hand" + S].constraints.new("COPY_ROTATION"); c.target = rig; c.subtarget = "hand_ik" + S
c = P["hand_ik.R"].constraints.new("COPY_TRANSFORMS"); c.name = "on string"; c.target = rig; c.subtarget = "grip.R"
for n, t in (("on string", "arrow_on_string"), ("in hand", "arrow_in_hand")):
    c = P["arrow"].constraints.new("COPY_TRANSFORMS"); c.name = n; c.target = rig; c.subtarget = t
for n in ("up", "low"):
    c = P[f"string_{n}"].constraints.new("STRETCH_TO"); c.target = rig; c.subtarget = f"hook_{n}"; c.volume = "NO_VOLUME"; c.rest_length = arm.bones[f"string_{n}"].length


# the limbs bend just enough to keep the string its own length: found here, then a driver
def tip(t):
    """the limb's end when each half has turned by t"""
    a, b, c = V((0, .06)), V((-.045, .32)), V((-BRACE, HALF))
    r = Matrix.Rotation(t, 2)
    return a + r @ (b - a) + r @ r @ (c - b)


def bend(d):
    lo, hi = 0.0, 1.2
    for _ in range(40):
        t = (lo + hi) / 2
        if (tip(t) - V((-BRACE - d, HOOK))).length > HALF - HOOK: lo = t
        else: hi = t
    return lo


ds = [FULL * i / 8 for i in range(1, 9)]; ts = [bend(d) for d in ds]
s11, s12, s22 = sum(d * d for d in ds), sum(d ** 3 for d in ds), sum(d ** 4 for d in ds)
b1, b2 = sum(d * t for d, t in zip(ds, ts)), sum(d * d * t for d, t in zip(ds, ts))
k1, k2 = (b1 * s22 - b2 * s12) / (s11 * s22 - s12 ** 2), (b2 * s11 - b1 * s12) / (s11 * s22 - s12 ** 2)
bpy.context.view_layer.update()
for n in ("up", "low"):
    for i in (1, 2):
        b = P[f"limb_{n}{i}"]
        # which way round the bone's own x is decides the sign
        sgn = 1 if (b.bone.matrix_local.to_3x3() @ V((1, 0, 0))).x * (1 if n == "up" else -1) > 0 else -1
        d = b.driver_add("rotation_euler", 0).driver
        v = d.variables.new(); v.name = "y"; v.type = "SINGLE_PROP"; v.targets[0].id = rig; v.targets[0].data_path = 'pose.bones["draw"].location[1]'
        d.expression = f"{sgn}*({k1:.4f}*-y+{k2:.4f}*y*y)"

man = body_mesh().make(rig); quiver = quiver_mesh().make(rig)
obs = [arm_mesh(1).make(rig), arm_mesh(-1).make(rig), bow_mesh().make(rig), arrow_mesh().make(rig)]

# ---------------------------------------------------------------- the eye, the cave, the light
eye = bpy.data.objects.new("eye", None); scene.collection.objects.link(eye); eye.empty_display_size = .05
eye.parent = rig; eye.parent_type = "BONE"; eye.parent_bone = "view"; eye.location = (0, -.1, 0)
cam = bpy.data.cameras.new("eye camera"); cam.angle = rad(70); cam.clip_start = .02; cam.clip_end = 60
co = bpy.data.objects.new("eye camera", cam); scene.collection.objects.link(co); co.parent = eye; co.rotation_euler = (rad(90), 0, 0)
scene.camera = co
scene.render.resolution_x, scene.render.resolution_y = 640, 480

import json
cv = json.load(open(os.path.join(ROOT, "build", "arms-cave.json")))
me = bpy.data.meshes.new("cave"); me.from_pydata([V(p) for p in cv["v"]], [], cv["q"]); rock = material("rock", (0.36, 0.25, 0.16))
nt = rock.node_tree; tx = nt.nodes.new("ShaderNodeTexNoise"); tx.inputs["Scale"].default_value = 3.5; tx.inputs["Detail"].default_value = 6
cr = nt.nodes.new("ShaderNodeValToRGB"); cr.color_ramp.elements[0].color = (.10, .065, .04, 1); cr.color_ramp.elements[0].position = .35; cr.color_ramp.elements[1].color = (.50, .34, .20, 1); cr.color_ramp.elements[1].position = .68
co_ = nt.nodes.new("ShaderNodeTexCoord"); nt.links.new(co_.outputs["Object"], tx.inputs["Vector"]); nt.links.new(tx.outputs["Fac"] if "Fac" in tx.outputs else tx.outputs[0], cr.inputs[0]); nt.links.new(cr.outputs[0], nt.nodes["Principled BSDF"].inputs["Base Color"])
me.materials.append(rock); cave = bpy.data.objects.new("cave", me); scene.collection.objects.link(cave); cave.hide_select = True
world = bpy.data.worlds.new("dark"); scene.world = world; world.use_nodes = True; world.node_tree.nodes["Background"].inputs[0].default_value = (0, 0, 0, 1)

flame = bpy.data.objects.new("flame", None); scene.collection.objects.link(flame); flame.empty_display_size = .03
flame.parent = rig; flame.parent_type = "BONE"; flame.parent_bone = "arrow"; flame.location = (0, ARROW - .045 - .2, 0)
c = flame.constraints.new("LIMIT_ROTATION"); c.use_limit_x = c.use_limit_y = c.use_limit_z = True; c.owner_space = "WORLD"      # flames point up, whatever the arrow does
for n, r, h, mt in (("flame outer", .022, .105, "flame"), ("flame core", .012, .055, "core")):
    m = bpy.data.meshes.new(n)
    ring = lambda z, q: [(q * math.cos(a * math.pi / 2), q * math.sin(a * math.pi / 2), z) for a in range(4)]
    m.from_pydata([(0, 0, -.018)] + ring(.012, r) + ring(h * .5, r * .62) + [(0, 0, h)], [], [(0, 2, 1), (0, 3, 2), (0, 4, 3), (0, 1, 4), (1, 2, 6, 5), (2, 3, 7, 6), (3, 4, 8, 7), (4, 1, 5, 8), (5, 6, 9), (6, 7, 9), (7, 8, 9), (8, 5, 9)])
    m.materials.append(MATS[mt]); o = bpy.data.objects.new(n, m); scene.collection.objects.link(o); o.parent = flame; o.visible_shadow = False
li = bpy.data.lights.new("flame light", "POINT"); li.color = (1.0, .60, .28); li.shadow_soft_size = .03
lo = bpy.data.objects.new("flame light", li); scene.collection.objects.link(lo); lo.parent = flame; lo.location = (0, 0, .05)

# the bounce off the walls round you, faked, on the arms alone: it dies as the flame does, and as it flies away
fi = bpy.data.lights.new("bounce (fake)", "POINT"); fi.color = (1.0, .66, .38); fi.shadow_soft_size = .3; fi.use_shadow = False
fo = bpy.data.objects.new("bounce (fake)", fi); scene.collection.objects.link(fo); fo.parent = eye; fo.location = (.25, -.25, .55)
col = bpy.data.collections.new("lit by the bounce"); scene.collection.children.link(col)
for o in obs: col.objects.link(o)
fo.light_linking.receiver_collection = col

# ---------------------------------------------------------------- the animation, one timeline
def key(name, f, loc=None, rot=None):
    b = P[name]
    if loc is not None: b.location = loc; b.keyframe_insert("location", frame=f)
    if rot is not None: b.rotation_euler = [rad(a) for a in rot]; b.keyframe_insert("rotation_euler", frame=f)


def bow_at(f, at, pitch, cant, yaw, pull=None):
    """the bow's grip, in front of the eye; cant leans its top to the right"""
    q = (Matrix.Rotation(rad(yaw), 3, "Z") @ Matrix.Rotation(rad(pitch), 3, "X") @ Matrix.Rotation(rad(cant), 3, "Y")).to_euler("XYZ")
    b = P["bow"]; b.location = V(at) - BOW; b.rotation_euler = q
    b.keyframe_insert("location", frame=f); b.keyframe_insert("rotation_euler", frame=f)
    if pull is not None: key("draw", f, (0, -pull, 0))


def right_at(f, at, pitch, cant, yaw):
    q = (Matrix.Rotation(rad(yaw), 3, "Z") @ Matrix.Rotation(rad(pitch), 3, "X") @ Matrix.Rotation(rad(cant), 3, "Y")).to_euler("XYZ")
    b = P["hand_ik.R"]; b.location = V(at) - (NOCK + GRIP_R); b.rotation_euler = q
    b.keyframe_insert("location", frame=f); b.keyframe_insert("rotation_euler", frame=f)


def hold(bone_name, con, f, v):
    c = P[bone_name].constraints[con]; c.influence = v; c.keyframe_insert("influence", frame=f)


def fingers(S, f, a, b, t1=0, t2=0):
    s = 1 if S == ".R" else -1
    key("fingers1" + S, f, rot=(0, 0, s * a)); key("fingers2" + S, f, rot=(0, 0, s * b))
    key("thumb1" + S, f, rot=(t1, 0, 0)); key("thumb2" + S, f, rot=(t2, 0, 0))


def turned(name, *r):
    """a bone's own rotation that comes to this one about the body's axes: r = (degrees, axis) in order"""
    q = Matrix.Identity(3)
    for a, ax in r: q = Matrix.Rotation(rad(a), 3, ax) @ q
    m = P[name].bone.matrix_local.to_3x3()
    return m.transposed() @ q @ m


def turn(f, name, *r):
    b = P[name]; e = turned(name, *r).to_euler("XYZ", b.rotation_euler); b.rotation_euler = e; b.keyframe_insert("rotation_euler", frame=f)


def chest(f, yaw, back=0.0):
    """the ribs turn, the head stays; `back` draws the right shoulder back and up, and pushes the left one out (0 to 1)"""
    turn(f, "chest", (yaw, "Z"))
    turn(f, "shoulder.R", (-10 * back, "Y"), (-26 * back, "Z"))
    turn(f, "shoulder.L", (-14 * back, "Z"))


def elbow_r(f, at): b = P["elbow.R"]; b.location = V(at) - V((.95, -.25, -.55)); b.keyframe_insert("location", frame=f)

IDLE = dict(at=(-.135, .58, -.185), pitch=7, cant=50, yaw=5)
AIM = dict(at=(.115, .70, -.110), pitch=2, cant=24, yaw=-4)
LOW, HIGH = V((.95, -.25, -.55)), V((.60, -.60, .45))        # the pulling elbow: hanging, and up and back in line with the arrow
mark = lambda n, f: scene.timeline_markers.new(n, frame=f)

# idle: breathing
mark("idle", 1)
for f, d in ((1, 0), (20, .005), (40, 0)): bow_at(f, V(IDLE["at"]) + V((0, 0, d)), IDLE["pitch"] - d * 200, IDLE["cant"], IDLE["yaw"], .015)
chest(1, -18); chest(40, -18); elbow_r(1, LOW); elbow_r(40, LOW)
for f in (1, 40):
    for S, a in ((".L", 8), (".R", -8)): turn(f, "thigh" + S, (a, "X")); turn(f, "shin" + S, (0, "X")); turn(f, "foot" + S, (-a, "X"))
fingers(".L", 1, 72, 78, -10, 0); fingers(".R", 1, 58, 82, -8, 0); fingers(".R", 40, 58, 82, -8, 0)
hold("hand_ik.R", "on string", 1, 1); hold("arrow", "on string", 1, 1); hold("arrow", "in hand", 1, 0)
# draw: one long pull, quick at first, then slower and slower and never quite stopping. How far back is how hard it'll go.
mark("draw", 40)
LONG = 70
eased = lambda u, k: (1 - math.exp(-k * u)) / (1 - math.exp(-k))
mix = lambda a, b, t: a + (b - a) * t
for i in (3, 6, 9, 12, 16, 20, 25, 30, 36, 42, 49, 56, 63):
    u = i / LONG
    pull, up = eased(u, 3.6), eased(u, 8)                       # the bow's up long before the string's back
    bow_at(40 + i, V(IDLE["at"]).lerp(V(AIM["at"]), up), mix(IDLE["pitch"], AIM["pitch"], up), mix(IDLE["cant"], AIM["cant"], up), mix(IDLE["yaw"], AIM["yaw"], up), mix(.015, FULL, pull))
    chest(40 + i, mix(-18, -70, pull), pull); elbow_r(40 + i, LOW.lerp(HIGH, pull))
bow_at(110, AIM["at"], AIM["pitch"], AIM["cant"], AIM["yaw"], FULL); chest(110, -70, 1); elbow_r(110, HIGH)
# loose: the fingers open, the string's home in a frame, the bow jumps forward and tips, the hand flies back past the ear
mark("loose", 110)
fingers(".R", 110, 58, 82, -8, 0); fingers(".R", 111, 18, 22, 6, 4)
key("draw", 111, (0, .025, 0)); key("draw", 112, (0, -.018, 0)); key("draw", 113, (0, .010, 0)); key("draw", 115, (0, -.004, 0)); key("draw", 118, (0, 0, 0))
bow_at(112, V(AIM["at"]) + V((.004, .035, -.004)), -2, 13, 1.5); bow_at(118, V(AIM["at"]) + V((-.01, .045, -.03)), -15, 20, 0); bow_at(132, (-.10, .57, -.18), -4, 38, 2)
hold("hand_ik.R", "on string", 110, 1); hold("hand_ik.R", "on string", 111, 0)
aimR = V(AIM["at"]) + V((.02, -BRACE - FULL - .080, .02))
right_at(110, aimR, 1.5, 14, 2.5); right_at(113, aimR + V((.055, -.075, .015)), 8, 22, -14); right_at(122, aimR + V((.13, -.08, -.05)), 20, 25, -20)
fingers(".R", 120, 30, 34, 4, 2)
# the arrow leaves on its own: 26 m/s, until it meets the wall
HIT = cv["hit"]
hold("arrow", "on string", 110, 1); hold("arrow", "on string", 111, 0)
b = P["arrow"]; a0 = V(AIM["at"]) + V((0, -BRACE - FULL, REST))
flight = max(4, round(HIT / (26 / 30)))
for i in range(flight + 1):
    f = 111 + i
    b.location = a0 + V((-.0, i * 26 / 30 * 1.0 + .3, -.0008 * i * i)) - NOCK; b.rotation_euler = (rad(1.5 - .15 * i), 0, rad(1.0))
    b.keyframe_insert("location", frame=f); b.keyframe_insert("rotation_euler", frame=f)
HITF = 111 + flight
# dark. A new arrow from the hip: fingers down onto a nock, elbow high; out along the quiver, and round underneath to
# point forwards. The arrow turns between his fingers on the way. Its head's struck on the flint; it's nocked as it catches
D = HITF + 14
mark("dark", HITF + 5); mark("new arrow", D)
OUT_E = V((1.0, -.25, .45))


def nock_at(f, nock, pitch, cant, yaw, arrow):
    """the hand with the nock in its fingers there; arrow: which way that points, up from straight ahead"""
    q = Matrix.Rotation(rad(yaw), 3, "Z") @ Matrix.Rotation(rad(pitch), 3, "X") @ Matrix.Rotation(rad(cant), 3, "Y")
    right_at(f, V(nock) + q @ GRIP_R, pitch, cant, yaw)
    key("arrow_in_hand", f, rot=(arrow - pitch, 0, 0))


INQ = -180 + math.degrees(math.asin(QUP.z))                     # an arrow in the quiver points back and down
nock_at(D, SPARE + V((.01, .05, .14)), -45, 0, 0, INQ); nock_at(D + 6, SPARE + V((0, .015, .035)), -78, 0, 0, INQ); nock_at(D + 8, SPARE, -80, 0, 0, INQ); nock_at(D + 10, SPARE, -80, 0, 0, INQ)
fingers(".R", D + 5, 15, 20, 6, 2); fingers(".R", D + 7, 15, 20, 6, 2); fingers(".R", D + 10, 58, 82, -8, 0)
hold("arrow", "in hand", D + 8, 0); hold("arrow", "in hand", D + 9, 1)
nock_at(D + 14, SPARE + QUP * .24 + V((.02, 0, .02)), -62, 0, 0, INQ + 4); nock_at(D + 18, V((.30, .30, -.10)), -40, 0, 0, -108)
elbow_r(D - 4, LOW); elbow_r(D + 6, OUT_E); elbow_r(D + 18, OUT_E)
STRIKE = D + 26
key("arrow_in_hand", STRIKE - 4, rot=(0, 0, 0)); elbow_r(STRIKE - 2, LOW)
key("arrow_in_hand", 1, rot=(0, 0, 0)); bow_at(D + 6, (-.10, .50, -.21), 6, 42, 3); bow_at(STRIKE - 3, (-.10, .57, -.19), 8, 40, 3); bow_at(STRIKE + 2, (-.105, .585, -.20), 6, 42, 3)
# the head just past the flint, then sharply forward along it
flint = V((-.045, .57, -.105))
def head_at(f, h, pitch, yaw, cant=25):
    """put the arrow's head at h, pointing (pitch, yaw), by moving the hand that holds it"""
    q = Matrix.Rotation(rad(yaw), 3, "Z") @ Matrix.Rotation(rad(pitch), 3, "X") @ Matrix.Rotation(rad(cant), 3, "Y")
    right_at(f, V(h) - q @ (V((0, ARROW, 0)) - GRIP_R), pitch, cant, yaw)
head_at(STRIKE - 4, flint + V((.02, -.05, .05)), 20, 34); head_at(STRIKE - 1, flint + V((.0, -.02, .0)), 17, 32); head_at(STRIKE + 2, flint + V((-.02, .16, -.02)), 13, 20)
mark("strike", STRIKE)
NOCKED = STRIKE + 13
right_at(NOCKED - 3, V((-.03, .20, -.24)), 11, 48, 4)
hold("hand_ik.R", "on string", NOCKED - 3, 0); hold("hand_ik.R", "on string", NOCKED, 1)
hold("arrow", "in hand", NOCKED, 1); hold("arrow", "in hand", NOCKED + 1, 0); hold("arrow", "on string", NOCKED, 0); hold("arrow", "on string", NOCKED + 1, 1)
bow_at(NOCKED, IDLE["at"], IDLE["pitch"], IDLE["cant"], IDLE["yaw"], 0); key("draw", NOCKED + 5, (0, -.015, 0))
chest(114, -74, 1.15); elbow_r(116, HIGH); chest(HITF + 6, -30, .2); elbow_r(HITF + 6, LOW); chest(D + 9, -12); chest(NOCKED, -18)
mark("nocked", NOCKED)
# the roll: a dive with the arms out, over on the shoulders, up into a crouch, and round as he stands. The body does
# it and the eye goes along for the ride. Worked out here for every frame, so that whatever's lowest is on the ground.
ROLL = NOCKED + 22; N = 33
mark("roll", ROLL)
END = ROLL + N + 25
#     frame: hips over, back curled, head (- is looking up), thigh L, R, knee L, R, foot, metres along, off the ground
KEYS = {0: (0, 0, 0, 8, -8, 0, 0, 0, 0, 0),
        4: (34, 26, -30, 85, 45, 85, 75, 25, .12, 0),
        8: (72, 6, -48, 5, -15, 12, 25, -40, .60, .27),
        11: (94, 22, -14, 8, -6, 18, 28, -45, 1.02, .05),
        13: (118, 48, 16, 45, 35, 50, 60, -35, 1.22, 0),
        16: (160, 80, 36, 100, 90, 100, 105, -25, 1.45, 0),
        20: (262, 68, 16, 118, 108, 128, 128, -10, 1.80, 0),
        24: (348, 40, -22, 118, 98, 125, 118, 8, 2.05, 0),
        27: (384, 26, -45, 100, 78, 108, 100, 28, 2.15, 0),
        33: (360, 0, 0, 8, -8, 0, 0, 0, 2.15, 0)}
#     what the hands do, as seen: the bow's grip, its yaw (90: the arrow lies across you, so it never points at the ground), the right hand
HANDS = {0: (*IDLE["at"], IDLE["pitch"], IDLE["cant"], IDLE["yaw"], .12, .30, -.22), 4: (-.14, .52, -.12, 4, 76, 70, .17, .46, -.14), 8: (-.12, .60, .02, 0, 84, 84, .15, .58, .02),
         11: (-.15, .48, .04, 0, 84, 86, .17, .44, .06), 13: (-.16, .34, .02, 0, 84, 86, .20, .27, .04), 16: (-.12, .36, -.12, 0, 84, 86, .20, .34, -.16), 22: (-.10, .38, -.20, 0, 80, 84, .20, .34, -.24), 27: (-.12, .44, -.20, 2, 70, 60, .16, .34, -.24),
         33: (*IDLE["at"], IDLE["pitch"], IDLE["cant"], IDLE["yaw"], .12, .30, -.22)}


def smooth(keys, t):
    """through every key without overshooting (monotone cubic)"""
    fs = sorted(keys); i = max(0, min(len(fs) - 2, sum(f <= t for f in fs) - 1))
    out = []
    for k in range(len(keys[0])):
        y = [keys[f][k] for f in fs]; d = [(b - a) / (g - f) for a, b, f, g in zip(y, y[1:], fs, fs[1:])]
        m = [0.0] + [0.0 if a * b <= 0 else 2 * a * b / (a + b) for a, b in zip(d, d[1:])] + [0.0]
        h = fs[i + 1] - fs[i]; u = (t - fs[i]) / h
        out.append(y[i] * (1 + 2 * u) * (1 - u) ** 2 + h * m[i] * u * (1 - u) ** 2 + y[i + 1] * u * u * (3 - 2 * u) + h * m[i + 1] * u * u * (u - 1))
    return out


hold("hand_ik.R", "on string", ROLL, 1); hold("hand_ik.R", "on string", ROLL + 3, 0); hold("hand_ik.R", "on string", ROLL + N - 2, 0); hold("hand_ik.R", "on string", ROLL + N + 5, 1)
fingers(".R", ROLL, 58, 82, -8, 0); fingers(".R", ROLL + 5, 6, 8, 10, 6); fingers(".R", ROLL + 12, 4, 6, 14, 8); fingers(".R", ROLL + 17, 40, 40, 0, 0); fingers(".R", ROLL + N + 4, 58, 82, -8, 0)
hips = P["hips"]; hm = hips.bone.matrix_local.copy()
hips.location = (0, 0, 0); hips.rotation_quaternion = (1, 0, 0, 0)
for f in (1, ROLL): hips.keyframe_insert("location", frame=f); hips.keyframe_insert("rotation_quaternion", frame=f)
chest(ROLL, -18); chest(ROLL + 5, 0); chest(ROLL + N - 6, 0); chest(ROLL + N, -18)
step = lambda x: max(0, min(1, x)) ** 2 * (3 - 2 * max(0, min(1, x)))
world_of = lambda n: rig.matrix_world @ P[n].matrix
def lowest():
    dg = bpy.context.evaluated_depsgraph_get(); z = 9
    for o in [man] + obs[:2]:
        e = o.evaluated_get(dg); me = e.to_mesh(); z = min(z, min((e.matrix_world @ v.co).z for v in me.vertices)); e.to_mesh_clear()
    return z
floor_at = {}
was = Quaternion((1, 0, 0, 0))
def place(f, z):
    hips.location = hm.to_3x3().transposed() @ V((0, KEEP["y"], z)); hips.keyframe_insert("location", frame=f)
KEEP = {}
for i in range(N + 1):
    f = ROLL + i; scene.frame_set(f)
    over, curl, nod, tl, tr, kl, kr, ft, along, air = smooth(KEYS, i)
    KEEP["y"] = along
    round_ = 180 * step((i - 22) / 10)
    q = turned("hips", (-over, "X"), (round_, "Z")).to_quaternion()
    if q.dot(was) < 0: q.negate()
    was = q; hips.rotation_quaternion = q; hips.keyframe_insert("rotation_quaternion", frame=f)
    turn(f, "spine", (-curl / 2, "X")); turn(f, "torso", (-curl / 2, "X")); turn(f, "head", (-nod, "X"))
    for S, t, k in ((".L", tl, kl), (".R", tr, kr)): turn(f, "thigh" + S, (t, "X")); turn(f, "shin" + S, (-k, "X")); turn(f, "foot" + S, (ft if i else -t, "X"))
    h = smooth(HANDS, i)
    z = KEEP.get("z", 0.0)
    for go in range(3):                                         # the hands and the height settle each other
        place(f, z); bpy.context.view_layer.update()
        eye_m = world_of("view") @ P["view"].bone.matrix_local.inverted()
        at, rt = V(h[:3]), V(h[6:])
        # nothing goes under the floor, or further than an arm can reach
        for which, sh in ((at, "upper_arm.L"), (rt, "upper_arm.R")):
            w = eye_m @ which; low = FLOOR + (.10 if which is at else .03)
            if w.z < low: w.z = low
            s0 = (rig.matrix_world @ P[sh].head); g = (V((-.03, -.088, 0)) if which is at else V((0, 0, 0)))
            d = w - s0
            if d.length > .56: w = s0 + d * (.56 / d.length)
            which[:] = eye_m.inverted() @ w
        bow_at(f, at, h[3], h[4], h[5], .015)
        right_at(f, rt, 0, 10, 0)
        bpy.context.view_layer.update()
        z += FLOOR + air - lowest()
    KEEP["z"] = z; floor_at[i] = round(z, 3)
    qm = P["hips"].matrix @ P["hips"].bone.matrix_local.inverted(); pv = MOUTH.lerp(BUTT, .25)
    def clear(t):
        r = Matrix.Rotation(rad(t), 3, "X"); return min((qm @ (pv + r @ (e - pv))).z for e in (BUTT, MOUTH + QUP * .15)) > FLOOR + .05
    t = next((t for d in range(0, 180, 4) for t in (KEEP.get("t", 0) * .8 - d, KEEP.get("t", 0) * .8 + d) if clear(t)), 0)
    KEEP["t"] = t; turn(f, "quiver", (t if 0 < i < N else 0, "X"))
place(ROLL + N, KEEP["z"])
hips.keyframe_insert("location", frame=END); hips.keyframe_insert("rotation_quaternion", frame=END)
bow_at(ROLL + N + 9, IDLE["at"], IDLE["pitch"], IDLE["cant"], IDLE["yaw"], .015)
print("hips", floor_at)
mark("end", END)

# the flame: noisier than a candle, streaming back in flight, out when the arrow lands
rnd = random.Random(9); a = b_ = 0
for f in range(1, END + 1):
    a = .55 * a + rnd.gauss(0, .11); b_ = .85 * b_ + rnd.gauss(0, .05)
    k = 1 + a + b_ - (.35 if rnd.random() < .035 else 0)
    if HITF <= f < STRIKE: k = max(0, .5 - .25 * (f - HITF)) if f < HITF + 3 else 0
    elif STRIKE <= f < STRIKE + 9: k *= (1.5, .25, .15, .3, .45, .6, .75, .9, 1.0)[f - STRIKE]
    li.energy = 30 * max(0, k); li.keyframe_insert("energy", frame=f)
    gone = max(0, f - 111) * 26 / 30 if f < HITF else 0
    fi.energy = 3.5 * max(0, k) / (1 + (gone / 2.0) ** 2); fi.keyframe_insert("energy", frame=f)
    s = 0.001 if k <= 0 else max(.25, .7 + .3 * k)
    flame.scale = (s * (1 + rnd.uniform(-.12, .12)), s, s * (1 + rnd.uniform(-.15, .3))) if k > 0 else (s, s, s); flame.keyframe_insert("scale", frame=f)

scene.frame_start, scene.frame_end = 1, END
scene.render.engine = "BLENDER_EEVEE" if "BLENDER_EEVEE" in [e.identifier for e in type(scene.render).bl_rna.properties["engine"].enum_items] else "BLENDER_EEVEE_NEXT"
scene.view_settings.view_transform = "Standard"
scene.render.use_stamp = True
for k in ("date", "time", "render_time", "camera", "scene", "filename", "lens", "hostname", "memory", "sequencer_strip"):
    if hasattr(scene.render, "use_stamp_" + k): setattr(scene.render, "use_stamp_" + k, False)
scene.render.use_stamp_frame = scene.render.use_stamp_marker = True; scene.render.stamp_font_size = 16
# only what you'd pose is on show; the rest is in a hidden group
ctl, rest = arm.collections.new("controls"), arm.collections.new("the rest")
for b in arm.bones: (ctl if b.name in ("bow", "draw", "hand_ik.R", "arrow", "arrow_in_hand", "quiver", "hips", "spine", "torso", "chest", "head", "shoulder.L", "shoulder.R", "elbow.L", "elbow.R", "thigh.L", "thigh.R", "shin.L", "shin.R", "foot.L", "foot.R") or b.name[:7] in ("fingers", "thumb1.", "thumb2.") else rest).assign(b)
rest.is_visible = False
rig.show_in_front = True; arm.display_type = "STICK"
bpy.ops.object.mode_set(mode="OBJECT")
scene.frame_set(1)
for sc in bpy.data.screens:                                     # opens looking through your eyes, lit as it will be
    for ar in sc.areas:
        if ar.type == "VIEW_3D": ar.spaces[0].region_3d.view_perspective = "CAMERA"; ar.spaces[0].shading.type = "RENDERED"
os.makedirs(os.path.dirname(OUT), exist_ok=True)
bpy.ops.wm.save_as_mainfile(filepath=OUT, compress=True)
print("frames", END, {m.name: m.frame for m in scene.timeline_markers})
