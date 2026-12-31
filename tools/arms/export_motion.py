"""What the game needs of art/arms.blend's movement: where the eye and the flame go in the roll, sixty times a second,
and where the flame is as the bow's drawn. Writes src/cave/motion.h.

    blender -b art/arms.blend -P tools/arms/export_motion.py
"""
import os
import bpy
from mathutils import Matrix, Vector
s = bpy.context.scene; mark = {m.name: m.frame for m in s.timeline_markers}
eye, flame = bpy.data.objects["eye"], bpy.data.objects["flame light"]
G = lambda v: (v[0], v[2], v[1])                # Blender's right, forward, up as the game's right, up, forward
q10 = lambda v: [round(x * 1024) for x in v]
ROLL, N, DRAW, LONG = mark["roll"], 33, mark["draw"], 70
def at(f): s.frame_set(int(f), subframe=f - int(f)); return eye.matrix_world.copy(), flame.matrix_world.translation.copy()
def hips(): r = bpy.data.objects["rig"]; return (r.matrix_world @ r.pose.bones["hips"].head).y
e0, _ = at(ROLL); h0 = hips(); e1, _ = at(ROLL + N); h1 = hips()
end = e1.translation.y - e0.translation.y
rows, low = [], 9
for i in range(2 * N + 1):
    m, l = at(ROLL + i / 2)
    gone = (hips() - h0) / (h1 - h0) * end      # the walker goes with the hips; the eye is wherever it is from there
    k = i / (2 * N); up = e0.translation.z * (1 - k) + e1.translation.z * k         # starts and ends at exactly eye height
    off = Vector((m.translation.x, m.translation.y - e0.translation.y - gone, m.translation.z - up))
    r = m.to_3x3()                              # the eye looks along its y, its top is z
    rows.append([round(gone * 1024)] + q10(G(off)) + [round(x * 16384) for c in (0, 2, 1) for x in G(r.col[c])] + q10(G(l - Vector((0, e0.translation.y + gone, up)))))
    low = min(low, m.translation.z)
draw = []
for i in range(17):
    m, l = at(DRAW + LONG * i / 16); draw.append(q10(G(m.inverted() @ l)))
out = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "..", "src", "cave", "motion.h")
with open(out, "w", newline="\n") as f:
    f.write("/* Made by tools/arms/export_motion.py from art/arms.blend: don't edit. */\n#ifndef MOTION_H\n#define MOTION_H\n#include <stdint.h>\n\n")
    f.write(f"#define MO_ROLL {2 * N}               /* the roll, in 60ths of a second */\n#define MO_DRAW {2 * LONG}              /* and the draw */\n\n")
    f.write("/* gone: how far along (Q10 metres). eye, flame: from the feet's place and eye height, right, up and forward (Q10).\n * view: the eye's right, up and forward, each as right, up, forward (Q14). */\n")
    f.write("typedef struct { int16_t gone, eye[3], view[3][3], flame[3]; } mo_roll_t;\nstatic const mo_roll_t mo_roll[MO_ROLL + 1] = {\n")
    for r in rows: f.write(f"    {{ {r[0]}, {{ {r[1]}, {r[2]}, {r[3]} }}, {{ {{ {r[4]}, {r[5]}, {r[6]} }}, {{ {r[7]}, {r[8]}, {r[9]} }}, {{ {r[10]}, {r[11]}, {r[12]} }} }}, {{ {r[13]}, {r[14]}, {r[15]} }} }},\n")
    f.write("};\n\n/* the flame as seen, right, up and forward (Q10), at 16ths of the draw */\nstatic const int16_t mo_draw[17][3] = {\n    " + ", ".join("{ %d, %d, %d }" % tuple(d) for d in draw) + "\n};\n#endif\n")
print("motion: end", round(end, 3), "lowest eye", round(low + 1.5, 3), "above the floor; first", rows[0], "last", rows[-1], "draw", draw[0], draw[-1])
