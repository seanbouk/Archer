/*
 * Spike 6, step 1: a cave you can walk about in, bigger than memory. It's made of chunks (a node, or a length of
 * tunnel: tools/cave/make_cave.py) that stream off the disc as you come near and make room behind you.
 *
 * The drawing and the light are saturn/tunnel's: both CPUs do half of each frame, and the slave does the bounce
 * with what's left of its own. What's new is that it's all done by cell, about 40 quads culled at once: a list made
 * beforehand says which can be seen from this spot, then the view and the dark rule out most of those. Each CPU takes
 * whole cells, so it works in its own cache and they only meet at the end.
 *
 * Modern controls: d-pad looks (up looks down, as in a plane; "decaffeinated" is the same but up looks up), Z/B walk, Y/C sidestep, hold R to draw and let go to shoot, L rolls to face behind.
 * Retro: d-pad walks and turns, L/R sidestep, hold C to draw, B rolls. START pauses, to switch between them and for the
 * tests: more or fewer pieces, whatever is truly black painted blue, and a survey (every 3 m of the cave, four ways, at
 * all four details).
 * Test builds: BLUE, AT=<stop on the tour>, HOLD_YAW=<4096ths>, HOLD_PITCH=<4096ths>, RETRO, HOLD_LIGHT=<metres ahead>, BRIGHT=<of 256>, DETAIL=0..3,
 * RELIGHT_AT=<Q10 metres>, AUTO_WALK (goes round the tour by itself), AUTO_SHOOT, AUTO_ROLL, AUTO_DRAW, NO_SHADOWS, PAUSED, NO_HUD, NO_HANDS, SURVEY, ONE_CPU, EVEN (doesn't rebalance the CPUs), NO_CULL (draws every cell in the
 * list: the picture has to be the same), FLOOR_BIAS=<eighths of a metre>, HIGH=<blocks of high work RAM>.
 */
#include <yaul.h>
#include <string.h>

#include "cave.h"
#include "cave_data.h"
#include "disc.h"
#include "motion.h"
#include "arms_data.h"
#include "map_data.h"

#define CX 160
#define CY 112
#define FOCAL_X 228             /* 70 degrees across */
#define ASPECT_Q28 287609000    /* pixels are taller than wide on a 4:3 screen: y x 1.0714 */
#define EDGE_X 720              /* the view's sides, x/z in Q10, and top and bottom (y before the aspect) */
#define EDGE_Y 471
#define NEAR_Z 123              /* 0.12 m, Q10 */
#define CRAM_ROCK 256           /* 512 colours a material: 16, each at 32 brightnesses */
#define BLACK 2016              /* a plain black, for unlit rock with something lit behind it */

#define NBUCKETS 384            /* 12.5 cm of depth each */
#define MAX_CMDS 2100
#ifdef NO_WIPE
#define FIRST 2                 /* after the clip and the origin */
#else
#define FIRST 3                 /* after the clip, the origin and the wipe */
#endif
#define WIPE_Y 160              /* the VDP1 clears itself in vertical blank only, and runs out of time at line 198 (180 by the book) */
#define NO_CMD 0xFFFF
#define ARMS_END 176             /* the arms, the arrow and the flame come first, before either CPU's rock */
#define BLOCK 16                /* the CPUs take turns at blocks of commands, so neither waits for the other */

#ifndef DETAIL
#define DETAIL 2
#endif
#ifndef FLOOR_BIAS              /* floors count as nearer by this, so where one meets a wall the shared edge never flickers */
#define FLOOR_BIAS 2
#endif
#ifndef HIGH
#define HIGH (CV_BLOCKS - 12)                  /* chunks kept in high work RAM, which is faster; the rest go in low */
#endif

#define EYE 1536
#define DARK_AT (17 * 1024)     /* the arrow lights nothing visibly further than this */
#ifndef RELIGHT_AT
#define RELIGHT_AT (8 * 1024)   /* rock further than this from the flame is relit every fourth frame */
#endif
#define FAINT 40                /* nor does a bounce below this */
#define SECTORS_A_FRAME 4

/* split in 4 x 4 nearer than the first distance, in 2 x 2 nearer than the second (Q10) */
static const int32_t _split_z[4][2] = { { 0, 0 }, { 1024, 2560 }, { 2048, 5120 }, { 4096, 10240 } };

typedef struct { int32_t x, y, z; uint32_t code; int16_t sx, sy; } vert_t;

/* a chunk in memory, ready to use */
typedef struct {
    const int16_t *cell, *vert, *cen, *nrm, *spos, *snrm, *lweight;
    const uint16_t *corner, *snear, *lstart, *lpatch, *vis, *spot;
    const struct face *face;
    const cv_index *ix;                 /* NULL: empty */
    uint32_t patch0, shade0, quads, cells;
} chunk_t;
typedef struct { int16_t x, y, z, r; uint16_t v0, vn, q0, qn; } cell_t;
/* which way a quad faces, and its corners: one cache line */
typedef struct face { int16_t nx, ny, nz; uint16_t mat; int32_t d; uint8_t v[4]; } face_t;
#define CELL_QUADS 40

/* a cell to draw this frame */
typedef struct { uint8_t block, cell, dark, cpu; uint32_t fresh; } seen_t;    /* fresh: light worked out since this frame will do */

typedef struct { uint32_t quads, quads_max, draw, draw_max, cpu, cpu_max, at; } survey_t;

#define SURVEY_FRAMES (CV_TOUR * 4)

/* Shared between the CPUs: cache-through. */
static int16_t _indirect[CV_SLOTS * CV_SLOT] __uncached;
static volatile uint16_t _glow[CV_BLOCKS][32] __uncached;    /* the most bounced light in each cell */
static volatile uint32_t _sweeps __uncached;
static volatile uint32_t _slave_up __uncached;
static volatile uint32_t _go __uncached, _gone __uncached;      /* the half-job the slave should do, and has done */

static int16_t _out[CV_SLOTS * CV_SLOT];       /* slave only */

static uint8_t _high[HIGH > 0 ? HIGH : 1][CV_BLOCK] __aligned(16);
static cv_world _world;
static chunk_t _chunk[CV_BLOCKS];
static uint8_t _where[CV_CHUNKS];       /* which block a chunk's in; 255 for none */
static seen_t _seen[CV_MAX_CELLS];
static uint32_t _nseen;
static uint16_t _cost[CV_MAX_CELLS];
static uint32_t _share = 512;           /* the slave's part of the drawing, Q10: moved so that both finish together */
static volatile uint16_t _t_slave __uncached;                   /* how long it took */



static vdp1_cmdt_t _cmdts[MAX_CMDS] __aligned(32);
static vdp1_cmdt_list_t _list = { .cmdts = _cmdts, .count = 0 };
static vdp1_vram_partitions_t _vram;
/* How far the flame's light gets, seen from above, in each of 256 directions. There's only ever one floor at a place, so
 * that's all a shadow takes. Each is found when it's first needed. */
typedef struct { uint32_t stamp; uint32_t at[257]; int16_t far[257]; } reach_t;
/* each CPU's half of the draw list, and its working space */
typedef struct {
    uint16_t head[NBUCKETS], tail[NBUCKETS];
    uint32_t next, quads, dark; /* the next free command */
    vert_t g[5][5];
    uint8_t lg[5][5];
    vert_t v[256];              /* the cell being drawn */
    uint32_t lit[CV_BLOCKS * CV_SHADES];        /* a corner's light, with the frame it's for on top */
    reach_t reach;
} __aligned(16) half_t;
static half_t _half[2];
static uint32_t _ncmd, _stamp;
static uint16_t _w_ctrl, _w_pmod, _w_poly, _w_flat, _w_shade, _tex0, _lut0, _grd0;
static uint32_t _gt[MAX_CMDS][2];       /* a gouraud table a command */

static vec_t _cam, _light, _light_cam, _vel;
static int32_t _view[3][3];     /* the camera's right, up and forward, Q28 */
static uint32_t _bright;        /* the flame, Q8 */
static int32_t _speed = 1;      /* and how fast it was shot */
static uint32_t _detail = DETAIL;
static uint32_t _fine = DETAIL;   /* the same, but a step coarser once the flame's not beside what's near you */
static bool _shadows;           /* only once the arrow's left the bow: till then it's by your eye, and hides its own shadows */

static volatile uint32_t _vblanks;
static volatile bool _swap;             /* a frame's being drawn, and hasn't been let onto the screen yet */
static volatile uint16_t _t_drawn;
static volatile bool _drawn;

static inline int32_t _mulhi(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 32); }
static inline int32_t _sin(int32_t a) { return cv_sin[a & 4095]; }
static inline int32_t _cos(int32_t a) { return cv_sin[(a & 4095) + 1024]; }

/* a direction or an offset, as the camera sees it: along its right (0), up (1) or forward (2) */
static inline __always_inline int32_t
_seen_as(uint32_t axis, int32_t x, int32_t y, int32_t z)
{
    const int32_t * const a = _view[axis];
    return _mulhi(x << 4, a[0]) + _mulhi(y << 4, a[1]) + _mulhi(z << 4, a[2]);
}

/* All three at once, for every corner drawn, less where the camera is (`from`). 16 bits by 16, multiplied and added up
 * straight from memory, which is as quick as turning alone used to be. Exact until the last step, so a corner two chunks
 * share comes out the same from both. Good for corners within 32 m of their chunk's middle. */
typedef struct { int32_t whole[3], part[3]; } from_t;
static int16_t _view16[9];      /* _view, Q14 */

static inline __always_inline void
_to_view(vec_t *o, const int16_t *p, const from_t *from)
{
    const int16_t *m = _view16;
    int32_t a, b, c;
    #define ROW3(r) "clrmac\n\tmac.w @%[p]+,@%[m]+\n\tmac.w @%[p]+,@%[m]+\n\tmac.w @%[p]+,@%[m]+\n\tadd #-6,%[p]\n\tsts macl,%[" #r "]\n\t"
    __asm__ (ROW3(a) ROW3(b) ROW3(c)
             : [a] "=&r" (a), [b] "=&r" (b), [c] "=&r" (c), [m] "+&r" (m), [p] "+&r" (p)
             : "m" (*(const int16_t (*)[3])p), "m" (_view16) : "mach", "macl");
    #define WHOLE(v, i) ((int16_t)((uint32_t)((v + from->part[i]) << 2) >> 16) + from->whole[i])
    o->x = WHOLE(a, 0); o->y = WHOLE(b, 1); o->z = WHOLE(c, 2);
}

static inline from_t
_from(const vec_t *cam)
{
    from_t f;
    for (uint32_t i = 0; i < 3; i++) {
        const int16_t * const m = &_view16[i * 3];
        const int64_t t = -((int64_t)cam->x * m[0] + (int64_t)cam->y * m[1] + (int64_t)cam->z * m[2]);
        f.whole[i] = (int32_t)(t >> 14); f.part[i] = (int32_t)t & 16383;
    }
    return f;
}

/* ... and back: right, up and forward of the camera, in the cave */
static inline vec_t
_from_view(int32_t r, int32_t u, int32_t f)
{
    #define BACK(i) (_mulhi(r << 4, _view[0][i]) + _mulhi(u << 4, _view[1][i]) + _mulhi(f << 4, _view[2][i]))
    return (vec_t){ BACK(0), BACK(1), BACK(2) };
}

/* Point the camera: turn, then look up, then tip sideways (4096ths). */
static void
_view_set(int32_t yaw, int32_t pitch, int32_t roll)
{
    const int32_t s = _sin(yaw), c = _cos(yaw), sp = _sin(pitch), cp = _cos(pitch), sr = _sin(roll), cr = _cos(roll);     /* Q14 */
    const int32_t right[3] = { c << 14, 0, -s << 14 }, up[3] = { -s * sp, cp << 14, -c * sp };
    _view[2][0] = s * cp; _view[2][1] = sp << 14; _view[2][2] = c * cp;
    for (uint32_t i = 0; i < 3; i++) {
        _view[0][i] = (right[i] >> 14) * cr + (up[i] >> 14) * sr;
        _view[1][i] = (up[i] >> 14) * cr - (right[i] >> 14) * sr;
    }
    for (uint32_t i = 0; i < 9; i++) _view16[i] = (int16_t)((_view[i / 3][i % 3] + 8192) >> 14);
}

/* then turn it again, from there: rows of right, up and forward, Q14 */
static void
_view_turn(const int16_t m[3][3])
{
    int32_t was[3][3];
    memcpy(was, _view, sizeof(was));
    for (uint32_t r = 0; r < 3; r++)
        for (uint32_t i = 0; i < 3; i++) _view[r][i] = (was[0][i] >> 14) * m[r][0] + (was[1][i] >> 14) * m[r][1] + (was[2][i] >> 14) * m[r][2];
    for (uint32_t i = 0; i < 9; i++) _view16[i] = (int16_t)((_view[i / 3][i % 3] + 8192) >> 14);
}

static void
_vblank_out(void *work __unused)
{
    _vblanks++;
    if (_swap) { vdp1_sync(); _swap = false; }          /* it goes up at the next one: 30 fps, evenly. Swapping as soon as it's
                                                         * drawn gave a mix of 60ths and 30ths, which looks worse */
    smpc_peripheral_intback_issue();
}

static void
_sprite_end(void)
{
    if (!_drawn) { _t_drawn = cpu_frt_count_get(); _drawn = true; }
}

/* ------------------------------------------------------------------ light */

/* The SH-2's divider works while the CPU gets on: start it, and collect 39 cycles later. */
#define DIVU_DVSR (*(volatile int32_t *)0xFFFFFF00)
#define DIVU_DVDNT (*(volatile int32_t *)0xFFFFFF04)

/* The arrow's light on a surface with normal n (Q14), d (Q10) away: I cos / max(d2, 0.35), Q12. */
static inline uint32_t
_arrow(int32_t nx, int32_t ny, int32_t nz, int32_t dx, int32_t dy, int32_t dz)
{
    dx >>= 2; dy >>= 2; dz >>= 2;                       /* Q8 */
    const int32_t nd = nx * dx + ny * dy + nz * dz;
    if (nd <= 0) return 0;
    const uint32_t d2 = (uint32_t)(dx * dx + dy * dy + dz * dz) >> 8;
    uint32_t g;
    if (d2 < 1024) g = cv_falloff[d2 >> 2];
    else if (d2 < 16384) g = cv_falloff[256 + (d2 >> 6)];
    else if (d2 < 262144) g = cv_falloff[512 + (d2 >> 10)];
    else return 0;
    const uint64_t e = (uint64_t)((uint32_t)nd >> 14) * g;
    const uint32_t v = (uint32_t)(e >> 16);
    return ((v > 32767 ? 32767 : v) * _bright) >> 8;
}

/* The bounce at a corner: the average of the patches round it. */
static inline __always_inline uint32_t
_bounce(const uint16_t *k)
{
    const int16_t * const d = (const int16_t *)((uintptr_t)_indirect & ~0x20000000UL);  /* through the cache: it was emptied when the frame began */
    return (uint32_t)(d[k[0]] + d[k[1]] + d[k[2]] + d[k[3]]) >> 2;
}

/* Go that way until there's rock. Distances are along whichever of x and z it goes further in. */
static int32_t __noinline
_reach_find(reach_t *o, uint32_t i, const vec_t *light)
{
    const uint32_t k = i >> 5 & 7, r = k & 1 ? 32 - (i & 31) : i & 31;          /* which eighth of the way round, and how far off its axis */
    /* eighths: +x to +z, +z from +x, +z to -x, -x from +z ... */
    static const int8_t way[8][3] = { { 1, 1, 0 }, { 1, 1, 1 }, { -1, 1, 1 }, { -1, 1, 0 }, { -1, -1, 0 }, { -1, -1, 1 }, { 1, -1, 1 }, { 1, -1, 0 } };
    const int32_t a = way[k][2] ? (int32_t)r * way[k][0] : 32 * way[k][0], b = way[k][2] ? 32 * way[k][1] : (int32_t)r * way[k][1];
    const int32_t x0 = light->x - CV_PLAN_X, z0 = light->z - CV_PLAN_Z;
    int32_t t = 256;
    while (t < DARK_AT) {
        const int32_t x = x0 + (a * t >> 5), z = z0 + (b * t >> 5);
        if ((uint32_t)x >= (CV_PLAN_W - 1) << 9 || (uint32_t)z >= (CV_PLAN_H - 1) << 9) break;
        const int8_t * const g = &cv_plan[(z >> 9) * CV_PLAN_W + (x >> 9)];
        int32_t d = g[0];
        if (d < 32) {
            const int32_t u = x & 511, v = z & 511, e = g[0] * 512 + (g[1] - g[0]) * u, f = g[CV_PLAN_W] * 512 + (g[CV_PLAN_W + 1] - g[CV_PLAN_W]) * u;
            d = (e + ((f - e) * v >> 9)) >> 4;
            if (d < -60 && t > 500) break;
        } else d = (d << 5) - 500;
        t += d > 240 ? d - (d >> 2) : 180;
    }
    o->at[i] = o->stamp;
    return o->far[i] = (int16_t)(t > DARK_AT ? DARK_AT : t);
}

/* Does the flame's light get here? 256: yes. */
static inline __always_inline uint32_t
_lit_at(reach_t *o, const vec_t *light, int32_t x, int32_t z)
{
    const int32_t dx = x - light->x, dz = z - light->z, ax = dx < 0 ? -dx : dx, az = dz < 0 ? -dz : dz;
    const int32_t l = ax > az ? ax : az;
    if (l < 700) return 256;
    DIVU_DVSR = l;
    DIVU_DVDNT = (ax > az ? az : ax) << 5;
    const uint32_t k = dz >= 0 ? (dx >= 0 ? (ax > az ? 0 : 1) : (ax > az ? 3 : 2)) : (dx < 0 ? (ax > az ? 4 : 5) : (ax > az ? 7 : 6));
    const uint32_t r = (uint32_t)DIVU_DVDNT, i = k & 1 ? k * 32 + 31 - (r > 31 ? 31 : r) : k * 32 + (r > 31 ? 31 : r), j = (i + 1) & 255;
    int32_t f = o->at[i] == o->stamp ? o->far[i] : _reach_find(o, i, light);
    const int32_t g = o->at[j] == o->stamp ? o->far[j] : _reach_find(o, j, light);
    if (g > f) f = g;                                           /* the further: rather a thin shadow than a speckled wall */
    f += 1100 - l;
    return f <= 0 ? 0 : f >= 512 ? 256 : (uint32_t)f >> 1;
}

static uint32_t __noinline
_light_corner(half_t *w, const chunk_t *h, uint32_t i, const vec_t *light)
{
    const int16_t * const c = &h->spos[i * 3], * const n = &h->snrm[i * 3];
    uint32_t e = _arrow(n[0], n[1], n[2], light->x - c[0], light->y - c[1], light->z - c[2]);
    if (e > 32767) e = 32767;
    if (_shadows && e > FAINT) e = e * _lit_at(&w->reach, &_light, c[0] + h->ix->org[0], c[2] + h->ix->org[2]) >> 8;
    e += _bounce(&h->snear[i * 4]);
    w->lit[h->shade0 + i] = _stamp << 17 | e;
    return e;
}

/* All the light at a corner, worked out when the first quad that needs it is drawn. Rock a long way from the flame
 * is only lit again every fourth frame, a quarter of the cells at a time. */
static inline __always_inline uint32_t
_corner(half_t *w, const chunk_t *h, uint32_t i, const vec_t *light, uint32_t fresh)
{
    const uint32_t m = w->lit[h->shade0 + i];
    return (m >> 17) - fresh <= _stamp - fresh ? m & 0x1FFFF : _light_corner(w, h, i, light);
}

/* ------------------------------------------------------------------ drawing */

static inline uint8_t
_level(uint32_t light)
{
    light >>= 2;
    return cv_level[light > 1024 ? 1024 : light];
}


static inline __always_inline void
_vert_finish(vert_t *v)
{
    const int32_t x = v->x, y = v->y, z = v->z;
    if (z < NEAR_Z) {
        uint32_t code = 16;
        const int32_t ex = z * EDGE_X, ey = z * EDGE_Y, x10 = x << 10, y10 = y << 10;
        if (x10 < -ex) code |= 1;
        if (x10 > ex) code |= 2;
        if (y10 < -ey) code |= 4;
        if (y10 > ey) code |= 8;
        v->code = code;
        return;
    }
    DIVU_DVSR = z;
    DIVU_DVDNT = FOCAL_X << 16;
    uint32_t code = 0;
    const int32_t ex = z * EDGE_X, ey = z * EDGE_Y, x10 = x << 10, y10 = y << 10;
    if (x10 < -ex) code |= 1;
    if (x10 > ex) code |= 2;
    if (y10 < -ey) code |= 4;
    if (y10 > ey) code |= 8;
    v->code = code;
    const int32_t rz = DIVU_DVDNT << 8;
    int32_t px = _mulhi(x << 8, rz), py = _mulhi(_mulhi(y << 12, ASPECT_Q28), rz);
    if (code) {
        if (px < -900) px = -900; else if (px > 900) px = 900;
        if (py < -900) py = -900; else if (py > 900) py = 900;
    }
    v->sx = (int16_t)(CX + px);
    v->sy = (int16_t)(CY - py);
}

/* a chunk's own idea of a place: everything in it is measured from its middle */
static inline vec_t
_local(const chunk_t *h, const vec_t *p)
{
    return (vec_t){ p->x - h->ix->org[0], p->y - h->ix->org[1], p->z - h->ix->org[2] };
}

/* Which cells to draw: of those that can be seen from this chunk, the ones in view and not in the dark. A dark
 * one that's nearer than the flame is drawn plain black, as it may hide something lit. */
static uint32_t
_choose(void)
{
    const chunk_t * const here = &_chunk[_world.here];
    uint32_t n = 0, missing = 0, total = 0;
    for (uint32_t i = here->spot[_world.spot], end = here->spot[_world.spot + 1]; i < end; i++) {
        const uint32_t w = here->vis[i], b = _where[w >> 5];
        if (b == 255) {                 /* not here yet: it only matters if it's near enough to be lit */
            const cv_index * const x = &cv_chunk[w >> 5];
            const int32_t dx = (x->org[0] - _light.x) >> 4, dz = (x->org[2] - _light.z) >> 4;
            if (dx * dx + dz * dz < (24 * 64) * (24 * 64)) missing++;
            continue;
        }
        const chunk_t * const h = &_chunk[b];
        const cell_t * const c = (const cell_t *)h->cell + (w & 31);
        uint32_t dark = 0, fresh = _stamp, cost = 2;
#ifndef NO_CULL
        const int32_t x = c->x + h->ix->org[0] - _cam.x, y = c->y + h->ix->org[1] - _cam.y, z = c->z + h->ix->org[2] - _cam.z, r = c->r;
        const int32_t vz = _seen_as(2, x, y, z);
        if (vz + r < NEAR_Z) continue;
        const int32_t vx = _seen_as(0, x, y, z), vy = _seen_as(1, x, y, z);
        /* outside a side of the view: 1.225 and 1.105 are how far the slanted planes stretch r */
        if ((((vx < 0 ? -vx : vx) - (r * 1255 >> 10)) << 10) > (vz + r) * EDGE_X && (((vx < 0 ? -vx : vx) << 10) - vz * EDGE_X) > r * 1255) continue;
        if ((((vy < 0 ? -vy : vy) << 10) - vz * EDGE_Y) > r * 1132) continue;
        const int32_t lx = (c->x + h->ix->org[0] - _light.x) >> 4, ly = (c->y + h->ix->org[1] - _light.y) >> 4, lz = (c->z + h->ix->org[2] - _light.z) >> 4;
        const int32_t far = (DARK_AT + r) >> 4, some = (RELIGHT_AT + r) >> 4, d2 = lx * lx + ly * ly + lz * lz;
        if (_glow[b][w & 31] < FAINT && d2 > far * far) {
            if (vz - r > _light_cam.z) continue;
            dark = cost = 1;
        }
        if (d2 > some * some && _stamp > 4) fresh = _stamp - ((_stamp + w) & 3);
        /* near ones are split, which is most of the work */
        const int32_t near = vz - r;
        if (near < _split_z[_fine][0]) cost = 8;
        else if (near < _split_z[_fine][1]) cost = 5;
#endif
        _seen[n++] = (seen_t){ (uint8_t)b, (uint8_t)(w & 31), (uint8_t)dark, 0, fresh };
        _cost[n - 1] = (uint16_t)(cost * c->qn);
        total += cost * c->qn;
    }
    /* the first of them to the slave, the rest to the master: neighbours stay together, so little light's worked out twice */
    const uint32_t its = total * _share >> 10;
    for (uint32_t i = 0, sum = 0; i < n && sum + _cost[i] / 2 < its; i++) { _seen[i].cpu = 1; sum += _cost[i]; }
    _nseen = n;
    return missing;
}

/* One command, linked into its depth bucket. */
static inline __always_inline vdp1_cmdt_t *
_link(half_t *h, uint32_t nearer, const vert_t *a, const vert_t *b, const vert_t *c, const vert_t *d)
{
    const uint32_t i = h->next;
    if (i >= MAX_CMDS - 2 * BLOCK) return &_cmdts[MAX_CMDS - 1];
    h->next = (i + 1) % BLOCK ? i + 1 : i + 1 + BLOCK;
    h->quads++;
    vdp1_cmdt_t * const m = &_cmdts[i];
    uint32_t bk = (uint32_t)(a->z + b->z + c->z + d->z) >> 9;
    bk = bk > nearer ? bk - nearer : 0;
    if (bk >= NBUCKETS) bk = NBUCKETS - 1;
    if (h->head[bk] == NO_CMD) h->tail[bk] = (uint16_t)i;
    m->cmd_link = (uint16_t)(h->head[bk] << 2);
    h->head[bk] = (uint16_t)i;
    m->cmd_xa = a->sx; m->cmd_ya = a->sy;
    m->cmd_xb = b->sx; m->cmd_yb = b->sy;
    m->cmd_xc = c->sx; m->cmd_yc = c->sy;
    m->cmd_xd = d->sx; m->cmd_yd = d->sy;
    return m;
}

/* Rock, with its brightness at each corner. The pixels come out of the look-up table at 16, so gouraud's own 16
 * (no change) is subtracted for us: a corner's value is simply its level. Green and blue stay at 16. */
static inline __always_inline void
_emit(half_t *h, uint32_t nearer, const vert_t *a, const vert_t *b, const vert_t *c, const vert_t *d, uint32_t tex, uint32_t size, uint16_t colr,
      uint32_t la, uint32_t lb, uint32_t lc, uint32_t ld)
{
    #define N16 0xC200
    vdp1_cmdt_t * const m = _link(h, nearer, a, b, c, d);
    const uint32_t i = (uint32_t)(m - _cmdts);
    m->cmd_ctrl = _w_ctrl;
    m->cmd_pmod = _w_pmod;
    m->cmd_colr = colr;
    m->cmd_srca = (uint16_t)(_tex0 + (tex >> 4));
    m->cmd_size = (uint16_t)(size >> 3 << 8 | size);
    m->cmd_grda = (uint16_t)(_grd0 + i);
    _gt[i][0] = (N16 | la) << 16 | N16 | lb;
    _gt[i][1] = (N16 | lc) << 16 | N16 | ld;
}

/* Rock too dark to see: nothing, unless it's nearer than the flame and so might hide something lit. */
static inline __always_inline void
_dark(half_t *h, uint32_t nearer, const vert_t *a, const vert_t *b, const vert_t *c, const vert_t *d)
{
    if (a->z > _light_cam.z) { h->dark++; return; }
    vdp1_cmdt_t * const m = _link(h, nearer, a, b, c, d);
    m->cmd_ctrl = _w_poly;
    m->cmd_pmod = _w_flat;
    m->cmd_colr = BLACK;
}

/* A quad near the camera, as n x n pieces. The pieces are small enough that one reaching behind the
 * near plane is always off the side of the screen, so those are just dropped. */
static inline __always_inline void
_split(half_t *h, const chunk_t *ch, uint32_t q, const vert_t *V, const uint8_t *vi, const uint32_t sh, uint16_t base)
{
    const uint32_t nearer = ch->face[q].mat ? FLOOR_BIAS : 0;
    vert_t (* const g)[5] = h->g;
    const int32_t n = 1 << sh;
    const vert_t *A = &V[vi[0]], *B = &V[vi[1]], *C = &V[vi[2]], *D = &V[vi[3]];
    /* down the two sides (x n), and across between them (x n x n), by adding steps */
    int32_t lx = A->x * n, ly = A->y * n, lz = A->z * n, rx = B->x * n, ry = B->y * n, rz = B->z * n;
    const int32_t dlx = D->x - A->x, dly = D->y - A->y, dlz = D->z - A->z;
    const int32_t drx = C->x - B->x, dry = C->y - B->y, drz = C->z - B->z;
    for (int32_t v = 0; v <= n; v++) {
        int32_t x = lx * n, y = ly * n, z = lz * n;
        const int32_t sx = rx - lx, sy = ry - ly, sz = rz - lz;
        for (int32_t u = 0; u <= n; u++) {
            vert_t * const o = &g[v][u];
            o->x = x >> (2 * sh); o->y = y >> (2 * sh); o->z = z >> (2 * sh);
            _vert_finish(o);
            x += sx; y += sy; z += sz;
        }
        lx += dlx; ly += dly; lz += dlz;
        rx += drx; ry += dry; rz += drz;
    }
    uint8_t (* const lg)[5] = h->lg;
    const uint16_t * const k = &ch->corner[q * 4];
    static const from_t none = { { 0, 0, 0 }, { 0, 0, 0 } };
    vec_t cn[4];
    int32_t cb[4], cs[4] = { 256, 256, 256, 256 };
    bool shadow = false;
    for (uint32_t i = 0; i < 4; i++) {
        const int16_t *w = &ch->snrm[k[i] * 3];
        _to_view(&cn[i], w, &none);
        cb[i] = (int32_t)_bounce(&ch->snear[k[i] * 4]);
        if (_shadows) { const int16_t * const c = &ch->spos[k[i] * 3]; cs[i] = (int32_t)_lit_at(&h->reach, &_light, c[0] + ch->ix->org[0], c[2] + ch->ix->org[2]); shadow |= cs[i] < 256; }
    }
    for (int32_t v = 0; v <= n; v++)
        for (int32_t u = 0; u <= n; u++) {
            const int32_t wa = (n - u) * (n - v), wb = u * (n - v), wc = u * v, wd = (n - u) * v;
            #define MIX(f) ((cn[0].f * wa + cn[1].f * wb + cn[2].f * wc + cn[3].f * wd) >> (2 * sh))
            const vert_t * const o = &g[v][u];
            uint32_t e = _arrow(MIX(x), MIX(y), MIX(z), _light_cam.x - o->x, _light_cam.y - o->y, _light_cam.z - o->z);
            if (shadow) e = (e > 32767 ? 32767 : e) * (uint32_t)((cs[0] * wa + cs[1] * wb + cs[2] * wc + cs[3] * wd) >> (2 * sh)) >> 8;
            lg[v][u] = _level(e + ((uint32_t)(cb[0] * wa + cb[1] * wb + cb[2] * wc + cb[3] * wd) >> (2 * sh)));
        }
    const uint16_t *tb = &cv_tex_base[ch->face[q].mat * 12 + sh * 5];
    uint32_t cell = 0;
    for (int32_t v = 0; v < n; v++)
        for (int32_t u = 0; u < n; u++, cell++) {
            const vert_t *a = &g[v][u], *b = a + 1, *c = b + 5, *d = a + 5;
            if ((a->code & b->code & c->code & d->code) || ((a->code | b->code | c->code | d->code) & 16)) continue;
            const uint8_t * const l = &lg[v][u];
            if (!(l[0] | l[1] | l[5] | l[6])) { _dark(h, nearer, a, b, c, d); continue; }
            /* smaller textures further away: a metre is 48 pixels at 4.75 m */
            const int32_t z = a->z;
            #define L l[0], l[1], l[6], l[5]
            if (sh == 2) {
                if (z < 4864) _emit(h, nearer, a, b, c, d, tb[0] + (cell << 8), 16, base, L);
                else _emit(h, nearer, a, b, c, d, tb[1] + (cell << 6), 8, base, L);
            } else {
                if (z < 4864) _emit(h, nearer, a, b, c, d, tb[0] + (cell << 10), 32, base, L);
                else if (z < 9728) _emit(h, nearer, a, b, c, d, tb[1] + (cell << 8), 16, base, L);
                else _emit(h, nearer, a, b, c, d, tb[2] + (cell << 6), 8, base, L);
            }
        }
}

static void __noinline _split4(half_t *h, const chunk_t *ch, uint32_t q, const vert_t *V, const uint8_t *vi, uint16_t base) { _split(h, ch, q, V, vi, 2, base); }
static void __noinline _split2(half_t *h, const chunk_t *ch, uint32_t q, const vert_t *V, const uint8_t *vi, uint16_t base) { _split(h, ch, q, V, vi, 1, base); }

/* This CPU's cells. _choose shares them out by what they'll cost, the same way every time you're in the same place. */
static void
_build(uint32_t odd)
{
    half_t * const h = &_half[odd];
    for (uint32_t b = 0; b < NBUCKETS; b++) h->head[b] = NO_CMD;
    h->next = ARMS_END + odd * BLOCK;
    h->quads = h->dark = 0;
    h->reach.stamp++;
    const int32_t z4 = _split_z[_fine][0], z2 = _split_z[_fine][1];

    const chunk_t *had = NULL;                          /* a chunk's cells come together */
    vec_t cam = { 0, 0, 0 }, light = cam;
    from_t from = { { 0, 0, 0 }, { 0, 0, 0 } };
    for (uint32_t s = 0; s < _nseen; s++) {
        if (_seen[s].cpu != odd) continue;
        const chunk_t * const ch = &_chunk[_seen[s].block];
        const cell_t * const cl = (const cell_t *)ch->cell + _seen[s].cell;
        if (ch != had) { had = ch; cam = _local(ch, &_cam); light = _local(ch, &_light); from = _from(&cam); }
        vert_t * const V = h->v;
        /* which quads face you, then the corners those use, into camera space */
        uint8_t used[256] __aligned(4), front[CELL_QUADS];
        for (uint32_t i = 0; i < (uint32_t)(cl->vn + 3) >> 2; i++) ((uint32_t *)used)[i] = 0;
        const int32_t cx = cam.x >> 2, cy = cam.y >> 2, cz = cam.z >> 2;
        uint32_t left = 0;
        const face_t *w = &ch->face[cl->q0];
        for (uint32_t q = 0; q < cl->qn; q++, w++) {
            if (w->nx * cx + w->ny * cy + w->nz * cz <= w->d) continue;
            front[left++] = (uint8_t)q;
            used[w->v[0]] = used[w->v[1]] = used[w->v[2]] = used[w->v[3]] = 1;
        }
        if (!left) continue;
        const int16_t *p = &ch->vert[cl->v0 * 3];
        for (uint32_t i = 0; i < cl->vn; i++, p += 3) {
            if (!used[i]) continue;
            _to_view((vec_t *)&V[i], p, &from);
            _vert_finish(&V[i]);
        }
        for (const uint8_t *next = front; left > 0; left--) {
            const uint32_t q = cl->q0 + *next++;
            const face_t * const f = &ch->face[q];
            const uint8_t * const vi = f->v;
            const vert_t *A = &V[vi[0]], *B = &V[vi[1]], *C = &V[vi[2]], *D = &V[vi[3]];
            if (A->code & B->code & C->code & D->code) continue;
            const uint32_t mat = f->mat, nearer = mat ? FLOOR_BIAS : 0;
            const uint16_t base = (uint16_t)(_lut0 + mat * 4);
            int32_t z = A->z;
            if (B->z < z) z = B->z;
            if (C->z < z) z = C->z;
            if (D->z < z) z = D->z;
            if (z < z4 || z < NEAR_Z) { _split4(h, ch, q, V, vi, base); continue; }
            if (_seen[s].dark) { _dark(h, nearer, A, B, C, D); continue; }
            if (z < z2) { _split2(h, ch, q, V, vi, base); continue; }
            const uint16_t * const cr = &ch->corner[q * 4];
            uint32_t l[4];
            for (uint32_t k = 0; k < 4; k++) l[k] = _level(_corner(h, ch, cr[k], &light, _seen[s].fresh));
            if (!(l[0] | l[1] | l[2] | l[3])) { _dark(h, nearer, A, B, C, D); continue; }
            static const uint8_t size[4] = { 64, 32, 16, 8 };
            const uint32_t k = z < 4864 ? 0 : z < 9728 ? 1 : z < 19456 ? 2 : 3;    /* 48, 24, 12 pixels a metre */
            _emit(h, nearer, A, B, C, D, cv_tex_base[mat * 12 + k], size[k], base, l[0], l[1], l[2], l[3]);
        }
    }
}

static void _hint_draw(void);

/* ------------------------------------------------------------------ two CPUs */

/* Handing memory over. The compiler can't see the other CPU: without SETTLE it may keep a shared value in a register
 * for ever, or write one after the flag that says it's ready. FRESH also empties this CPU's cache, which doesn't
 * see the other's writes (NO_PURGE shows what happens without). */
#define SETTLE() __asm__ volatile ("" : : : "memory")
#ifdef NO_PURGE
#define FRESH() SETTLE()
#else
#define FRESH() do { SETTLE(); cpu_cache_purge(); SETTLE(); } while (0)
#endif

/* The bounce, for the slave: the arrow's light on every patch, then a gathering, a cell at a time so no slice is long.
 * Cells near the flame go every time round; further ones every fourth, and past 20 m every sixteenth. */
static void
_bounce_slice(const vec_t *light, reach_t *lit)
{
    static uint32_t b = 0, cell = 0, phase = 0, pass = 0;
    for (uint32_t tries = 0; tries < 24; tries++) {
        const chunk_t * const h = &_chunk[b];
        if (!h->ix || cell >= h->cells) {
            cell = 0;
            if (++b < CV_BLOCKS) continue;
            b = 0;
            if (++phase == 2) { phase = 0; pass++; _sweeps++; }
            continue;
        }
        const cell_t * const c = (const cell_t *)h->cell + cell;
        const vec_t l = _local(h, light);
        const int32_t x = (l.x - c->x) >> 4, y = (l.y - c->y) >> 4, z = (l.z - c->z) >> 4, reach = (10 * 1024 + c->r) >> 4;
        if (x * x + y * y + z * z > reach * reach && ((pass + cell) & (x * x + y * y + z * z > 1280 * 1280 ? 15 : 3))) { cell++; continue; }
        const uint32_t end = c->q0 + c->qn;
        static uint32_t part = 0;
        if (phase == 0) {
            if (part >= c->qn) part = 0;
            const uint32_t from = c->q0 + part, to = _shadows && from + 20 < end ? from + 10 : end;
            const int16_t *p = &h->cen[from * 3], *n = &h->nrm[from * 3];
            for (uint32_t q = from; q < to; q++, p += 3, n += 3) {
                uint32_t e = _arrow(n[0], n[1], n[2], l.x - p[0], l.y - p[1], l.z - p[2]);
                if (e > 32767) e = 32767;
                if (_shadows && e > FAINT) e = e * _lit_at(lit, light, p[0] + h->ix->org[0], p[2] + h->ix->org[2]) >> 8;
                e += (uint32_t)_indirect[h->patch0 + q];
                _out[h->patch0 + q] = (int16_t)(e > 32767 ? 32767 : e);
            }
            part += 20;
            if (to < end) return;
            part = 0;
        } else {
            static uint32_t most = 0;
            const uint32_t from = c->q0 + part, to = from + 10 < end ? from + 10 : end;
            const uint16_t *lp = &h->lpatch[h->lstart[from]];
            const int16_t *lw = &h->lweight[h->lstart[from]];
            if (part == 0) most = 0;
            for (uint32_t q = from; q < to; q++) {
                int32_t acc = 0;                /* weights sum to under 1, so this can't overflow */
                for (uint32_t k = (uint32_t)(h->lstart[q + 1] - h->lstart[q]); k > 0; k--) acc += (int32_t)*lw++ * _out[*lp++];
                const uint32_t e = (uint32_t)(acc << 1) >> 16;
                if (e > most) most = e;
                _indirect[h->patch0 + q] = (int16_t)e;
            }
            part += 10;
            if (to < end) return;
            part = 0;
            _glow[b][cell] = (uint16_t)most;
        }
        cell++;
        return;
    }
}

/* Chunks that have come or gone: their light starts from nothing, and links to one that's gone find it dark. */
static void
_slave_chunks(void)
{
    static const cv_index *had[CV_BLOCKS];
    for (uint32_t k = 0; k < 2; k++)
        for (uint32_t b = 0; b < CV_BLOCKS; b++) {
            const cv_index * const is = _chunk[b].ix, * const x = k ? is : had[b];
            if (is == had[b]) continue;
            if (x) for (uint32_t p = x->slot * CV_SLOT, q = x->quads; q > 0; q--, p++) _out[p] = _indirect[p] = 0;
            for (uint32_t c = 0; c < 32; c++) _glow[b][c] = 0;
            if (k) had[b] = is;
        }
}

static void
_slave_entry(void)
{
    vec_t light = { 0, 0, 0 };
    static reach_t reach;                       /* its own: the light it's working from is a frame behind */
    cpu_frt_init(CPU_FRT_CLOCK_DIV_128);
    _slave_up = 1;
    while (true) {
        const uint32_t job = _go;
        if (job != _gone) {
            FRESH();                    /* what the master wrote since */
            const uint16_t t = cpu_frt_count_get();
            light = _light;
            reach.stamp++;
            _slave_chunks();
#ifndef ONE_CPU
            _build(1);
#endif
            _t_slave = (uint16_t)(cpu_frt_count_get() - t);
            SETTLE();
            _gone = job;
        } else _bounce_slice(&light, &reach);
    }
}

/* ------------------------------------------------------------------ the arms */

/* Everything about a pose was worked out beforehand (tools/arms/export_arms.py): where its corners are on the screen,
 * how they're lit, what to draw and in what order. So this only slides from one pose to the next. */
static struct { uint32_t a, b; int32_t part, rest; bool held, arrow; } _arm;    /* between poses a and b (Q8); that far from resting (Q8); the light's in his hand; there's an arrow in it */
static uint32_t _narms = FIRST;

static void
_arm_set(uint32_t clip, uint32_t n, int32_t t)
{
    const ar_pose_t * const p = &ar_pose[clip];
    uint32_t i = 0;
    while (i + 1 < n && p[i + 1].t <= t) i++;
    _arm.a = _arm.b = clip + i;
    _arm.part = 0;
    if (i + 1 < n && t > p[i].t) { _arm.b++; _arm.part = (t - p[i].t) * 256 / (p[i + 1].t - p[i].t); }
    _arm.rest = 256;
}

/* a brightness as the eye takes it: x^(1/2.2), Q8 */
static uint32_t
_as_seen(uint32_t x)
{
    static const uint16_t g[26] = { 0, 73, 99, 120, 136, 151, 164, 176, 187, 197, 207, 216, 225, 233, 241, 249, 256, 263, 270, 277, 283, 290, 296, 302, 308, 314 };
    if (x > 399) x = 399;
    return g[x >> 4] + ((g[(x >> 4) + 1] - g[x >> 4]) * (x & 15) >> 4);
}

static inline __always_inline uint32_t
_overlay(uint16_t pmod, const int16_t *xy, uint32_t t0, uint32_t t1)
{
    const uint32_t i = _narms++;
    vdp1_cmdt_t * const m = &_cmdts[i];
    m->cmd_ctrl = _w_poly;
    m->cmd_link = (uint16_t)(_narms << 2);
    m->cmd_pmod = pmod;
    m->cmd_colr = RGB1555(1, 16, 16, 16).raw;           /* gouraud's 16 is neutral: the tables are the colours */
    for (uint32_t k = 0; k < 8; k++) (&m->cmd_xa)[k] = xy[k];
    m->cmd_grda = (uint16_t)(_grd0 + i);
    _gt[i][0] = t0; _gt[i][1] = t1;
    return i;
}

#define C(r, g, b) (0x8000U | (b) << 10 | (g) << 5 | (r))

/* The flame: puffs of it, left behind in the cave where they were made, rising and shrinking. So it stands up when
 * you're still, leans and streams when you move, and is a streak behind an arrow. Every puff is drawn three times,
 * smaller each time: all the orange, then all the yellow over that, then all the white. */
#define PUFFS 8
#define SPARKS 10
typedef struct { vec_t p; int32_t dx, dz; } puff_t;
static puff_t _puff[PUFFS];             /* newest first */
static uint32_t _npuff;
static struct { vec_t p, v; int32_t left; } _spark[SPARKS];
static uint32_t _dice = 1;
static uint16_t _w_sprite, _w_disc, _w_line, _lut_disc, _tex_disc;

static int32_t
_rand(int32_t most)                     /* -most to most */
{
    _dice = _dice * 1103515245 + 12345;
    return (int32_t)(((_dice >> 16 & 1023) * (uint32_t)(2 * most + 1)) >> 10) - most;
}

/* `at`: the arrow's head. held: the flame mostly comes along with it, or walking would put it in your face. */
static void
_flame_move(vec_t at, bool held, int32_t dt)
{
    static vec_t was;
    const int32_t with = held ? 190 : 90;
    const int32_t x = (at.x - was.x) * with >> 8, y = (at.y - was.y) * with >> 8, z = (at.z - was.z) * with >> 8;
    const int32_t jump = (at.x - was.x < 0 ? was.x - at.x : at.x - was.x) + (at.z - was.z < 0 ? was.z - at.z : at.z - was.z);
    was = at;
    if (jump > 3000) _npuff = 0;                                /* it's a new one */
    if (dt) {
        if (_npuff < PUFFS) _npuff++;
        for (uint32_t i = _npuff - 1; i > 0; i--) {
            _puff[i] = _puff[i - 1];
            puff_t * const u = &_puff[i];
            u->p.x += x + u->dx; u->p.y += y + 12 * dt; u->p.z += z + u->dz;
        }
        static int32_t lean[2];                                 /* it wanders, all together, and each puff a little on its own */
        for (uint32_t i = 0; i < 2; i++) lean[i] = (lean[i] * 7 >> 3) + _rand(12);
        _puff[0] = (puff_t){ at, (lean[0] >> 3) + _rand(1), (lean[1] >> 3) + _rand(1) };
        for (uint32_t i = 0; i < SPARKS; i++) {
            if (_spark[i].left <= 0) continue;
            _spark[i].left -= dt;
            _spark[i].p.x += _spark[i].v.x * dt; _spark[i].p.y += _spark[i].v.y * dt; _spark[i].p.z += _spark[i].v.z * dt;
            _spark[i].v.y -= 3 * dt;
        }
    }
}

/* it's hit something: bits of it fly back */
static void
_flame_burst(void)
{
    for (uint32_t i = 0; i < SPARKS; i++) {
        _spark[i].p = _light;
        _spark[i].v = (vec_t){ _rand(40) - _vel.x / 12, _rand(36) + 24 - _vel.y / 12, _rand(40) - _vel.z / 12 };
        _spark[i].left = 15 + _rand(8);
    }
}

static void
_disc(int32_t x, int32_t y, int32_t r, uint32_t colour)
{
    const int16_t v[8] = { (int16_t)(x - r), (int16_t)(y - r), (int16_t)(x + r), (int16_t)(y - r), (int16_t)(x + r), (int16_t)(y + r), (int16_t)(x - r), (int16_t)(y + r) };
    vdp1_cmdt_t * const m = &_cmdts[_overlay(_w_disc, v, colour << 16 | colour, colour << 16 | colour)];
    m->cmd_ctrl = _w_sprite;
    m->cmd_colr = _lut_disc;
    m->cmd_srca = _tex_disc;
    m->cmd_size = 16 >> 3 << 8 | 16;
}

static void
_flame_draw(void)
{
    static const uint8_t size[PUFFS] = { 196, 240, 244, 220, 184, 142, 98, 52 };       /* of 41 thousandths of a metre */
    static const uint16_t colour[3][PUFFS] = {
        { C(31, 15, 2), C(31, 15, 2), C(31, 14, 2), C(31, 13, 1), C(31, 12, 1), C(30, 11, 1), C(28, 9, 0), C(25, 7, 0) },
        { C(31, 27, 10), C(31, 27, 10), C(31, 27, 9), C(31, 25, 7), C(31, 24, 6), C(31, 22, 4), C(31, 19, 3), 0 },
        { C(31, 31, 28), C(31, 31, 28), C(31, 31, 27), C(31, 31, 25), C(31, 31, 22), C(31, 30, 18), 0, 0 } };
    static const uint8_t part[3] = { 255, 208, 164 };
    struct { int32_t x, y, r; } o[PUFFS];
    uint32_t n = 0;
    const uint32_t big = (_bright > 280 ? 280 : _bright) + 40;
    for (; n < _npuff; n++) {
        const vec_t * const p = &_puff[n].p;
        const int32_t x = p->x - _cam.x, y = p->y - _cam.y, z = p->z - _cam.z;
        vert_t v = { .x = _seen_as(0, x, y, z), .y = _seen_as(1, x, y, z), .z = _seen_as(2, x, y, z) };
        if (v.z < NEAR_Z + 60) break;
        _vert_finish(&v);
        const int32_t r = (int32_t)((42 * FOCAL_X * 4 / v.z) * ((size[n] * big) >> 8) >> 8);      /* Q2 pixels */
        o[n].x = v.sx; o[n].y = v.sy; o[n].r = r > 160 ? 160 : r;
    }
    for (uint32_t k = 0; k < 3; k++)
        for (uint32_t i = n; i-- > 0; ) {
            const uint32_t c = colour[k][i];
            if (!c) continue;
            int32_t r = (o[i].r * part[k] >> 8) + 2;
            r >>= 2;
            if (r < 1) { if (i > 0 || k == 1) continue; r = 1; }
            if (i + 1 < n && colour[k][i + 1]) {                /* joined to the one before, if it's been left behind */
                const int32_t dx = o[i + 1].x - o[i].x, dy = o[i + 1].y - o[i].y, ax = dx < 0 ? -dx : dx, ay = dy < 0 ? -dy : dy, l = ax > ay ? ax + ay / 2 : ay + ax / 2;
                if (l > r / 3 + 1) {
                    const int32_t q = (o[i + 1].r * part[k] >> 10);
                    const int16_t v[8] = { (int16_t)(o[i].x - dy * r / l), (int16_t)(o[i].y + dx * r / l), (int16_t)(o[i].x + dy * r / l), (int16_t)(o[i].y - dx * r / l),
                                           (int16_t)(o[i + 1].x + dy * q / l), (int16_t)(o[i + 1].y - dx * q / l), (int16_t)(o[i + 1].x - dy * q / l), (int16_t)(o[i + 1].y + dx * q / l) };
                    _overlay(_w_shade, v, c << 16 | c, (uint32_t)colour[k][i + 1] << 16 | colour[k][i + 1]);
                }
            }
            _disc(o[i].x, o[i].y, r, c);
        }
}

static void
_sparks_draw(void)
{
    for (uint32_t i = 0; i < SPARKS; i++) {
        if (_spark[i].left <= 0) continue;
        const int32_t x = _spark[i].p.x - _cam.x, y = _spark[i].p.y - _cam.y, z = _spark[i].p.z - _cam.z;
        vert_t v = { .x = _seen_as(0, x, y, z), .y = _seen_as(1, x, y, z), .z = _seen_as(2, x, y, z) };
        if (v.z < NEAR_Z) continue;
        _vert_finish(&v);
        _disc(v.sx, v.sy, v.z < 3072 ? 2 : 1, _spark[i].left > 11 ? C(31, 28, 14) : _spark[i].left > 5 ? C(31, 16, 3) : C(20, 6, 0));
    }
}

static void
_arms(void)
{
    _narms = FIRST;
    /* behind a pillar, or round a bend? The flame's drawn last, so it has to be asked */
    const bool seen = !_shadows || cv_clear(&_world, _world.here, _cam, _light) > 60;
    if (seen && _light_cam.z >= NEAR_Z) {
        vert_t f = { .x = _light_cam.x, .y = _light_cam.y, .z = _light_cam.z };
        _vert_finish(&f);
        if (_bright > 0 && !_arm.held) {                        /* the arrow behind it, in flight */
            const int32_t bx = _vel.x * 686 / _speed, by = _vel.y * 686 / _speed, bz = _vel.z * 686 / _speed;
            vert_t e = { .x = f.x - _seen_as(0, bx, by, bz), .y = f.y - _seen_as(1, bx, by, bz), .z = f.z - _seen_as(2, bx, by, bz) };
            if (e.z < NEAR_Z) {
                const int32_t k = ((f.z - NEAR_Z) << 8) / (f.z - e.z);
                e.x = f.x + ((e.x - f.x) * k >> 8); e.y = f.y + ((e.y - f.y) * k >> 8); e.z = NEAR_Z;
            }
            _vert_finish(&e);
            const int32_t w = 1200 / e.z;                       /* half its width */
            const int16_t v[8] = { f.sx, f.sy, f.sx, f.sy, (int16_t)(e.sx + w), e.sy, (int16_t)(e.sx - w), e.sy };
            _overlay(_w_shade, v, C(26, 14, 5) << 16 | C(26, 14, 5), C(9, 4, 1) << 16 | C(9, 4, 1));
        }
        _sparks_draw();
    }
    if (seen && _bright > 0) _flame_draw();

    /* how bright: with the flame, and once it's shot, with how far off it is. They go as black as the cave does. */
    uint32_t bright = _as_seen(_bright);
    if (!_arm.held) {
        const int32_t x = _light_cam.x >> 4, y = _light_cam.y >> 4, z = _light_cam.z >> 4;
        uint32_t d2 = (uint32_t)(x * x + y * y + z * z), d = 0;                 /* 64ths of a metre, to quarters */
        while (d < 96 && (d + 1) * (d + 1) * 256 <= d2) d++;
        bright = bright * ar_far[d] >> 8;
        uint32_t glow = 0;                                      /* and what's still bouncing about in here */
        for (uint32_t i = 0; i < _chunk[_world.here].cells; i++) if (_glow[_world.here][i] > glow) glow = _glow[_world.here][i];
        glow = _as_seen(glow >> 5 > 128 ? 128 : glow >> 5);
        if (glow > bright) bright = glow;
        if (bright < 6) return;
    }
    static struct { int16_t x, y; uint32_t s; } o[AR_VERTS];
    const ar_vert_t *a = ar_vert[_arm.a], *b = ar_vert[_arm.b], *r = ar_vert[AR_DRAW];
    const int32_t part = _arm.part, rest = _arm.rest;
    const bool held = _arm.held;
    for (uint32_t i = 0; i < AR_VERTS; i++, a++, b++, r++) {
        int32_t x = a->x, y = a->y, l = held ? a->held : a->ahead;
        if (part) {
            x += (b->x - x) * part >> 8; y += (b->y - y) * part >> 8;
            l += ((held ? b->held : b->ahead) - l) * part >> 8;
        }
        if (rest < 256) { x = r->x + ((x - r->x) * rest >> 8); y = r->y + ((y - r->y) * rest >> 8); }
        o[i].x = (int16_t)x; o[i].y = (int16_t)y;
        const uint32_t s = (uint32_t)l * bright >> 10;
        o[i].s = s > 63 ? 63 : s;
    }
    const ar_pose_t * const p = &ar_pose[rest < 128 ? AR_DRAW : part < 128 ? _arm.a : _arm.b];
    const uint8_t *q = &ar_order[p->first];
    for (uint32_t n = p->n; n > 0; n--, q++) {
        if (*q >= AR_ARROW_Q && !_arm.arrow) continue;
        if (_narms >= ARMS_END) break;
        const uint16_t * const k = ar_quad[*q], * const c = ar_paint[ar_mat[*q]];
        const int16_t v[8] = { o[k[0]].x, o[k[0]].y, o[k[1]].x, o[k[1]].y, o[k[2]].x, o[k[2]].y, o[k[3]].x, o[k[3]].y };
        _overlay(_w_shade, v, (uint32_t)c[o[k[0]].s] << 16 | c[o[k[1]].s], (uint32_t)c[o[k[2]].s] << 16 | c[o[k[3]].s]);
    }
}

/* Both halves of a job. Returns how long the master waited. */
static uint32_t
_do_job(void)
{
    const uint32_t job = _go + 1;
    const uint16_t t0 = cpu_frt_count_get();
    SETTLE();
    _go = job;
    _build(0);
#ifndef NO_HANDS
    _arms();
    _hint_draw();
#endif
#ifdef ONE_CPU
    _build(1);
#endif
    const uint16_t t = cpu_frt_count_get();
    while (_gone != job) for (volatile uint32_t i = 0; i < 8; i++) { }
    FRESH();                            /* what the slave wrote */
#if !defined ONE_CPU && !defined EVEN
    /* share the work out better next time, unless it's near enough or nothing's moved: then who draws what mustn't change,
     * or edges two quads share would flicker */
    static int32_t was[3], still = 0;
    if (was[0] == _cam.x && was[1] == _cam.z && was[2] == _view[2][0] + _view[2][1]) still++; else still = 0;
    was[0] = _cam.x; was[1] = _cam.z; was[2] = _view[2][0] + _view[2][1];
    const int32_t mine = (uint16_t)(t - t0), its = _t_slave, more = mine - its;
    const int32_t off = more < 0 ? -more : more;
    if (off > (still < 20 ? 200 : 600) && still < 150) {        /* a millisecond; or three, when cells are still arriving */
        const int32_t to = (int32_t)_share + more * 320 / (mine + its);
        _share = (uint32_t)(to < 200 ? 200 : to > 860 ? 860 : to);
    }
#endif
    return (uint16_t)(cpu_frt_count_get() - t);
}

/* Join the buckets far to near, then the flame, the arrow and the arms on top. */
static void
_finish(void)
{
    uint16_t *link = &_cmdts[FIRST - 1].cmd_link;
    for (int32_t b = NBUCKETS - 1; b >= 0; b--)
        for (uint32_t k = 0; k < 2; k++) {
            if (_half[k].head[b] == NO_CMD) continue;
            *link = (uint16_t)(_half[k].head[b] << 2);
            link = &_cmdts[_half[k].tail[b]].cmd_link;
        }
    _ncmd = _half[0].next > _half[1].next ? _half[0].next : _half[1].next;
    if (_narms > FIRST) {                                       /* then the arms, over everything */
        *link = FIRST << 2;
        link = &_cmdts[_narms - 1].cmd_link;
    }
    *link = (uint16_t)(_ncmd << 2);
    memset(&_cmdts[_ncmd], 0, sizeof(vdp1_cmdt_t));
    vdp1_cmdt_end_set(&_cmdts[_ncmd++]);
    _list.count = (uint16_t)_ncmd;
}

/* The rock's colours, with black as black or as blue. The back screen is behind everything not drawn. */
static void
_colours_set(bool blue)
{
    const uint16_t black = blue ? 0x8000 | 31 << 10 | 8 << 5 : 0x8000;
    volatile uint16_t * const cram = (volatile uint16_t *)VDP2_CRAM(0);
    for (uint32_t i = 0; i < CV_CRAM; i++) cram[CRAM_ROCK + i] = cv_cram[i] == 0x8000 ? black : cv_cram[i];
    cram[BLACK] = black;
    *(volatile uint16_t *)VDP2_VRAM_ADDR(3, 0x01FFFE) = black;
}

#define TEX_DISC ((CV_TEX_BYTES + 31) & ~31)            /* after the rock: a disc, then the map's prompt */

static void
_video_init(void)
{
    static const int16_vec2_t clip = INT16_VEC2_INITIALIZER(319, 223);
    static const int16_vec2_t local = INT16_VEC2_INITIALIZER(0, 0);

    /* draw only once a list has fully arrived (see saturn/boot) */
    vdp1_sync_interval_set(-1);
    vdp1_vram_partitions_set(MAX_CMDS + 8, TEX_DISC + 128 + 512, MAX_CMDS + 4, 4);
    vdp1_vram_partitions_get(&_vram);
    memcpy((void *)_vram.texture_base, cv_tex, CV_TEX_BYTES);
    _tex0 = (uint16_t)(((uintptr_t)_vram.texture_base >> 3) & 0xFFFF);
    /* a texel's 16 colours at the middle brightness, for each material: the low 5 bits are the brightness, the next 4
     * the colour, so gouraud's "red" slides a pixel between darkened palettes */
    _lut0 = (uint16_t)(((uintptr_t)_vram.clut_base >> 3) & 0xFFFF);
    _grd0 = (uint16_t)((((uintptr_t)&_vram.gouraud_base[4]) >> 3) & 0xFFFF);
    volatile uint16_t * const lut = (volatile uint16_t *)_vram.clut_base;
    for (uint32_t i = 0; i < 32; i++) lut[i] = (uint16_t)(CRAM_ROCK + i * 32 + 16);
    for (uint32_t i = 32; i < 48; i++) lut[i] = C(16, 16, 16);                          /* gouraud makes it any colour */
    _lut_disc = (uint16_t)(_lut0 + 8);
    volatile uint16_t * const disc = (volatile uint16_t *)((uintptr_t)_vram.texture_base + TEX_DISC);
    for (int32_t y = 0; y < 16; y++)
        for (int32_t w = 0; w < 4; w++) {
            uint32_t v = 0;
            for (int32_t x = w * 4; x < w * 4 + 4; x++) v = v << 4 | ((2 * x - 15) * (2 * x - 15) + (2 * y - 15) * (2 * y - 15) < 250);
            disc[y * 4 + w] = (uint16_t)v;
        }
    _tex_disc = (uint16_t)(_tex0 + (TEX_DISC >> 3));
    /* the prompt: "A" in a ring, then "MAP", 64 x 16 */
    static const char * const font[4] = { ".###.#...##...#######...##...#", "#...###.###.#.##...##...##...#", ".###.#...##...#######...##...#", "####.#...##...#####.#....#...." };
    volatile uint16_t * const hint = disc + 64;
    for (uint32_t i = 0; i < 256; i++) hint[i] = 0;
    #define DOT(x, y) hint[(y) * 16 + ((x) >> 2)] = (uint16_t)(hint[(y) * 16 + ((x) >> 2)] | 1 << (12 - 4 * ((x) & 3)))
    for (int32_t y = 0; y < 16; y++)
        for (int32_t x = 0; x < 16; x++) { const int32_t d = (2 * x - 15) * (2 * x - 15) + (2 * y - 15) * (2 * y - 15); if (d < 240 && d > 160) DOT(x, y); }
    for (int32_t k = 0; k < 4; k++)
        for (int32_t y = 0; y < 6; y++)
            for (int32_t x = 0; x < 5; x++) if (font[k][y * 5 + x] == '#') DOT((k ? 15 + k * 8 : 5) + x, y + 5);

    vdp2_sync();                    /* sends the registers; after this only the text needs it */
    vdp2_sync_wait();

    memset(_cmdts, 0, sizeof(_cmdts));
    vdp1_cmdt_system_clip_coord_set(&_cmdts[0]);
    vdp1_cmdt_vtx_system_clip_coord_set(&_cmdts[0], clip);
    vdp1_cmdt_local_coord_set(&_cmdts[1]);
    vdp1_cmdt_vtx_local_coord_set(&_cmdts[1], local);
#ifndef NO_WIPE
    /* so the lines it misses are painted clear first, or old quads stay wherever nothing covers them */
    static const int16_vec2_t wipe[4] = {
        INT16_VEC2_INITIALIZER(0, WIPE_Y), INT16_VEC2_INITIALIZER(319, WIPE_Y), INT16_VEC2_INITIALIZER(319, 223), INT16_VEC2_INITIALIZER(0, 223)
    };
    static const vdp1_cmdt_draw_mode_t clear = { .trans_pixel_disable = 1, .end_code_disable = 1 };
    vdp1_cmdt_polygon_set(&_cmdts[2]);
    vdp1_cmdt_draw_mode_set(&_cmdts[2], clear);
    vdp1_cmdt_vtx_set(&_cmdts[2], wipe);                /* colour 0: the VDP2 sees no sprite there */
#endif
    vdp1_cmdt_link_type_set(&_cmdts[FIRST - 1], VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);

    /* the words every rock quad shares: every index is a colour (no transparent 0, no end codes) */
    static const vdp1_cmdt_draw_mode_t mode = {
        .cc_mode = 4, .color_mode = VDP1_CMDT_CM_CLUT_16, .trans_pixel_disable = 1, .end_code_disable = 1
    };
    vdp1_cmdt_t t;
    memset(&t, 0, sizeof(t));
    vdp1_cmdt_distorted_sprite_set(&t);
    vdp1_cmdt_draw_mode_set(&t, mode);
    vdp1_cmdt_link_type_set(&t, VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);
    _w_ctrl = t.cmd_ctrl;
    _w_pmod = t.cmd_pmod;
    static const vdp1_cmdt_draw_mode_t flat = { .trans_pixel_disable = 1, .end_code_disable = 1 };
    memset(&t, 0, sizeof(t));
    vdp1_cmdt_polygon_set(&t);
    vdp1_cmdt_draw_mode_set(&t, flat);
    vdp1_cmdt_link_type_set(&t, VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);
    _w_poly = t.cmd_ctrl;
    _w_flat = t.cmd_pmod;
    static const vdp1_cmdt_draw_mode_t shade = { .cc_mode = 4 };
    vdp1_cmdt_draw_mode_set(&t, shade);
    _w_shade = t.cmd_pmod;
    static const vdp1_cmdt_draw_mode_t disc_mode = { .cc_mode = 4, .color_mode = VDP1_CMDT_CM_CLUT_16, .end_code_disable = 1 };
    memset(&t, 0, sizeof(t));
    vdp1_cmdt_distorted_sprite_set(&t);
    vdp1_cmdt_draw_mode_set(&t, disc_mode);
    vdp1_cmdt_link_type_set(&t, VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);
    _w_sprite = t.cmd_ctrl;
    _w_disc = t.cmd_pmod;
    memset(&t, 0, sizeof(t));
    vdp1_cmdt_line_set(&t);
    vdp1_cmdt_link_type_set(&t, VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);
    _w_line = t.cmd_ctrl;
}

/* ------------------------------------------------------------------ the map */

/* The outline of the floor, drawn as it's been lit: a piece goes on once the flame, in the bow or in the air, has had a
 * clear line to it. A few are tried each frame. */
#define MAP_REACH (11 * 64)
static uint8_t _mapped[MAP_LINES];
static uint32_t _nmapped;

static uint32_t                         /* how many are new */
_map_light(uint32_t rays)
{
    static uint32_t at = 0;
    const int32_t x = _light.x >> 4, y = _light.y >> 4, z = _light.z >> 4;
    uint32_t n = 0;
    for (uint32_t i = 0; i < 48 && rays > 0; i++) {
        if (++at >= MAP_LINES) at = 0;
        if (_mapped[at]) continue;
        const map_line_t * const m = &map_line[at];
        const int32_t dx = m->x - x, dz = m->z - z, dy = m->y - y;
        if (dx > MAP_REACH || dx < -MAP_REACH || dz > MAP_REACH || dz < -MAP_REACH || dx * dx + dy * dy + dz * dz > MAP_REACH * MAP_REACH) continue;
        rays--;
        if (cv_clear(&_world, _world.here, (vec_t){ m->x << 4, m->y << 4, m->z << 4 }, _light) < 128) continue;
        _mapped[at] = 1;
        n++;
    }
    _nmapped += n;
    return n;
}

/* North up, as big as fits all that's been found, up to 7 pixels a metre; (mx, mz) is how far it's been slid (64ths of a
 * metre). Ground higher than you is paler, lower is redder. */
static void
_map_draw(int32_t mx, int32_t mz, vec_t you, int32_t yaw, uint32_t tick)
{
    uint32_t n = FIRST;
    int32_t x0 = you.x >> 4, x1 = x0, z0 = you.z >> 4, z1 = z0;
    for (uint32_t i = 0; i < MAP_LINES; i++) {
        if (!_mapped[i]) continue;
        const map_line_t * const m = &map_line[i];
        if (m->x0 < x0) x0 = m->x0;
        if (m->x0 > x1) x1 = m->x0;
        if (m->z0 < z0) z0 = m->z0;
        if (m->z0 > z1) z1 = m->z0;
    }
    const int32_t x = (x0 + x1) / 2 + mx, z = (z0 + z1) / 2 + mz;
    int32_t scale = 280 * 4096 / (x1 - x0 + 64);                /* Q12 pixels a 64th */
    const int32_t tall = 187 * 4096 / (z1 - z0 + 64);           /* and pixels are taller than wide */
    if (tall < scale) scale = tall;
    if (scale > 448) scale = 448;
    if (scale < 128) scale = 128;
    const int32_t down = scale * 15 >> 4;
    #define MX(a) (CX + (((a) - x) * scale >> 12))
    #define MY(a) (CY - (((a) - z) * down >> 12))
    #define LINE(xa, ya, xb, yb, c) do { vdp1_cmdt_t * const o = &_cmdts[n++]; o->cmd_ctrl = _w_line; o->cmd_pmod = _w_flat; o->cmd_colr = (c); \
        o->cmd_xa = (int16_t)(xa); o->cmd_ya = (int16_t)(ya); o->cmd_xb = (int16_t)(xb); o->cmd_yb = (int16_t)(yb); o->cmd_link = (uint16_t)(n << 2); } while (0)
    for (uint32_t i = 0; i < MAP_LINES; i++) {
        if (!_mapped[i]) continue;
        const map_line_t * const m = &map_line[i];
        const int32_t xa = MX(m->x0), ya = MY(m->z0), xb = MX(m->x1), yb = MY(m->z1);
        if ((xa < 0 && xb < 0) || (xa > 319 && xb > 319) || (ya < 0 && yb < 0) || (ya > 223 && yb > 223)) continue;
        int32_t h = ((m->y - (you.y >> 4)) >> 6) + 8;           /* metres above or below you */
        h = h < 0 ? 0 : h > 15 ? 15 : h;
        const int32_t pale = h > 8 ? (h - 8) * 2 : 0, deep = h < 8 ? 8 - h : 0;
        LINE(xa, ya, xb, yb, m->drop ? C(10, 17, 31) : C(31 - deep, 19 + pale / 2 - deep * 2, 7 + pale));
    }
    const int32_t px = MX(you.x >> 4), py = MY(you.z >> 4), s = _sin(yaw), c = _cos(yaw);
    #define AT_X(r, f) (px + (((r) * c + (f) * s) >> 14))
    #define AT_Y(r, f) (py - (((f) * c - (r) * s) >> 14))
    const uint16_t w = tick & 16 ? C(31, 31, 28) : C(31, 24, 10);
    LINE(AT_X(0, 7), AT_Y(0, 7), AT_X(4, -5), AT_Y(4, -5), w);
    LINE(AT_X(4, -5), AT_Y(4, -5), AT_X(0, -2), AT_Y(0, -2), w);
    LINE(AT_X(0, -2), AT_Y(0, -2), AT_X(-4, -5), AT_Y(-4, -5), w);
    LINE(AT_X(-4, -5), AT_Y(-4, -5), AT_X(0, 7), AT_Y(0, 7), w);
    _cmdts[FIRST - 1].cmd_link = FIRST << 2;
    memset(&_cmdts[n], 0, sizeof(vdp1_cmdt_t));
    vdp1_cmdt_end_set(&_cmdts[n++]);
    _ncmd = n;
    _list.count = (uint16_t)n;
}

/* (A) MAP, bottom right, over everything */
static uint32_t _hint;                  /* how bright, of 31 */
static void
_hint_draw(void)
{
    if (!_hint || _narms >= ARMS_END) return;
    const uint32_t c = C(_hint, _hint * 26 >> 5, _hint * 16 >> 5);
    static const int16_t v[8] = { 240, 196, 303, 196, 303, 211, 240, 211 };
    vdp1_cmdt_t * const m = &_cmdts[_overlay(_w_disc, v, c << 16 | c, c << 16 | c)];
    m->cmd_ctrl = _w_sprite;
    m->cmd_colr = _lut_disc;
    m->cmd_srca = (uint16_t)(_tex_disc + 16);
    m->cmd_size = 64 >> 3 << 8 | 16;
}

/* ------------------------------------------------------------------ the arrow */

enum { HELD, FLYING, OUT, LIGHTING };
#define HURRY 3                 /* he's this much quicker finding a new arrow once the last one's out: there's next to no dark */
#define STRIKE_TIME 36          /* from the spark to its being on the string, in the animation's time: it's played half as fast again */

/* The draw: quick at first, then slower and slower (the same curve as the animation: 1 - e^-3.6t). In 1/60 s. */
#define DRAW_TIME MO_DRAW
#define SLOWEST 119             /* 7 m/s for a tap, and 30 at full draw (Q10 a sixtieth) */
#define FASTEST 512
static int32_t
_drawn_to(int32_t t)
{
    static const int16_t e[17] = { 0, 53, 95, 129, 156, 178, 195, 209, 220, 228, 235, 241, 246, 249, 252, 254, 256 };
    const int32_t x = t * 4096 / DRAW_TIME, i = x >> 8;
    return i >= 16 ? 256 : e[i] + ((e[i + 1] - e[i]) * (x & 255) >> 8);
}

/* ------------------------------------------------------------------ the controls */

#define LOOK_MOST 740           /* 65 degrees up or down */

typedef struct { uint16_t walk, back, left, right, up, down, turn_l, turn_r, draw, roll; const char *help, *name; } scheme_t;
#define D(b) PERIPHERAL_DIGITAL_##b
#define SCHEMES 3
static const scheme_t _scheme[SCHEMES] = {
    { D(Z), D(B), D(Y), D(C), D(DOWN), D(UP), D(LEFT), D(RIGHT), D(R), D(L),
      "   D-pad   look (up is down)\n   Z B     walk forward, back\n   Y C     step left, right\n   R       draw, let go to shoot\n   L       roll to face behind\n   A       map\n", "MODERN" },
    { D(Z), D(B), D(Y), D(C), D(UP), D(DOWN), D(LEFT), D(RIGHT), D(R), D(L),
      "   D-pad   look (up is up)\n   Z B     walk forward, back\n   Y C     step left, right\n   R       draw, let go to shoot\n   L       roll to face behind\n   A       map\n", "DECAFFEINATED" },
    { D(UP), D(DOWN), D(L), D(R), 0, 0, D(LEFT), D(RIGHT), D(C), D(B),
      "   D-pad   walk and turn\n   L R     step left, right\n   C       draw, let go to shoot\n   B       roll to face behind\n   A       map\n", "RETRO" }
};

static void
_menu_show(uint32_t at, uint32_t scheme, bool hud, bool blue)
{
    #define ROW(i) (at == (i) ? '>' : ' ')
    dbgio_printf("\x1b[H\x1b[2J\n\n   PAUSED\n\n %c controls  %s\n\n", ROW(0), _scheme[scheme].name);
    dbgio_printf("%s", _scheme[scheme].help);
    dbgio_printf("\n %c text      %s\n %c detail    %lu\n %c black     %s\n %c survey\n\n   left and right change it\n   START to go back\n",
                 ROW(1), hud ? "ON" : "OFF", ROW(2), _detail, ROW(3), blue ? "BLUE" : "BLACK", ROW(4));
    dbgio_flush();
    vdp2_sync();
}

/* ------------------------------------------------------------------ chunks coming and going */

static int32_t _reading = -1;           /* the block being read into */
static const cv_index *_reading_ix;
static uint32_t _t_let_go[CV_BLOCKS], _frame;
static uint32_t _goal = 0;             /* the chunk to be in */

static uint8_t *
_block(uint32_t b)
{
    return b < HIGH ? _high[b] : (uint8_t *)LWRAM(0) + (b - HIGH) * CV_BLOCK;
}

static void
_arrived(uint32_t b, const cv_index *x)
{
    const uint8_t * const p = _block(b);
    const uint32_t * const at = (const uint32_t *)p + 1;
    #define P(i) ((const void *)(p + at[i]))
    _chunk[b] = (chunk_t){
        .cell = P(0), .face = P(1), .vert = P(2), .cen = P(3), .nrm = P(4), .corner = P(5), .spos = P(6),
        .snrm = P(7), .snear = P(8), .lstart = P(9), .lpatch = P(10), .lweight = P(11), .vis = P(12), .spot = P(15),
        .patch0 = (uint32_t)x->slot * CV_SLOT, .shade0 = b * CV_SHADES, .quads = x->quads, .cells = x->cells, .ix = x
    };

    _world.at[b] = (cv_loaded){ x, p };
    _where[x - cv_chunk] = (uint8_t)b;
}

/* Once a frame: let go of what's no longer wanted, and read what is, soonest first. Returns how many are still to come.
 * A block let go of is left alone for two frames: the slave may still be reading it. */
static uint32_t
_stream(void)
{
    const cv_index * const x = &cv_chunk[_goal];
    _frame++;
    if (_reading >= 0) {
        if (disc_poll(SECTORS_A_FRAME) == 0) {
            if (*(const uint32_t *)_block((uint32_t)_reading) == 0x43415645) _arrived((uint32_t)_reading, _reading_ix);
            _reading = -1;
        }
    }
    uint32_t want = 0, first = 255;
    for (uint32_t i = 0; i < x->loads; i++) {
        const uint32_t c = x->load[i];
        if (_where[c] != 255) continue;
        want++;
        if (first == 255 && !(_reading >= 0 && _reading_ix == &cv_chunk[c])) first = c;
    }
    if (_reading >= 0 || first == 255) return want;
    int32_t free = -1;
    for (uint32_t b = 0; b < CV_BLOCKS; b++) {
        if (_chunk[b].ix) {
            bool keep = false;
            const uint32_t c = (uint32_t)(_chunk[b].ix - cv_chunk);
            for (uint32_t i = 0; i < x->loads; i++) keep |= x->load[i] == c;
            if (keep) continue;
            _where[c] = 255;
            _chunk[b].ix = NULL;
            _world.at[b].ix = NULL;
            _t_let_go[b] = _frame;
        } else if (free < 0 && _frame - _t_let_go[b] > 2) free = (int32_t)b;
    }
    if (free < 0) return want;
    _reading = free;
    _reading_ix = &cv_chunk[first];
    *(uint32_t *)_block((uint32_t)free) = 0;
    if (!disc_read(_reading_ix->sector, _block((uint32_t)free), _reading_ix->bytes)) _reading = -1;
    return want;
}

/* Is everything that can be seen from the goal here? (Its own list says what to load; the first are what it touches.) */
static bool
_ready(void)
{
    const cv_index * const x = &cv_chunk[_goal];
    for (uint32_t i = 0; i < x->loads; i++) if (_where[x->load[i]] == 255) return false;
    return true;
}

#ifdef AUTO_WALK
#define WHERE "  slowest %lu"
#define WHERE_IS , slowest
static uint32_t slowest = 99;
#else
#define WHERE
#define WHERE_IS
#endif

int
main(void)
{
    dbgio_init();
    dbgio_dev_default_init(DBGIO_DEV_VDP2_ASYNC);
    dbgio_dev_font_load();
    dbgio_printf("\x1b[H\x1b[2J");
    dbgio_flush();
    _video_init();
#ifdef BLUE
    bool blue = true;
#else
    bool blue = false;
#endif
    _colours_set(blue);

    for (uint32_t q = 0; q < CV_SLOTS * CV_SLOT; q++) _indirect[q] = 0;

    memset(_where, 255, sizeof(_where));
    dbgio_printf("reading the cave...\n");
    dbgio_flush();
    vdp2_sync(); vdp2_sync_wait();
    if (!disc_open("CAVE.DAT", CV_DAT_BYTES)) {
        dbgio_printf("CAVE.DAT isn't on this disc\n");
        dbgio_flush();
        vdp2_sync();
        while (true) { }
    }
    _sweeps = _slave_up = _go = _gone = 0;
    SETTLE();
    cpu_dual_comm_mode_set(CPU_DUAL_ENTRY_ICI);
    cpu_dual_slave_set(_slave_entry);
    while (!_slave_up) {
        cpu_dual_slave_notify();
        for (volatile uint32_t i = 0; i < 2000; i++) { }
    }
    cpu_frt_init(CPU_FRT_CLOCK_DIV_128);                /* 4.77 us a tick */
    scu_ic_ihr_set(SCU_IC_INTERRUPT_SPRITE_END, _sprite_end);
    scu_ic_mask_chg(~SCU_IC_MASK_SPRITE_END, SCU_IC_MASK_NONE);

    smpc_peripheral_digital_t pad;
    memset(&pad, 0, sizeof(pad));
    int32_t yaw = CV_START_YAW, pitch = 0, rolling = 0, drawing = -1, state = HELD, fade = 256;
    int32_t since = 0, after = -1;                      /* into the shot and the new arrow, or the strike; and the roll, till his arms are home */
    cv_walker me = { { CV_START_X, CV_START_Y, CV_START_Z }, 0, true };
    int32_t eye_y = me.p.y, shot_up = 256;
    bool here = false;                                  /* false: waiting for the disc before anything can be shown */
    uint32_t last = _vblanks, t0 = last, s0 = 0, frames = 0;
    uint32_t t_move = 0, t_wait = 0, t_build = 0, t_vdp1 = 0, quads = 0;
    uint16_t was = 0;
    bool hud = true, table = false, paused = false;
    uint32_t item = 0, scheme = 0;
    uint32_t quiet = 0, walked = 0;                     /* since anything new was lit; since the start */
    bool mapping = false, opened = false;
    int32_t map_x = 0, map_z = 0;
#ifdef RETRO
    scheme = 2;
#endif
#ifdef PAUSED
    paused = true;
    _menu_show(0, scheme, true, blue);
#endif
    int32_t sv = -1, keep_yaw = 0;
    vec_t keep_p = me.p;
    uint32_t keep_goal = 0, waiting = 0, most_missing = 0, missing_frames = 0;
    uint32_t keep_detail = DETAIL;
    static survey_t survey[4];
#ifdef SURVEY
    sv = 0;
#endif
#ifdef NO_HUD
    hud = false;
#endif
#ifdef AT
    #define STOP(i) ((vec_t){ cv_tour[(i) * 3], cv_tour[(i) * 3 + 1] + 200, cv_tour[(i) * 3 + 2] })
    me.p = STOP(AT); _goal = cv_tour_chunk[AT];
    for (int32_t a = 0, best = -0x7FFFFFFF; a < 4096; a += 32) {        /* facing the next stop */
        const int32_t d = ((STOP(AT + 1).x - me.p.x) >> 3) * _sin(a) + ((STOP(AT + 1).z - me.p.z) >> 3) * _cos(a);
        if (d > best) { best = d; yaw = a; }
    }
#endif
#ifndef AT
    #define STOP(i) ((vec_t){ cv_tour[(i) * 3], cv_tour[(i) * 3 + 1] + 200, cv_tour[(i) * 3 + 2] })
#endif

    while (true) {
        smpc_peripheral_process();
        smpc_peripheral_digital_port(1, &pad);
        const uint16_t b = pad.pressed.raw, hit = b & ~was;     /* libyaul: "pressed" = down now */
        was = b;
        const uint32_t now = _vblanks;
        int32_t dt = (int32_t)(now - last);
        last = now;
        if (dt < 1) dt = 1;
        if (dt > 6) dt = 6;

        if ((hit & D(START)) && sv < 0 && !table) {
            paused = !paused;
            item = 0;
            drawing = -1;                                       /* or it would go off when you came back */
            if (paused) _menu_show(item, scheme, hud, blue);
            else { dbgio_printf("\x1b[H\x1b[2J"); dbgio_flush(); vdp2_sync(); }
        } else if (paused && hit) {
            const bool on = (hit & (D(LEFT) | D(RIGHT) | D(A) | D(C))) != 0;
            if (hit & D(UP)) item = (item + 4) % 5;
            if (hit & D(DOWN)) item = (item + 1) % 5;
            if (on && item == 0) { scheme = (scheme + (hit & D(LEFT) ? SCHEMES - 1 : 1)) % SCHEMES; pitch = 0; }
            if (on && item == 1) hud = !hud;
            if (on && item == 2) _detail = (_detail + (hit & D(LEFT) ? 3 : 1)) & 3;
            if (on && item == 3) { blue = !blue; _colours_set(blue); }
            if (on && item == 4 && state == HELD && !rolling) {
                paused = false;
                sv = 0; keep_p = me.p; keep_yaw = yaw; keep_detail = _detail; keep_goal = _goal;
                dbgio_printf("\x1b[H\x1b[2J"); dbgio_flush(); vdp2_sync();
            } else _menu_show(item, scheme, hud, blue);
        }
        if ((hit & D(A)) && !paused && !table && sv < 0) {
            mapping = !mapping;
            drawing = -1;
            opened = true;
            quiet = 0;
            map_x = map_z = 0;
            dbgio_printf("\x1b[H\x1b[2J"); dbgio_flush(); vdp2_sync();
        }
        if (mapping) {
            if (paused) mapping = false;
            if (b & D(LEFT)) map_x -= 24 * dt;
            if (b & D(RIGHT)) map_x += 24 * dt;
            if (b & D(UP)) map_z += 24 * dt;
            if (b & D(DOWN)) map_z -= 24 * dt;
        }
        if (paused || mapping) dt = 0;

        const scheme_t * const k = &_scheme[scheme];
        int32_t fwd = 0, side = 0;                              /* 3 m/s, and 2.4 sideways */
        bool shoot = false;
        if (!paused && !mapping) {
            if (b & k->walk) fwd += 51;
            if (b & k->back) fwd -= 40;
            if (b & k->left) side -= 40;
            if (b & k->right) side += 40;
            if (!rolling) {
                if (b & k->turn_l) yaw -= 22 * dt;
                if (b & k->turn_r) yaw += 22 * dt;
                if (b & k->up) pitch += 14 * dt;
                if (b & k->down) pitch -= 14 * dt;
                if (pitch > LOOK_MOST) pitch = LOOK_MOST;
                if (pitch < -LOOK_MOST) pitch = -LOOK_MOST;
            }
            bool roll = (hit & k->roll) != 0, pull = (b & k->draw) != 0;
#ifdef AUTO_ROLL
            roll = true;
#endif
#ifdef AUTO_DRAW
            pull = true;
#endif
#ifdef AUTO_SHOOT
            pull = drawing < DRAW_TIME;
#endif
            if (roll && here && after < 0 && !me.falling) { rolling = 1; after = 0; drawing = -1; }
            if (state == HELD && after < 0) {
                if (pull) drawing = drawing < 0 ? 0 : drawing + dt;
                else if (drawing >= 0) shoot = true;
            }
        }
#ifdef HOLD_YAW
        yaw = HOLD_YAW;
#endif
#ifdef HOLD_PITCH
        pitch = HOLD_PITCH;
#endif
        if (table && hit) table = false;
        if (sv >= 0) {                                          /* each stop, four ways, at each detail */
            const uint32_t stop = (uint32_t)sv / 16;
            if (sv % 16 == 0 && _goal != cv_tour_chunk[stop]) { _goal = cv_tour_chunk[stop]; here = false; }
            me = (cv_walker){ STOP(stop), 0, true };
            yaw = ((sv >> 2) & 3) * 1024 + 300;
            _detail = (uint32_t)sv & 3;
            pitch = 0; drawing = -1;
            shoot = false;
            fwd = side = 0;
        }
#ifdef AUTO_WALK
        {
#ifdef AT
            static uint32_t next = AT + 1;
#else
            static uint32_t next = 1;
#endif
            static vec_t was_at;
            static int32_t stuck = 0, still = 0;                /* round anything in the way */
            const int32_t mx = me.p.x - was_at.x, mz = me.p.z - was_at.z;
            still = here && mx * mx + mz * mz < 400 * dt * dt ? still + dt : 0;
            was_at = me.p;
            if (still > 20) { stuck = 70; still = 0; }
            if (stuck > 0) { stuck -= dt; side = 40; }
            const int32_t dx = (STOP(next).x - me.p.x) >> 4, dz = (STOP(next).z - me.p.z) >> 4;
            if (dx * dx + dz * dz < 50 * 50 && next < CV_TOUR - 1) next++;
            /* turn whichever way brings the stop to dead ahead */
            const int32_t across = dx * _cos(yaw) - dz * _sin(yaw), ahead = dx * _sin(yaw) + dz * _cos(yaw);
            if (ahead < 0 || across > ahead / 16 || -across > ahead / 16) yaw += (across > 0 ? 22 : -22) * dt;
            if (ahead > 0 && (across < 0 ? -across : across) < ahead) fwd = 51;
        }
#endif

        waiting = _stream();
        if (!here) {
            if (!_ready()) { vdp2_sync(); vdp2_sync_wait(); continue; }
            here = true;
            _world.here = _where[_goal];
            _world.spot = 0;
            for (int32_t i = 0; i < 60 && me.falling; i++) cv_walk(&_world, &me, 0, 0);
            eye_y = me.p.y;
        }

        const uint16_t f0 = cpu_frt_count_get();
        /* the roll is the animation's: the walker goes with the hips, the eye and the flame wherever they went from there */
        const int32_t s = _sin(yaw), c = _cos(yaw);
        #define TURNED(r, f) ((c * (r) + s * (f)) >> 14), ((c * (f) - s * (r)) >> 14)      /* across and along, in the cave: x, z */
        const mo_roll_t *mo = NULL;
        if (rolling) {
            const int32_t was_t = rolling - 1;
            rolling += dt;
            if (rolling > MO_ROLL + 1) rolling = MO_ROLL + 1;
            for (int32_t i = was_t; i < rolling - 1; i++) {
                const int32_t d = mo_roll[i + 1].gone - mo_roll[i].gone;
                cv_walk(&_world, &me, TURNED(0, d));
            }
            mo = &mo_roll[rolling - 1];
            _view_set(yaw, rolling < 16 ? pitch * (16 - rolling) / 16 : 0, 0);
            _view_turn(mo->view);
        } else {
            _view_set(yaw, pitch, 0);
            if (sv < 0)
                for (int32_t i = 0; i < dt; i++) cv_walk(&_world, &me, TURNED(side, fwd));
        }
        const vec_t hip = { me.p.x, me.p.y + 768, me.p.z };
        const uint32_t in = cv_find(&_world, hip, &_world.spot);
        if (in != _world.here) { _world.here = in; _goal = (uint32_t)(_chunk[in].ix - cv_chunk); }
        eye_y = me.falling ? me.p.y : eye_y + (me.p.y - eye_y) / 2;     /* knees */
        _cam = (vec_t){ me.p.x, eye_y + EYE, me.p.z };
        vec_t lit;
        if (after >= 0) {
            after = rolling ? rolling - 1 : after + dt;
            if (after >= ar_pose[AR_ROLL + AR_ROLL_N - 1].t) after = -1;
        }
        _arm.held = _arm.arrow = state == HELD || state == LIGHTING;
        if (after >= 0) _arm_set(AR_ROLL, AR_ROLL_N, after);
        else if (state == HELD) _arm_set(AR_DRAW, AR_DRAW_N, drawing);
        else if (state == LIGHTING) _arm_set(AR_STRIKE, AR_STRIKE_N, since);
        else {
            _arm_set(AR_LOOSE, AR_LOOSE_N, since);
            _arm.rest = since <= 20 ? shot_up : since >= AR_NEW ? 256 : shot_up + (256 - shot_up) * (since - 20) / (AR_NEW - 20);
            _arm.arrow = since >= AR_NEW;
        }
        if (mo) {
            const int32_t e[2] = { TURNED(mo->eye[0], mo->eye[2]) }, f[2] = { TURNED(mo->flame[0], mo->flame[2]) };
            lit = (vec_t){ _cam.x + f[0], _cam.y + mo->flame[1], _cam.z + f[1] };
            _cam = (vec_t){ _cam.x + e[0], _cam.y + mo->eye[1], _cam.z + e[1] };
            /* a dive at a wall: the head stays this side of it, measured at hip height so the floor doesn't count, then off the floor */
            for (uint32_t i = 0; i < 6; i++) {
                const vec_t hip_high = { _cam.x, _cam.y > eye_y + 800 ? _cam.y : eye_y + 800, _cam.z };
                if (cv_dist(&_world, hip_high) > 330) break;
                _cam.x = i == 5 ? me.p.x : (_cam.x * 2 + me.p.x) / 3;
                _cam.z = i == 5 ? me.p.z : (_cam.z * 2 + me.p.z) / 3;
            }
            for (uint32_t i = 0; i < 5 && cv_dist(&_world, _cam) < 130; i++) _cam.y += 50;
        } else {                                                /* where the arrow's head is as you draw */
            const int16_t * const p = ar_pose[_arm.a].flame, * const q = ar_pose[_arm.b].flame;
            const int32_t part = _arm.part;
            const vec_t o = _from_view(p[0] + ((q[0] - p[0]) * part >> 8), p[1] + ((q[1] - p[1]) * part >> 8), p[2] + ((q[2] - p[2]) * part >> 8));
            lit = (vec_t){ _cam.x + o.x, _cam.y + o.y, _cam.z + o.z };
        }

        if (state == HELD || state == LIGHTING) {
            _light = lit;
            for (uint32_t i = 0; i < 5 && cv_dist(&_world, _light) < 100; i++) {    /* not into the wall you're up against */
                _light.x = (_light.x * 3 + _cam.x) / 4;
                _light.y = (_light.y * 3 + _cam.y) / 4;
                _light.z = (_light.z * 3 + _cam.z) / 4;
            }
        }
        if (mo && rolling == MO_ROLL + 1) { rolling = 0; yaw += 2048; pitch = 0; }
        if (state == HELD && shoot) {                           /* it leaves from the bow, for where you're looking 15 m off */
            state = FLYING;
            const int32_t v = SLOWEST + ((FASTEST - SLOWEST) * _drawn_to(drawing) >> 8);
            _speed = v;
            shot_up = _drawn_to(drawing * 20 / 9);              /* a quick shot kicks less */
            since = 0;
            _arm_set(AR_LOOSE, AR_LOOSE_N, 0); _arm.held = _arm.arrow = false; _arm.rest = shot_up;
            const vec_t o = { _light.x - _cam.x, _light.y - _cam.y, _light.z - _cam.z };
            _vel = _from_view(-v * _seen_as(0, o.x, o.y, o.z) / 15360, v * (_scheme[scheme].up ? 256 : 1536) / 15360 - v * _seen_as(1, o.x, o.y, o.z) / 15360, v);    /* retro can't look up: 5 degrees more of arc */
            drawing = -1;
        } else if (state == FLYING) {
            since += dt;
            for (int32_t i = 0; i < dt * 2 && state == FLYING; i++) {
                const vec_t n = { _light.x + _vel.x / 2, _light.y + _vel.y / 2, _light.z + _vel.z / 2 };
                if (cv_dist(&_world, n) < 80) { state = OUT; fade = 256; _flame_burst(); } else _light = n;
            }
            static int32_t fall = 0;
            fall += dt;
            while (fall >= 4) { _vel.y -= 3; fall -= 4; }       /* 2.5 m/s2: it's an arrow, not a stone */
        } else if (state == OUT) {
            since += HURRY * dt;
            fade -= 24 * dt;
            if (fade < 0) fade = 0;
            if (fade == 0 && since >= AR_READY) { since = 0; state = LIGHTING; }
        } else if (state == LIGHTING) {                         /* it comes up over four frames or so, a little too bright, and settles */
            static const int16_t catch[10] = { 40, 90, 110, 165, 225, 270, 290, 280, 265, 256 };
            if (after >= 0) fade = since * 10 < 256 ? since * 10 : 256;         /* in a roll it just catches */
            else fade = catch[since < 18 ? since / 2 : 9];
            since += (dt * 3 + 1) / 2;
            if (since >= STRIKE_TIME) { fade = 256; state = HELD; }
        }
        _bright = (uint32_t)fade;
#ifdef BRIGHT
        _bright = BRIGHT;
#elif !defined AT
        _bright = (_bright * (uint32_t)(256 + ((_sin((int32_t)(now * 142)) * 18 + _sin((int32_t)(now * 323)) * 13) >> 14))) >> 8;
#endif
#ifdef HOLD_LIGHT        /* a flying arrow, stopped */
        _light = (vec_t){ _cam.x + ((s * (HOLD_LIGHT * 1024 / 16)) >> 10), _cam.y, _cam.z + ((c * (HOLD_LIGHT * 1024 / 16)) >> 10) };
#endif
        _shadows = state == FLYING || state == OUT;
#ifdef HOLD_LIGHT
        _shadows = true;
#endif
#ifdef NO_SHADOWS
        _shadows = false;
#endif
        _fine = _shadows && _detail > 0 ? _detail - 1 : _detail;
        _flame_move(_shadows ? _light : lit, !_shadows, dt);
        if (_bright > 60 && dt) {
            /* lost, maybe: a minute with nothing new lit. Or new here, and hasn't found it: once there's something to see */
            if (_map_light(3)) quiet = 0; else quiet += (uint32_t)dt;
            walked += (uint32_t)dt;
            const bool show = !opened ? walked > 60 * 12 : quiet > 60 * 60 && quiet < 60 * 75;
            if (show && _hint < 31) _hint++;
            if (!show && _hint > 0) _hint--;
        }
        const vec_t to = { _light.x - _cam.x, _light.y - _cam.y, _light.z - _cam.z };
        _light_cam = (vec_t){ _seen_as(0, to.x, to.y, to.z), _seen_as(1, to.x, to.y, to.z), _seen_as(2, to.x, to.y, to.z) };

        uint16_t f1;
        if (mapping) {
            f1 = cpu_frt_count_get();
            _map_draw(map_x, map_z, me.p, yaw, now);
        } else {
            const uint32_t missing = _choose();
            if (missing) missing_frames++;
            if (missing > most_missing) most_missing = missing;
            _stamp = _stamp % 32767 + 1;
            f1 = cpu_frt_count_get();
            t_wait += _do_job();
            quads = _half[0].quads + _half[1].quads;
            _finish();
        }
        const uint16_t f2 = cpu_frt_count_get();
        t_move += (uint16_t)(f1 - f0);
        t_build += (uint16_t)(f2 - f1);

        while (_swap) { }
        vdp1_sync_wait();
        static uint16_t t_start = 0;
        const uint32_t took = _drawn ? (uint16_t)(_t_drawn - t_start) : 0;
        t_vdp1 += took;
        if (sv >= 0) {
            static uint32_t before = 0;
            survey_t * const w = &survey[_detail], * const y = &survey[before];
            const uint32_t cpu = (uint16_t)(f2 - f0);
            if (sv == 0) memset(survey, 0, sizeof(survey));
            else {                                              /* the draw time is the frame before's */
                y->draw += took;
                if (took > y->draw_max) y->draw_max = took;
            }
            before = _detail;
            w->cpu += cpu; w->quads += quads;
            if (cpu > w->cpu_max) { w->cpu_max = cpu; w->at = (uint32_t)sv >> 2; }
            if (quads > w->quads_max) w->quads_max = quads;
            if (++sv == SURVEY_FRAMES * 4) {
                sv = -1; table = true;
                me = (cv_walker){ keep_p, 0, true }; yaw = keep_yaw; _detail = keep_detail;
                if (_goal != keep_goal) { _goal = keep_goal; here = false; }
                dbgio_printf("\x1b[H\x1b[2JSURVEY         average   worst\n");
                for (uint32_t d = 0; d < 4; d++) {
                    const survey_t *e = &survey[d];
                    #define N SURVEY_FRAMES
                    #define US(t) ((t) * 477 / 100)
                    dbgio_printf("detail %lu quads %6lu  %6lu\n   draw us    %6lu  %6lu\n   cpu us     %6lu  %6lu at %lu.%lu\n",
                                 d, e->quads / N, e->quads_max, US(e->draw / (N - 1)), US(e->draw_max), US(e->cpu / N), US(e->cpu_max), e->at / 4, e->at % 4);
                }
                dbgio_printf("any button: back\n");
                dbgio_flush();
                vdp2_sync();
            }
        }
        vdp1_sync_cmdt_list_put(&_list, 0);
        vdp1_sync_put_wait();
        volatile uint32_t *o = (volatile uint32_t *)&_vram.gouraud_base[4 + FIRST];
        for (uint32_t i = FIRST; i < _ncmd; i++) { *o++ = _gt[i][0]; *o++ = _gt[i][1]; }
        _drawn = false;
        t_start = cpu_frt_count_get();
        vdp1_sync_render();
        _swap = true;

        frames++;
        const uint32_t el = _vblanks - t0;
        if (el >= 60) {
            const uint32_t sw = _sweeps;
#ifdef AUTO_WALK
            if (here && frames > 5 && (frames * 60 + el / 2) / el < slowest) slowest = (frames * 60 + el / 2) / el;
#endif
            /* tenths of a millisecond a frame: 1 tick = 4.77 us */
            #define MS10(t) ((t) * 477 / (frames * 10000))
            const uint32_t wt = MS10(t_wait), l = MS10(t_move), bu = MS10(t_build), v = MS10(t_vdp1);
            if (hud && !table && !paused && !mapping) {
                dbgio_printf("\x1b[H\x1b[2J%lu fps  %lu quads  detail %lu\n"
                             "draw %lu.%lu ms  cpu %lu.%lu (wait %lu.%lu)\n"
                             "bounce %lu/s  cells %lu  black=%s\n"
                             "%s%s  late %lu (%lu)" WHERE "\nSTART: pause, controls\n",
                             (frames * 60 + el / 2) / el, quads, _detail, v / 10, v % 10, (l + bu) / 10, (l + bu) % 10, wt / 10, wt % 10,
                             (sw - s0) * 60 / el, _nseen, blue ? "BLUE" : "BLACK",
                             _chunk[_world.here].ix->name, waiting ? "  reading" : "", missing_frames, most_missing WHERE_IS);
                dbgio_flush();
                vdp2_sync();
            }
            s0 = sw; t0 += el; frames = 0;
            t_move = t_wait = t_build = t_vdp1 = 0;
        }
    }
    return 0;
}

void
user_init(void)
{
    smpc_peripheral_init();
    vdp2_tvmd_display_res_set(VDP2_TVMD_INTERLACE_NONE, VDP2_TVMD_HORZ_NORMAL_A, VDP2_TVMD_VERT_224);
    vdp2_cram_mode_set(1);                              /* 2048 colours, 15-bit */
    vdp2_scrn_back_color_set(VDP2_VRAM_ADDR(3, 0x01FFFE), RGB1555(1, 0, 0, 0));
    vdp2_sprite_priority_set(0, 6);
    vdp_sync_vblank_out_set(_vblank_out, NULL);
    vdp2_tvmd_display_set();
    vdp2_sync();
    vdp2_sync_wait();
}
