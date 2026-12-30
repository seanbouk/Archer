/*
 * Spike 4: the darkening simulator's tunnel on the Saturn. One bounce patch per quad, plain textures. How many
 * quads fit at 30 fps? Darkened by gouraud through the palettes, as in saturn/water (docs/design.md, section 1).
 *
 * Both CPUs do half of each frame: half the vertices, then every other quad (culled, split, lit and put in the
 * draw list). A corner is lit when the first quad that needs it is drawn. The master joins the two halves and
 * sends them; the slave spends what's left of its frame on the bounce, a slice at a time. A quad near the camera
 * is drawn as 2 x 2 or 4 x 4 pieces, with the arrow's light worked out again at each corner.
 *
 * Up/down walk, left/right turn, A or C shoot, B more or fewer pieces, START hides the text.
 * X paints whatever is truly black blue, to see where it is.
 * Y surveys: steps through the whole tunnel looking three ways, at all four details, then shows a table
 * of the average and worst frames until a button is pressed.
 * Test builds: BLUE (start with X pressed), HOLD_Z=<cm>, BRIGHT=<of 256>, HOLD_LIGHT=<metres ahead>, HOLD_YAW=<4096ths>, DETAIL=0..3, AUTO_SHOOT, NO_HUD,
 * SURVEY (start with the survey),
 * NO_HANDS, NO_PURGE, ONE_CPU (the slave only does the bounce: the picture has to be the same).
 */
#include <yaul.h>
#include <string.h>

#include "mono.h"
#include "tunnel_data.h"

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
#define MAX_CMDS 2000
#ifdef NO_WIPE
#define FIRST 2                 /* after the clip and the origin */
#else
#define FIRST 3                 /* after the clip, the origin and the wipe */
#endif
#define WIPE_Y 160              /* the VDP1 clears itself in vertical blank only, and runs out of time at line 198 (180 by the book) */
#define NO_CMD 0xFFFF
#define BLOCK 16                /* the CPUs take turns at blocks of commands, so neither waits for the other */

#ifndef DETAIL
#define DETAIL 2
#endif

/* split in 4 x 4 nearer than the first distance, in 2 x 2 nearer than the second (Q10) */
static const int32_t _split_z[4][2] = { { 0, 0 }, { 1024, 2560 }, { 2048, 5120 }, { 4096, 10240 } };

typedef struct { int32_t x, y, z; uint32_t code; int16_t sx, sy; } vert_t;
typedef struct { int32_t x, y, z; } vec_t;
typedef struct { uint32_t quads, quads_max, draw, draw_max, cpu, cpu_max; } survey_t;

#define SURVEY_FRAMES (79 * 3)

/* Shared between the CPUs: cache-through. */
static int16_t _indirect[TN_QUADS] __uncached;
static volatile uint32_t _sweeps __uncached;
static volatile uint32_t _slave_up __uncached;
static volatile uint32_t _go __uncached, _gone __uncached;      /* the half-job the slave should do, and has done */
static volatile uint32_t _lit[TN_SHADES] __uncached;            /* a corner's light, with the frame it's for on top */

static int16_t _direct[TN_QUADS], _out[TN_QUADS];       /* slave only */
static lt1_system _lt;

static vdp1_cmdt_t _cmdts[MAX_CMDS] __aligned(32);
static vdp1_cmdt_list_t _list = { .cmdts = _cmdts, .count = 0 };
static vdp1_vram_partitions_t _vram;
/* each CPU's half of the draw list, and its working space */
typedef struct {
    uint16_t head[NBUCKETS], tail[NBUCKETS];
    uint32_t next, quads, dark; /* the next free command */
    vert_t g[5][5];
    uint8_t lg[5][5];
} __aligned(16) half_t;
static half_t _half[2];
static uint32_t _ncmd, _stamp;
static uint16_t _w_ctrl, _w_pmod, _w_poly, _w_flat, _tex0, _lut0, _grd0;
static uint32_t _gt[MAX_CMDS][2];       /* a gouraud table a command */
static vert_t _v[TN_VERTS];

static vec_t _cam, _light, _light_cam, _vel;
static int32_t _s14, _c14;      /* the camera's heading, Q28 */
static uint32_t _bright;        /* the flame, Q8 */
static uint32_t _detail = DETAIL;

static volatile uint32_t _vblanks;
static volatile uint16_t _t_drawn;
static volatile bool _drawn;

static inline int32_t _mulhi(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 32); }
static inline int32_t _sin(int32_t a) { return tn_sin[a & 4095]; }
static inline int32_t _cos(int32_t a) { return tn_sin[(a & 4095) + 1024]; }

static void
_vblank_out(void *work __unused)
{
    _vblanks++;
    smpc_peripheral_intback_issue();
}

static void
_sprite_end(void)
{
    if (!_drawn) { _t_drawn = cpu_frt_count_get(); _drawn = true; }
}

/* ------------------------------------------------------------------ light */

/* The arrow's light on a surface with normal n (Q14), d (Q10) away: I cos / max(d2, 0.35), Q12. */
static inline uint32_t
_arrow(int32_t nx, int32_t ny, int32_t nz, int32_t dx, int32_t dy, int32_t dz)
{
    dx >>= 2; dy >>= 2; dz >>= 2;                       /* Q8 */
    const int32_t nd = nx * dx + ny * dy + nz * dz;
    if (nd <= 0) return 0;
    const uint32_t d2 = (uint32_t)(dx * dx + dy * dy + dz * dz) >> 8;
    uint32_t g;
    if (d2 < 1024) g = tn_falloff[d2 >> 2];
    else if (d2 < 16384) g = tn_falloff[256 + (d2 >> 6)];
    else if (d2 < 262144) g = tn_falloff[512 + (d2 >> 10)];
    else return 0;
    const uint64_t e = (uint64_t)((uint32_t)nd >> 14) * g;
    const uint32_t v = (uint32_t)(e >> 16);
    return ((v > 32767 ? 32767 : v) * _bright) >> 8;
}

/* The bounce at a corner: the average of the patches round it. */
static inline __always_inline uint32_t
_bounce(uint32_t i)
{
    const uint16_t * const k = &tn_snear[i * 4];
    return (uint32_t)(_indirect[k[0]] + _indirect[k[1]] + _indirect[k[2]] + _indirect[k[3]]) >> 2;
}

static uint32_t __noinline
_light_corner(uint32_t i)
{
    const int16_t * const c = &tn_spos[i * 3], * const n = &tn_snrm[i * 3];
    uint32_t e = _arrow(n[0], n[1], n[2], _light.x - c[0], _light.y - c[1], _light.z - c[2]);
    if (e > 32767) e = 32767;
    e += _bounce(i);
    _lit[i] = _stamp << 17 | e;
    return e;
}

/* All the light at a corner, worked out by whichever CPU asks first. If both ask at once they both do it, and
 * get the same answer: one word holds the light and its frame, so there's never half of one. */
static inline __always_inline uint32_t
_corner(uint32_t i)
{
    const uint32_t m = _lit[i];
    return m >> 17 == _stamp ? m & 0x1FFFF : _light_corner(i);
}

/* ------------------------------------------------------------------ drawing */

static inline uint8_t
_level(uint32_t light)
{
    light >>= 2;
    return tn_level[light > 1024 ? 1024 : light];
}

/* The SH-2's divider works while the CPU gets on: start it, and collect 39 cycles later. */
#define DIVU_DVSR (*(volatile int32_t *)0xFFFFFF00)
#define DIVU_DVDNT (*(volatile int32_t *)0xFFFFFF04)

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

static void
_transform(uint32_t from, uint32_t to)
{
    const int16_t *p = &tn_vert[from * 3];
    for (uint32_t i = from; i < to; i++, p += 3) {
        const int32_t dx = (p[0] - _cam.x) << 4, dz = (p[2] - _cam.z) << 4;
        _v[i].x = _mulhi(dx, _c14) - _mulhi(dz, _s14);
        _v[i].y = p[1] - _cam.y;
        _v[i].z = _mulhi(dx, _s14) + _mulhi(dz, _c14);
        _vert_finish(&_v[i]);
    }
}

/* One command, linked into its depth bucket. */
static inline __always_inline vdp1_cmdt_t *
_link(half_t *h, const vert_t *a, const vert_t *b, const vert_t *c, const vert_t *d)
{
    const uint32_t i = h->next;
    if (i >= MAX_CMDS - 2 * BLOCK) return &_cmdts[MAX_CMDS - 1];
    h->next = (i + 1) % BLOCK ? i + 1 : i + 1 + BLOCK;
    h->quads++;
    vdp1_cmdt_t * const m = &_cmdts[i];
    uint32_t bk = (uint32_t)(a->z + b->z + c->z + d->z) >> 9;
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
_emit(half_t *h, const vert_t *a, const vert_t *b, const vert_t *c, const vert_t *d, uint32_t tex, uint32_t size, uint16_t colr,
      uint32_t la, uint32_t lb, uint32_t lc, uint32_t ld)
{
    #define N16 0xC200
    vdp1_cmdt_t * const m = _link(h, a, b, c, d);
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
_dark(half_t *h, const vert_t *a, const vert_t *b, const vert_t *c, const vert_t *d)
{
    if (a->z > _light_cam.z) { h->dark++; return; }
    vdp1_cmdt_t * const m = _link(h, a, b, c, d);
    m->cmd_ctrl = _w_poly;
    m->cmd_pmod = _w_flat;
    m->cmd_colr = BLACK;
}

/* A quad near the camera, as n x n pieces. The pieces are small enough that one reaching behind the
 * near plane is always off the side of the screen, so those are just dropped. */
static inline __always_inline void
_split(half_t *h, uint32_t q, const uint16_t *vi, const uint32_t sh, uint16_t base)
{
    vert_t (* const g)[5] = h->g;
    const int32_t n = 1 << sh;
    const vert_t *A = &_v[vi[0]], *B = &_v[vi[1]], *C = &_v[vi[2]], *D = &_v[vi[3]];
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
    const uint16_t * const k = &tn_corner[q * 4];
    vec_t cn[4];
    int32_t cb[4];
    for (uint32_t i = 0; i < 4; i++) {
        const int16_t *w = &tn_snrm[k[i] * 3];
        cn[i] = (vec_t){ _mulhi(w[0] << 4, _c14) - _mulhi(w[2] << 4, _s14), w[1], _mulhi(w[0] << 4, _s14) + _mulhi(w[2] << 4, _c14) };
        cb[i] = (int32_t)_bounce(k[i]);
    }
    for (int32_t v = 0; v <= n; v++)
        for (int32_t u = 0; u <= n; u++) {
            const int32_t wa = (n - u) * (n - v), wb = u * (n - v), wc = u * v, wd = (n - u) * v;
            #define MIX(f) ((cn[0].f * wa + cn[1].f * wb + cn[2].f * wc + cn[3].f * wd) >> (2 * sh))
            const vert_t * const o = &g[v][u];
            const uint32_t e = _arrow(MIX(x), MIX(y), MIX(z), _light_cam.x - o->x, _light_cam.y - o->y, _light_cam.z - o->z);
            lg[v][u] = _level(e + ((uint32_t)(cb[0] * wa + cb[1] * wb + cb[2] * wc + cb[3] * wd) >> (2 * sh)));
        }
    const uint16_t *tb = &tn_tex_base[tn_mat[q] * 12 + sh * 5];
    uint32_t cell = 0;
    for (int32_t v = 0; v < n; v++)
        for (int32_t u = 0; u < n; u++, cell++) {
            const vert_t *a = &g[v][u], *b = a + 1, *c = b + 5, *d = a + 5;
            if ((a->code & b->code & c->code & d->code) || ((a->code | b->code | c->code | d->code) & 16)) continue;
            const uint8_t * const l = &lg[v][u];
            if (!(l[0] | l[1] | l[5] | l[6])) { _dark(h, a, b, c, d); continue; }
            /* smaller textures further away: a metre is 48 pixels at 4.75 m */
            const int32_t z = a->z;
            #define L l[0], l[1], l[6], l[5]
            if (sh == 2) {
                if (z < 4864) _emit(h, a, b, c, d, tb[0] + (cell << 8), 16, base, L);
                else _emit(h, a, b, c, d, tb[1] + (cell << 6), 8, base, L);
            } else {
                if (z < 4864) _emit(h, a, b, c, d, tb[0] + (cell << 10), 32, base, L);
                else if (z < 9728) _emit(h, a, b, c, d, tb[1] + (cell << 8), 16, base, L);
                else _emit(h, a, b, c, d, tb[2] + (cell << 6), 8, base, L);
            }
        }
}

static void __noinline _split4(half_t *h, uint32_t q, const uint16_t *vi, uint16_t base) { _split(h, q, vi, 2, base); }
static void __noinline _split2(half_t *h, uint32_t q, const uint16_t *vi, uint16_t base) { _split(h, q, vi, 1, base); }

/* Every other quad: which ones is fixed, so quads sharing a depth bucket never swap places while you stand still. */
static void
_build(uint32_t odd)
{
    half_t * const h = &_half[odd];
    for (uint32_t b = 0; b < NBUCKETS; b++) h->head[b] = NO_CMD;
    h->next = (1 + odd) * BLOCK;
    h->quads = h->dark = 0;
    const int32_t z4 = _split_z[_detail][0], z2 = _split_z[_detail][1];

    const uint16_t *vi = &tn_quad[odd * 4];
    const int16_t *c = &tn_cen[odd * 3], *n = &tn_normal[odd * 3];
    for (uint32_t q = odd; q < TN_QUADS; q += 2, vi += 8, c += 6, n += 6) {
        const vert_t *A = &_v[vi[0]], *B = &_v[vi[1]], *C = &_v[vi[2]], *D = &_v[vi[3]];
        if (A->code & B->code & C->code & D->code) continue;
        if (n[0] * ((_cam.x - c[0]) >> 2) + n[1] * ((_cam.y - c[1]) >> 2) + n[2] * ((_cam.z - c[2]) >> 2) <= 0) continue;
        const uint16_t base = (uint16_t)(_lut0 + tn_mat[q] * 4);
        int32_t z = A->z;
        if (B->z < z) z = B->z;
        if (C->z < z) z = C->z;
        if (D->z < z) z = D->z;
        if (z < z4 || z < NEAR_Z) { _split4(h, q, vi, base); continue; }
        if (z < z2) { _split2(h, q, vi, base); continue; }
        const uint16_t * const cr = &tn_corner[q * 4];
        uint32_t l[4];
        for (uint32_t i = 0; i < 4; i++) l[i] = _level(_corner(cr[i]));
        if (!(l[0] | l[1] | l[2] | l[3])) { _dark(h, A, B, C, D); continue; }
        static const uint8_t size[4] = { 64, 32, 16, 8 };
        const uint32_t k = z < 4864 ? 0 : z < 9728 ? 1 : z < 19456 ? 2 : 3;    /* 48, 24, 12 pixels a metre */
        _emit(h, A, B, C, D, tn_tex_base[tn_mat[q] * 12 + k], size[k], base, l[0], l[1], l[2], l[3]);
    }
}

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

/* a CPU's half of a job: odd jobs are the vertices, even ones the draw list */
static void
_do_half(uint32_t job, uint32_t odd)
{
    if (job & 1) _transform(odd ? TN_VERTS / 2 : 0, odd ? TN_VERTS : TN_VERTS / 2);
    else _build(odd);
}

/* a slice of the bounce, under a third of a millisecond: the arrow's light on every patch, then the gathering */
static void
_bounce_slice(const vec_t *light)
{
    static uint32_t at = 0;
    if (at < TN_QUADS) {
        const uint32_t to = at + 24 > TN_QUADS ? TN_QUADS : at + 24;
        const int16_t *c = &tn_cen[at * 3], *n = &tn_normal[at * 3];
        for (uint32_t q = at; q < to; q++, c += 3, n += 3) {
            const uint32_t e = _arrow(n[0], n[1], n[2], light->x - c[0], light->y - c[1], light->z - c[2]);
            _direct[q] = (int16_t)(e > 32767 ? 32767 : e);
        }
        lt1_send(&_lt, at, to);
        at = to;
    } else {
        const uint32_t p = at - TN_QUADS, to = p + 8 > TN_QUADS ? TN_QUADS : p + 8;
        lt1_gather(&_lt, p, to);
        at = TN_QUADS + to;
        if (to == TN_QUADS) { at = 0; _sweeps++; }
    }
}

static void
_slave_entry(void)
{
    vec_t light = { 0, 0, 0 };
    _slave_up = 1;
    while (true) {
        const uint32_t job = _go;
        if (job != _gone) {
            FRESH();                    /* what the master wrote since */
            light = _light;
#ifndef ONE_CPU
            _do_half(job, 1);
#endif
            SETTLE();
            _gone = job;
            if (job & 1)                /* the next half-job is close behind */
                while (_go == job) for (volatile uint32_t i = 0; i < 8; i++) { }
        } else _bounce_slice(&light);
    }
}

/* Both halves of a job. Returns how long the master waited. */
static uint32_t
_do_job(void)
{
    const uint32_t job = _go + 1;
    SETTLE();
    _go = job;
    _do_half(job, 0);
#ifdef ONE_CPU
    _do_half(job, 1);
#endif
    const uint16_t t = cpu_frt_count_get();
    while (_gone != job) for (volatile uint32_t i = 0; i < 8; i++) { }
    FRESH();                            /* what the slave wrote */
    return (uint16_t)(cpu_frt_count_get() - t);
}

static void __unused
_rgb_quad(const int16_vec2_t *v, uint32_t grd)
{
    static const vdp1_cmdt_draw_mode_t gouraud = { .cc_mode = 4 };
    vdp1_cmdt_t *c = &_cmdts[_ncmd++];
    memset(c, 0, sizeof(*c));
    vdp1_cmdt_polygon_set(c);
    vdp1_cmdt_color_set(c, RGB1555(1, 16, 16, 16));     /* gouraud's 16 is neutral: the tables are the colours */
    vdp1_cmdt_draw_mode_set(c, gouraud);
    vdp1_cmdt_vtx_set(c, v);
    vdp1_cmdt_gouraud_base_set(c, (vdp1_vram_t)&_vram.gouraud_base[grd]);
}

/* Join the buckets far to near, then the flame and the hands' stand-in on top. */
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
    *link = (uint16_t)(_ncmd << 2);
#ifndef NO_HANDS
    if (_light_cam.z >= NEAR_Z && _bright > 0) {
        vert_t f = { .x = _light_cam.x, .y = _light_cam.y, .z = _light_cam.z };
        _vert_finish(&f);
        int32_t s = (12 * 1024) / f.z;
        if (s < 2) s = 2;
        if (s > 24) s = 24;
        for (uint32_t k = 0; k < 2; k++, s = (s + 1) / 2) {
            const int16_vec2_t v[4] = {
                INT16_VEC2_INITIALIZER((int16_t)f.sx, (int16_t)(f.sy - 2 * s)), INT16_VEC2_INITIALIZER((int16_t)(f.sx + s), f.sy),
                INT16_VEC2_INITIALIZER((int16_t)f.sx, (int16_t)(f.sy + s)), INT16_VEC2_INITIALIZER((int16_t)(f.sx - s), f.sy)
            };
            _rgb_quad(v, k);
        }
    }
    static const int16_vec2_t hand[4] = {
        INT16_VEC2_INITIALIZER(236, 176), INT16_VEC2_INITIALIZER(284, 164),
        INT16_VEC2_INITIALIZER(319, 223), INT16_VEC2_INITIALIZER(224, 223)
    };
    _rgb_quad(hand, 2);
#endif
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
    for (uint32_t i = 0; i < TN_CRAM; i++) cram[CRAM_ROCK + i] = tn_cram[i] == 0x8000 ? black : tn_cram[i];
    cram[BLACK] = black;
    *(volatile uint16_t *)VDP2_VRAM_ADDR(3, 0x01FFFE) = black;
}

static void
_video_init(void)
{
    static const int16_vec2_t clip = INT16_VEC2_INITIALIZER(319, 223);
    static const int16_vec2_t local = INT16_VEC2_INITIALIZER(0, 0);

    /* draw only once a list has fully arrived (see saturn/boot) */
    vdp1_sync_interval_set(-1);
    vdp1_vram_partitions_set(MAX_CMDS + 8, (TN_TEX_BYTES + 31) & ~31, MAX_CMDS + 4, 1);
    vdp1_vram_partitions_get(&_vram);
    memcpy((void *)_vram.texture_base, tn_tex, TN_TEX_BYTES);
    _tex0 = (uint16_t)(((uintptr_t)_vram.texture_base >> 3) & 0xFFFF);
    static const rgb1555_t g[3][4] = {
        { RGB1555_INITIALIZER(1, 20, 5, 0), RGB1555_INITIALIZER(1, 31, 14, 2), RGB1555_INITIALIZER(1, 31, 18, 4), RGB1555_INITIALIZER(1, 31, 14, 2) },
        { RGB1555_INITIALIZER(1, 31, 20, 6), RGB1555_INITIALIZER(1, 31, 28, 14), RGB1555_INITIALIZER(1, 31, 31, 26), RGB1555_INITIALIZER(1, 31, 28, 14) },
        { RGB1555_INITIALIZER(1, 14, 8, 4), RGB1555_INITIALIZER(1, 31, 21, 12), RGB1555_INITIALIZER(1, 12, 7, 4), RGB1555_INITIALIZER(1, 3, 2, 1) }
    };
    for (uint32_t i = 0; i < 3; i++)
        for (uint32_t k = 0; k < 4; k++) _vram.gouraud_base[i].colors[k] = g[i][k];

    /* a texel's 16 colours at the middle brightness, for each material: the low 5 bits are the brightness, the next 4
     * the colour, so gouraud's "red" slides a pixel between darkened palettes */
    _lut0 = (uint16_t)(((uintptr_t)_vram.clut_base >> 3) & 0xFFFF);
    _grd0 = (uint16_t)((((uintptr_t)&_vram.gouraud_base[4]) >> 3) & 0xFFFF);
    volatile uint16_t * const lut = (volatile uint16_t *)_vram.clut_base;
    for (uint32_t i = 0; i < 32; i++) lut[i] = (uint16_t)(CRAM_ROCK + i * 32 + 16);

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
}

/* ------------------------------------------------------------------ the arrow */

enum { HELD, FLYING, OUT, LIGHTING };

/* Has it met a wall? Behind (or within 8 cm of) a quad whose middle is under 0.9 m away. */
static bool
_hit(const vec_t *p)
{
    const int32_t k = (p->z + TN_LEN * 512) >> 10;
    if (k < 1 || k >= TN_LEN - 1) return true;
    for (int32_t q = (k - 1) * TN_SIDES; q < (k + 2) * TN_SIDES; q++) {
        const int32_t dx = p->x - tn_cen[q * 3], dy = p->y - tn_cen[q * 3 + 1], dz = p->z - tn_cen[q * 3 + 2];
        if (dx * dx + dy * dy + dz * dz > 850000) continue;
        const int16_t *n = &tn_normal[q * 3];
        if (n[0] * dx + n[1] * dy + n[2] * dz < 82 * 16384) return true;
    }
    return false;
}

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

    _lt = (lt1_system){
        .num_patches = TN_QUADS, .link_start = tn_link_start, .link_patch = tn_link_patch, .link_weight = tn_link_weight,
        .direct = _direct, .indirect = _indirect, .out = _out
    };
    for (uint32_t q = 0; q < TN_QUADS; q++) _indirect[q] = 0;
    for (uint32_t i = 0; i < TN_SHADES; i++) _lit[i] = 0;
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
    int32_t z = 2 * 1024, yaw = 0, state = HELD, fade = 256;
    uint32_t last = _vblanks, t0 = last, s0 = 0, frames = 0;
    uint32_t t_move = 0, t_wait = 0, t_build = 0, t_vdp1 = 0, quads = 0;
    uint16_t was = 0;
    bool hud = true, table = false;
    int32_t sv = -1, keep_z = z, keep_yaw = 0;
    uint32_t keep_detail = DETAIL;
    static survey_t survey[4];
#ifdef SURVEY
    sv = 0;
#endif
#ifdef NO_HUD
    hud = false;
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

        if (b & PERIPHERAL_DIGITAL_UP) z += 51 * dt;            /* 3 m/s */
        if (b & PERIPHERAL_DIGITAL_DOWN) z -= 51 * dt;
        if (b & PERIPHERAL_DIGITAL_LEFT) yaw -= 15 * dt;
        if (b & PERIPHERAL_DIGITAL_RIGHT) yaw += 15 * dt;
        if (hit & PERIPHERAL_DIGITAL_B) _detail = (_detail + 1) & 3;
        if (hit & PERIPHERAL_DIGITAL_X) { blue = !blue; _colours_set(blue); }
        if (hit & PERIPHERAL_DIGITAL_START) {
            hud = !hud;
            if (!hud) { dbgio_printf("\x1b[H\x1b[2J"); dbgio_flush(); vdp2_sync(); }
        }
        bool shoot = (hit & (PERIPHERAL_DIGITAL_A | PERIPHERAL_DIGITAL_C)) != 0;
#ifdef AUTO_SHOOT
        shoot = true;
#endif
#ifdef HOLD_Z
        z = (HOLD_Z * 1024) / 100;
#endif
#ifdef HOLD_YAW
        yaw = HOLD_YAW;
#endif
        if (table && hit) table = false;
        if (sv < 0 && (hit & PERIPHERAL_DIGITAL_Y) && state == HELD) { sv = 0; keep_z = z; keep_yaw = yaw; keep_detail = _detail; }
        if (sv >= 0) {
            _detail = (uint32_t)(sv / SURVEY_FRAMES);
            const int32_t i = sv % SURVEY_FRAMES;
            z = 1024 + (i / 3) * 512;
            yaw = (i % 3 - 1) * 600;
            shoot = false;
        }
        if (z < 1024) z = 1024;
        if (z > 40 * 1024) z = 40 * 1024;
        if (yaw < -782) yaw = -782;
        if (yaw > 782) yaw = 782;

        const uint16_t f0 = cpu_frt_count_get();
        const int16_t *p = &tn_path[(z >> 7) * 3];
        const int32_t fr = z & 127;
        _cam.x = p[0] + (((p[3] - p[0]) * fr) >> 7);
        _cam.y = p[1] + (((p[4] - p[1]) * fr) >> 7) + 256;
        _cam.z = z - TN_LEN * 512;
        const int32_t a = p[2] + (((p[5] - p[2]) * fr) >> 7) + yaw;
        const int32_t s = _sin(a), c = _cos(a);
        _s14 = s << 14;
        _c14 = c << 14;

        if (state == HELD || state == LIGHTING) {               /* 0.35 right, 0.25 down, 0.5 forward */
            _light.x = _cam.x + ((c * 358 + s * 512) >> 14);
            _light.y = _cam.y - 256;
            _light.z = _cam.z + ((c * 512 - s * 358) >> 14);
        }
        if (state == HELD && shoot) {                           /* 26 m/s */
            state = FLYING;
            _vel.x = (s * 444) >> 14; _vel.y = 10; _vel.z = (c * 444) >> 14;
        } else if (state == FLYING) {
            for (int32_t i = 0; i < dt * 2 && state == FLYING; i++) {
                const vec_t n = { _light.x + _vel.x / 2, _light.y + _vel.y / 2, _light.z + _vel.z / 2 };
                if (_hit(&n)) { state = OUT; fade = 256; } else _light = n;
            }
            static int32_t fall = 0;
            fall += dt;
            while (fall >= 4) { _vel.y -= 3; fall -= 4; }       /* 2.5 m/s2: it's an arrow, not a stone */
        } else if (state == OUT) {
            fade -= 24 * dt;
            if (fade <= 0) { fade = 0; state = LIGHTING; }
        } else if (state == LIGHTING) {
            fade += 14 * dt;
            if (fade >= 256) { fade = 256; state = HELD; }
        }
        _bright = (uint32_t)fade;
#ifdef BRIGHT
        _bright = BRIGHT;
#elif !defined HOLD_Z
        _bright = (_bright * (uint32_t)(256 + ((_sin((int32_t)(now * 142)) * 18 + _sin((int32_t)(now * 323)) * 13) >> 14))) >> 8;
#endif
#ifdef HOLD_LIGHT        /* a flying arrow, stopped */
        {
            const int16_t *w = &tn_path[((z + HOLD_LIGHT * 1024) >> 7) * 3];
            _light = (vec_t){ w[0], w[1] + 256, z + HOLD_LIGHT * 1024 - TN_LEN * 512 };
        }
#endif
        const int32_t lx = (_light.x - _cam.x) << 4, lz = (_light.z - _cam.z) << 4;
        _light_cam.x = _mulhi(lx, _c14) - _mulhi(lz, _s14);
        _light_cam.y = _light.y - _cam.y;
        _light_cam.z = _mulhi(lx, _s14) + _mulhi(lz, _c14);

        _stamp = _stamp % 32767 + 1;
        t_wait += _do_job();
        const uint16_t f1 = cpu_frt_count_get();
        t_wait += _do_job();
        quads = _half[0].quads + _half[1].quads;
        _finish();
        const uint16_t f2 = cpu_frt_count_get();
        t_move += (uint16_t)(f1 - f0);
        t_build += (uint16_t)(f2 - f1);

        vdp1_sync_wait();
        static uint16_t t_start = 0;
        const uint32_t took = _drawn ? (uint16_t)(_t_drawn - t_start) : 0;
        t_vdp1 += took;
        if (sv >= 0) {
            survey_t * const w = &survey[_detail];
            const uint32_t cpu = (uint16_t)(f2 - f0);
            if (sv % SURVEY_FRAMES == 0) memset(w, 0, sizeof(*w));
            else {                                              /* the draw time is the frame before's */
                w->draw += took;
                if (took > w->draw_max) w->draw_max = took;
            }
            w->cpu += cpu; w->quads += quads;
            if (cpu > w->cpu_max) w->cpu_max = cpu;
            if (quads > w->quads_max) w->quads_max = quads;
            if (++sv == SURVEY_FRAMES * 4) {
                sv = -1; table = true;
                z = keep_z; yaw = keep_yaw; _detail = keep_detail;
                dbgio_printf("\x1b[H\x1b[2JSURVEY         average   worst\n");
                for (uint32_t d = 0; d < 4; d++) {
                    const survey_t *y = &survey[d];
                    #define N SURVEY_FRAMES
                    #define US(t) ((t) * 477 / 100)
                    dbgio_printf("detail %lu quads %6lu  %6lu\n   draw us    %6lu  %6lu\n   cpu us     %6lu  %6lu\n",
                                 d, y->quads / N, y->quads_max, US(y->draw / (N - 1)), US(y->draw_max), US(y->cpu / N), US(y->cpu_max));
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
        vdp1_sync();

        frames++;
        const uint32_t el = _vblanks - t0;
        if (el >= 60) {
            const uint32_t sw = _sweeps;
            /* tenths of a millisecond a frame: 1 tick = 4.77 us */
            #define MS10(t) ((t) * 477 / (frames * 10000))
            const uint32_t l = MS10(t_move), wt = MS10(t_wait), bu = MS10(t_build), v = MS10(t_vdp1);
            if (hud && !table) {
                dbgio_printf("\x1b[H\x1b[2J%lu fps  %lu quads  detail %lu (B)\n"
                             "draw %lu.%lu ms  cpu %lu.%lu (wait %lu.%lu)\n"
                             "bounce %lu/s  dark %lu  X black=%s\n",
                             (frames * 60 + el / 2) / el, quads, _detail, v / 10, v % 10, (l + bu) / 10, (l + bu) % 10, wt / 10, wt % 10,
                             (sw - s0) * 60 / el, _half[0].dark + _half[1].dark, blue ? "BLUE" : "BLACK");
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
