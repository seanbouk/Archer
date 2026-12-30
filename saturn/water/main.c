/*
 * Spike 5: one flooded room, with a ledge, a pillar and a rock. The water is the VDP2's rotation plane;
 * the reflection is the room drawn again with y negated, at a sprite priority under the water, so the
 * water blends over it and the real room covers both.
 *
 * Both CPUs do half of each frame, as in saturn/tunnel: half the vertices (twice: the room and its reflection),
 * then every other quad. The master also joins the two, moves the plane and lights the water (each 25 cm cell
 * of it picks one of 16 brightnesses); the slave spends what's left of its frame on the bounce.
 *
 * Four ways to darken a quad (B goes round them):
 *   SHARED   - spike 4's: 4 palette copies x 8 colour-calculation ratios. The water needs the colour
 *              calculation too, so reflections get the 4 copies only, and dim rock lets water through.
 *   PAL 31   - 16-colour textures and 31 palette copies. Colour calculation is the water's alone.
 *   PAL 55   - the same with 55, to see whether finer steps show.
 *   GOURAUD  - the same 31, laid out so that a pixel's low 5 bits are its brightness. Gouraud adds to those
 *              bits, so it slides from palette to palette across the quad. Sega's manual doesn't promise what
 *              gouraud does to palette pixels, but the real chip does it.
 *
 * Up/down walk, left/right turn, L/R shoulder look up/down, A or C shoot, X water plane on/off,
 * Z detail, START hides the text, Y surveys (looks round from six places at all four details).
 * Test builds: VIEW=0..5 (stand still in a survey place), HOLD_YAW, HOLD_PITCH (4096ths), DETAIL=0..3,
 * MODE=0..3, WATER=0/1, BRIGHT=n, ONE_CPU, NO_PURGE, AUTO_SHOOT, AUTO_TURN, NO_HUD, SURVEY,
 * SYNC_TEST, WIPE_TEST, NO_WIPE.
 */
#include <yaul.h>
#include <string.h>

#include "mono.h"
#include "water_data.h"

#define CX 160
#define CY 112
#define FOCAL_X 228             /* 70 degrees across */
#define ASPECT_Q28 287609000    /* pixels are taller than wide on a 4:3 screen: y x 1.0714 */
#define EDGE_X 720              /* the view's sides, x/z in Q10, and top and bottom (y before the aspect) */
#define EDGE_Y 471
#define NEAR_Z 123              /* 0.12 m, Q10 */

/* colour RAM: water 0-255 (16 brightnesses x 16), the rock from 256 (loaded for the mode), flat colours, and
 * the text's 16 at 2032 */
#define CRAM_ROCK 256
#define CRAM_FLAT 2016
#define BLACK CRAM_FLAT

#define NBUCKETS 384            /* 12.5 cm of depth each; one set for the reflection, one for the room */
#define MAX_CMDS 2000
#ifdef NO_WIPE
#define FIRST 2                 /* after the clip and the origin */
#else
#define FIRST 3                 /* after the clip, the origin and the wipe */
#endif
#define WIPE_Y 160              /* the VDP1 clears itself in vertical blank only, and runs out of time at line 198 (180 by the book) */
#define NO_CMD 0xFFFF
#define BLOCK 16                /* the CPUs take turns at blocks of commands, so neither waits for the other */
#define UNDER 0x4000            /* colour word: sprite priority 1, below the water */

/* VDP2 memory: A0 the plane's line table and parameters, A1 its characters, B0 its map, B1 the text. The maps have
 * to be so: one may be in A0 or B0 and the other in A1 or B1 (VDP2 manual 3.2). With both in A1 and B1 the real
 * Saturn repeats each line's first letter; Mednafen doesn't mind. */
#define VA_COEFF VDP2_VRAM_ADDR(0, 0x00000)
#define VA_PARAM VDP2_VRAM_ADDR(0, 0x10000)
#define VA_CHARS VDP2_VRAM_ADDR(1, 0x00000)
#define VA_MAP VDP2_VRAM_ADDR(2, 0x00000)
#define WATER_KEEP 10           /* of 32: the water's own colour; the reflection gets the rest */

#ifndef DETAIL
#define DETAIL 2
#endif
enum { SHARED, PAL31, PAL55, GOURAUD, MODES };
#ifndef MODE
#define MODE GOURAUD
#endif
#ifndef WATER
#define WATER 1
#endif

/* split in 4 x 4 nearer than the first distance, in 2 x 2 nearer than the second (Q10) */
static const int32_t _split_z[4][2] = { { 0, 0 }, { 1024, 2560 }, { 2048, 5120 }, { 4096, 10240 } };

typedef struct { int32_t x, y, z; uint32_t code; int16_t sx, sy; } vert_t;
typedef struct { int32_t x, y, z; } vec_t;
typedef struct { uint32_t quads, quads_max, draw, draw_max, cpu, cpu_max; } survey_t;

/* the ledge twice, wading by the pillar, by the rock, and two corners */
static const int16_t _views[6][3] = {   /* x, z (cm), heading */
    { 0, -340, 0 }, { -250, -330, 300 }, { -40, 80, 1024 }, { -90, 250, 3000 }, { 330, 280, 2600 }, { -330, -60, 700 }
};
#define SURVEY_FRAMES (6 * 12)

/* Shared between the CPUs: cache-through. */
static int16_t _indirect[WT_QUADS] __uncached;
static volatile uint32_t _sweeps __uncached;
static volatile uint32_t _slave_up __uncached;
static volatile uint32_t _go __uncached, _gone __uncached;      /* the half-job the slave should do, and has done */
static volatile uint32_t _lit[WT_SHADES] __uncached;            /* a corner's light, with the frame it's for on top */

static int16_t _direct[WT_QUADS], _out[WT_QUADS];       /* slave only */
static lt1_system _lt;

static vdp1_cmdt_t _cmdts[MAX_CMDS] __aligned(32);
static vdp1_cmdt_list_t _list = { .cmdts = _cmdts, .count = 0 };
static vdp1_vram_partitions_t _vram;
/* each CPU's half of the draw list, and its working space */
typedef struct {
    uint16_t head[2][NBUCKETS], tail[2][NBUCKETS];
    uint32_t next, quads, under;        /* the next free command; how many quads, and of the reflection */
    vert_t g[5][5];
    uint8_t lg[5][5];
    struct {                    /* the pass being built: the room or its reflection */
        const vert_t *v;
        const uint16_t *level;
        uint32_t bits;          /* added to the colour word */
        vec_t light;            /* camera space */
    } p;
} __aligned(16) half_t;
static half_t _half[2];
static uint32_t _ncmd, _stamp;
static uint16_t _w_ctrl, _w_pmod, _w_poly, _w_flat, _tex0[2], _lut0, _grd0;
static uint32_t _gt[MAX_CMDS][2];       /* a gouraud table a command */
static vert_t _v[2][WT_VERTS];  /* the room, the reflection */

static vec_t _cam, _light, _vel, _light_cam[2];
static int32_t _s14, _c14, _sp14, _cp14;        /* the camera's heading and tilt (down is positive), Q28 */
static uint32_t _bright;        /* the flame, Q8 */
static uint32_t _detail = DETAIL;
static uint32_t _mode = MODE;
static bool _water = WATER;
static uint32_t _time;

static uint32_t _coeff[224], _param[24];        /* the plane, for the picture being drawn */

static volatile uint32_t _vblanks;
static volatile uint16_t _t_drawn;
static volatile bool _drawn;

static inline int32_t _mulhi(int32_t a, int32_t b) { return (int32_t)(((int64_t)a * b) >> 32); }
static inline int32_t _sin(int32_t a) { return wt_sin[a & 4095]; }
static inline int32_t _cos(int32_t a) { return wt_sin[(a & 4095) + 1024]; }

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
    if (d2 < 1024) g = wt_falloff[d2 >> 2];
    else if (d2 < 16384) g = wt_falloff[256 + (d2 >> 6)];
    else if (d2 < 262144) g = wt_falloff[512 + (d2 >> 10)];
    else return 0;
    const uint64_t e = (uint64_t)((uint32_t)nd >> 14) * g;
    const uint32_t v = (uint32_t)(e >> 16);
    return ((v > 32767 ? 32767 : v) * _bright) >> 8;
}

/* The bounce at a corner: the average of the patches round it. */
static inline __always_inline uint32_t
_bounce(uint32_t i)
{
    const uint16_t * const k = &wt_snear[i * 4];
    return (uint32_t)(_indirect[k[0]] + _indirect[k[1]] + _indirect[k[2]] + _indirect[k[3]]) >> 2;
}

static uint32_t __noinline
_light_corner(uint32_t i)
{
    const int16_t * const c = &wt_spos[i * 3], * const n = &wt_snrm[i * 3];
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

/* ------------------------------------------------------------------ the water */

/* Where each line of the screen meets the water. The plane's map is 32 texels a metre with the room in
 * the second page along and down; a line's coefficient scales a view ray (in pixels) out to the surface. */
static void
_plane_build(void)
{
    const int32_t s = _s14 >> 14, c = _c14 >> 14, sp = _sp14 >> 14, cp = _cp14 >> 14;
    /* k = height x 32 x (244.3 / 228) / (line x cos + 244.3 sin), Q16 */
    const int32_t num = (_cam.y * 2194) << 8;           /* Q16 of texels, and 8 more */
    int32_t den = -112 * (cp >> 6) + ((sp * 3909) >> 10);        /* Q8 */
    for (uint32_t l = 0; l < 224; l++, den += cp >> 6) {
        if (den <= 16) { _coeff[l] = 0x80000000; continue; }
        const int32_t k = num / den;
        _coeff[l] = k > 0x7FFFFF ? 0x80000000 : (uint32_t)k;
    }
    const int32_t tilt = (sp * 15291) >> 14;            /* x 228 / 244.3 */
    uint32_t * const p = _param;
    #define Q16(v) ((uint32_t)(v) << 2)                 /* from Q14 */
    #define MATRIX(v) (Q16(v) & 0x000FFFC0)
    memset(p, 0, sizeof(_param));
    p[0] = ((uint32_t)-160 << 16) & 0x1FFFFFC0;         /* screen x and y of the first dot, and the focal length */
    p[1] = ((uint32_t)-112 << 16) & 0x1FFFFFC0;
    p[2] = 228 << 16;
    p[4] = 1 << 16;                                     /* a line down */
    p[5] = 1 << 16;                                     /* a dot across */
    p[7] = MATRIX(c); p[8] = MATRIX(-((s * tilt) >> 14)); p[9] = MATRIX((s * cp) >> 14);
    p[10] = MATRIX(-s); p[11] = MATRIX(-((c * tilt) >> 14)); p[12] = MATRIX((c * cp) >> 14);
    p[17] = (uint32_t)((768 << 16) + _cam.x * 2048) & 0x3FFFFFC0;
    p[18] = (uint32_t)((768 << 16) + _cam.z * 2048) & 0x3FFFFFC0;
    p[19] = p[20] = 1 << 16;
    p[22] = 1 << 16;                                    /* a coefficient a line */
}

static void
_plane_show(void)
{
    volatile uint32_t * const k = (volatile uint32_t *)VA_COEFF, * const p = (volatile uint32_t *)VA_PARAM;
    for (uint32_t i = 0; i < 24; i++) p[i] = _param[i];
    for (uint32_t i = 0; i < 224; i++) k[i] = _coeff[i];
    /* the ripples: turn each brightness's 15 colours round */
    uint8_t step[16];
    for (uint32_t i = 1; i < 16; i++) step[i] = wt_crest[(i * 4 + _time / 2) % 60];
    volatile uint16_t *cram = (volatile uint16_t *)VDP2_CRAM(0);
    for (uint32_t l = 0; l < 16; l++, cram += 16)
        for (uint32_t i = 1; i < 16; i++) cram[i] = wt_ramp[l * 16 + step[i]];
}

/* The flame's light on each cell of water. In logs, so a cell is a look-up and an add. */
static void
_water_light(void)
{
    static int32_t was_x, was_z, was_g = -9999;
    int32_t h = _light.y >> 5, b = (int32_t)_bright >> 3;
    if (h < 0) h = 0; else if (h > 255) h = 255;
    const int32_t gain = _bright ? wt_logh[h] + wt_logh[b > 255 ? 255 : b] : -4096;
    if (gain == was_g && _light.x == was_x && _light.z == was_z) return;
    was_g = gain; was_x = _light.x; was_z = _light.z;
    /* cells are 25 cm; the distances take the flame's height in too */
    const int32_t fx = _light.x + 8192, fz = _light.z + 8192, hh = (h * h) >> 6;       /* Q4 cells squared: h is 1/32 m */
    volatile uint16_t *map = (volatile uint16_t *)VA_MAP;
    const uint8_t *wet = wt_wet, *span = wt_span;
    for (int32_t j = 0; j < 64; j++, map += 64, wet += 64, span += 2) {
        const int32_t dz = ((j * 256 + 128) - fz) >> 6;                                 /* quarter cells */
        const int32_t base = dz * dz + hh;
        int32_t dx = ((span[0] * 256 + 128) - fx) >> 6;
        const uint32_t row = (uint32_t)(j & 15) << 4;
        for (int32_t i = span[0]; i < span[1]; i++, dx += 4) {
            if (!wet[i]) continue;
            const uint32_t d = (uint32_t)(dx * dx + base) >> 6;
            int32_t v = 0;
            if (d < 1024) {
                v = ((wt_logd[d] + gain) >> 3) + 15 + 2;
                if (v < 0) v = 0; else if (v > 15) v = 15;
            }
            map[i] = (uint16_t)((uint32_t)v << 12 | (row + (i & 15) + 1));
        }
    }
}

static void
_plane_init(void)
{
    volatile uint16_t * const ch = (volatile uint16_t *)VA_CHARS;
    for (uint32_t i = 0; i < WT_CHARS / 2; i++) ch[i] = (uint16_t)(wt_chars[i * 2] << 8 | wt_chars[i * 2 + 1]);
    volatile uint16_t * const map = (volatile uint16_t *)VA_MAP;
    for (uint32_t i = 0; i < 8192; i++) map[i] = 0;     /* the room's page and a blank one: character 0 is clear */

    vdp2_ioregs_t * const r = vdp2_regs_get();
    r->ramctl = (uint16_t)((r->ramctl & 0x7000) | 0x0300 | (1 << 0) | (3 << 2) | (2 << 4));
    r->chctlb &= 0x00FF;                                /* cells, 1 x 1, 16 colours */
    r->pncr = 0xC000 | (1 << 2);                        /* 1 word, 12-bit character numbers from 0x1000 */
    r->plsz = (uint16_t)((r->plsz & 0x00FF) | (2 << 10));        /* a page a plane; nothing past the 4 x 4 */
    r->mpofr = 0;
    uint16_t * const mp = &r->mpabra;
    for (uint32_t i = 0; i < 8; i++) mp[i] = 0x2121;
    mp[2] = 0x2021;                                     /* plane F: the second along, the second down */
    r->rpmd = 0;
    r->rprctl = 0;
    r->ktctl = 0x0001;                                  /* 2-word coefficients scaling x and y */
    r->ktaof = 0;
    r->rptau = 0;
    r->rptal = 0x8000;
    r->craofb &= 0xFFF8;
    r->prir = 5;
    r->prisa = (4 << 8) | 6;                            /* the room 6, the water 5, reflections 4 */
#ifdef SYNC_TEST
    r->ccrr = 0;
#else
    r->ccrr = 31 - WATER_KEEP;
#endif
}

/* who has the colour calculation, and is the water there */
static void
_regs_set(void)
{
    vdp2_ioregs_t * const r = vdp2_regs_get();
    r->bgon = (uint16_t)((r->bgon & ~0x1010) | (_water ? 0x0010 : 0));
    r->ccctl = (uint16_t)((r->ccctl & ~0x0050) | 0x0010 | (_mode == SHARED ? 0x0040 : 0));
}

/* ------------------------------------------------------------------ drawing */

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

/* a direction or an offset, world to camera */
static inline vec_t
_turn(int32_t x, int32_t y, int32_t z)
{
    x <<= 4; y <<= 4; z <<= 4;
    const int32_t f = (_mulhi(x, _s14) + _mulhi(z, _c14)) << 4;
    return (vec_t){ _mulhi(x, _c14) - _mulhi(z, _s14), _mulhi(y, _cp14) + _mulhi(f, _sp14), _mulhi(f, _cp14) - _mulhi(y, _sp14) };
}

static void
_transform(uint32_t from, uint32_t to)
{
    const int16_t *p = &wt_vert[from * 3];
    for (uint32_t i = from; i < to; i++, p += 3) {
        const int32_t dx = (p[0] - _cam.x) << 4, dz = (p[2] - _cam.z) << 4;
        const int32_t x = _mulhi(dx, _c14) - _mulhi(dz, _s14);
        const int32_t f = (_mulhi(dx, _s14) + _mulhi(dz, _c14)) << 4;
        const int32_t fs = _mulhi(f, _sp14), fc = _mulhi(f, _cp14);
        const int32_t y0 = (p[1] - _cam.y) << 4, y1 = (-p[1] - _cam.y) << 4;
        vert_t *v = &_v[0][i];
        v->x = x; v->y = _mulhi(y0, _cp14) + fs; v->z = fc - _mulhi(y0, _sp14);
        _vert_finish(v);
        /* the reflection sways, more the higher it is; still at the waterline, where it meets the rock */
        const int32_t h = p[1] > 1024 ? 1024 : p[1];
        v = &_v[1][i];
        v->x = x + ((_sin((int32_t)(_time * 40) + p[1] * 2 + p[0]) * h) >> 19);
        v->y = _mulhi(y1, _cp14) + fs; v->z = fc - _mulhi(y1, _sp14);
        _vert_finish(v);
    }
}

/* One command, linked into its depth bucket: set 1 is the reflection, drawn first. */
static inline __always_inline vdp1_cmdt_t *
_cmd(half_t *h, uint32_t under, uint32_t bk)
{
    const uint32_t i = h->next;
    h->next = (i + 1) % BLOCK ? i + 1 : i + 1 + BLOCK;
    h->quads++;
    vdp1_cmdt_t * const m = &_cmdts[i];
    if (bk >= NBUCKETS) bk = NBUCKETS - 1;
    uint16_t * const o = &h->head[under][bk];
    if (*o == NO_CMD) h->tail[under][bk] = (uint16_t)i;
    m->cmd_link = (uint16_t)(*o << 2);
    *o = (uint16_t)i;
    return m;
}

static inline uint32_t
_level_of(const uint16_t *level, uint32_t light)
{
    light >>= 2;
    return level[light > 1024 ? 1024 : light];
}

static inline uint8_t
_smooth_of(uint32_t light)
{
    light >>= 2;
    return wt_level_g[light > 1024 ? 1024 : light];
}

static inline __always_inline vdp1_cmdt_t *
_emit(half_t *h, const vert_t *a, const vert_t *b, const vert_t *c, const vert_t *d, uint32_t tex, uint32_t size, uint32_t colr)
{
    if (h->next >= MAX_CMDS - 3 * BLOCK) return &_cmdts[MAX_CMDS - 1];
    vdp1_cmdt_t * const m = _cmd(h, h->p.bits != 0, (uint32_t)(a->z + b->z + c->z + d->z) >> 9);
    m->cmd_colr = (uint16_t)colr;
    if (size) {
        m->cmd_pmod = _w_pmod;
        m->cmd_ctrl = _w_ctrl;
        m->cmd_srca = (uint16_t)(_mode != SHARED ? _tex0[1] + (tex >> 4) : _tex0[0] + (tex >> 3));
        m->cmd_size = (uint16_t)(size >> 3 << 8 | size);
    } else { m->cmd_ctrl = _w_poly; m->cmd_pmod = _w_flat; }
    m->cmd_xa = a->sx; m->cmd_ya = a->sy;
    m->cmd_xb = b->sx; m->cmd_yb = b->sy;
    m->cmd_xc = c->sx; m->cmd_yc = c->sy;
    m->cmd_xd = d->sx; m->cmd_yd = d->sy;
    return m;
}

/* The four corners' brightnesses. The pixels come out of the look-up table at 16, so gouraud's own 16 (no
 * change) is subtracted for us: a corner's value is simply its level. Green and blue stay at 16. */
static inline __always_inline void
_corners(vdp1_cmdt_t *m, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    #define N16 0xC200
    const uint32_t i = (uint32_t)(m - _cmdts);
    _gt[i][0] = (N16 | a) << 16 | N16 | b;
    _gt[i][1] = (N16 | c) << 16 | N16 | d;
    m->cmd_grda = (uint16_t)(_grd0 + i);
}

/* A quad near the camera, as n x n pieces. The pieces are small enough that one reaching behind the
 * near plane is always off the side of the screen, so those are just dropped. */
static inline __always_inline void
_split(half_t *h, uint32_t q, const uint16_t *vi, const uint32_t sh, uint32_t base, uint32_t gain)
{
    vert_t (* const g)[5] = h->g;
    const int32_t n = 1 << sh;
    const vert_t *A = &h->p.v[vi[0]], *B = &h->p.v[vi[1]], *C = &h->p.v[vi[2]], *D = &h->p.v[vi[3]];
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
    const int16_t *nw = &wt_normal[q * 3];
    const bool under = (h->p.bits & UNDER) != 0;
    const bool smooth = _mode == GOURAUD;
    uint8_t (* const lg)[5] = h->lg;
    if (smooth) {
        const uint16_t * const k = &wt_corner[q * 4];
        vec_t cn[4];
        int32_t cb[4];
        for (uint32_t i = 0; i < 4; i++) {
            const int16_t *w = &wt_snrm[k[i] * 3];
            cn[i] = _turn(w[0], under ? -w[1] : w[1], w[2]);
            cb[i] = (int32_t)_bounce(k[i]);
        }
        for (int32_t v = 0; v <= n; v++)
            for (int32_t u = 0; u <= n; u++) {
                const int32_t wa = (n - u) * (n - v), wb = u * (n - v), wc = u * v, wd = (n - u) * v;
                #define MIX(f) ((cn[0].f * wa + cn[1].f * wb + cn[2].f * wc + cn[3].f * wd) >> (2 * sh))
                const vert_t * const o = &g[v][u];
                const uint32_t e = _arrow(MIX(x), MIX(y), MIX(z), h->p.light.x - o->x, h->p.light.y - o->y, h->p.light.z - o->z);
                const uint32_t b = (uint32_t)(cb[0] * wa + cb[1] * wb + cb[2] * wc + cb[3] * wd) >> (2 * sh);
                lg[v][u] = _smooth_of(((e + b) * gain) >> 8);
            }
    }
    const vec_t nc = _turn(nw[0], under ? -nw[1] : nw[1], nw[2]);
    const uint32_t bounce = (uint32_t)_indirect[q];
    const uint16_t *tb = &wt_tex_base[wt_mat[q] * 12 + sh * 5];
    const bool solid = wt_solid[q];
    uint32_t cell = 0;
    for (int32_t v = 0; v < n; v++)
        for (int32_t u = 0; u < n; u++, cell++) {
            const vert_t *a = &g[v][u], *b = a + 1, *c = b + 5, *d = a + 5;
            if ((a->code & b->code & c->code & d->code) || ((a->code | b->code | c->code | d->code) & 16)) continue;
            uint32_t lv;
            const uint8_t * const l = &lg[v][u];
            if (smooth) lv = l[0] | l[1] | l[5] | l[6] ? 0 : 0xFFFF;
            else {
                const uint32_t e = _arrow(nc.x, nc.y, nc.z,
                                      h->p.light.x - ((a->x + b->x + c->x + d->x) >> 2),
                                      h->p.light.y - ((a->y + b->y + c->y + d->y) >> 2),
                                      h->p.light.z - ((a->z + b->z + c->z + d->z) >> 2));
                lv = _level_of(h->p.level, ((e + bounce) * gain) >> 8);
            }
            if (lv == 0xFFFF) {
                if (solid) _emit(h, a, b, c, d, 0, 0, BLACK | (h->p.bits & UNDER));
                continue;
            }
            const int32_t z = a->z;
            const uint32_t colr = base + lv;
            vdp1_cmdt_t *m;
            if (sh == 2) {
                if (z < 4864) m = _emit(h, a, b, c, d, tb[0] + (cell << 8), 16, colr);
                else m = _emit(h, a, b, c, d, tb[1] + (cell << 6), 8, colr);
            } else {
                if (z < 4864) m = _emit(h, a, b, c, d, tb[0] + (cell << 10), 32, colr);
                else if (z < 9728) m = _emit(h, a, b, c, d, tb[1] + (cell << 8), 16, colr);
                else m = _emit(h, a, b, c, d, tb[2] + (cell << 6), 8, colr);
            }
            if (smooth) _corners(m, l[0], l[1], l[6], l[5]);
        }
}

static void __noinline _split4(half_t *h, uint32_t q, const uint16_t *vi, uint32_t base, uint32_t gain) { _split(h, q, vi, 2, base, gain); }
static void __noinline _split2(half_t *h, uint32_t q, const uint16_t *vi, uint32_t base, uint32_t gain) { _split(h, q, vi, 1, base, gain); }

/* The room (under = 0), or its reflection. A quad too dark to see isn't drawn, unless something lit could
 * show behind it: then it's plain black. Every other quad: which ones is fixed, so quads sharing a depth bucket
 * never swap places while you stand still. */
static void
_build(half_t *h, uint32_t odd, uint32_t under)
{
    h->p.v = _v[under];
    h->p.light = _light_cam[under];
    h->p.bits = under ? UNDER : 0;
    h->p.level = _mode == PAL55 ? wt_level_c : _mode != SHARED ? wt_level_b : (under && _water) ? wt_level_copies : wt_level_a;
    const bool smooth = _mode == GOURAUD;
    /* the colour word: a colour bank, or for gouraud a look-up table (2 for the room, 2 for the reflection) */
    const uint32_t mat_step = smooth ? 4 : _mode == PAL55 ? WT_CRAM_C / 2 : _mode == PAL31 ? WT_CRAM_B / 2 : 256;
    const uint32_t base0 = smooth ? _lut0 + (under ? 8 : 0) : (uint32_t)CRAM_ROCK + h->p.bits;
    /* reflections are dim and wavy: a step coarser */
    const uint32_t det = under && _detail ? _detail - 1 : _detail;
    const int32_t z4 = _split_z[det][0], z2 = _split_z[det][1];

    const uint16_t *vi = &wt_quad[odd * 4];
    const int16_t *c = &wt_cen[odd * 3], *n = &wt_normal[odd * 3];
    for (uint32_t q = odd; q < WT_QUADS; q += 2, vi += 8, c += 6, n += 6) {
        const vert_t *A = &h->p.v[vi[0]], *B = &h->p.v[vi[1]], *C = &h->p.v[vi[2]], *D = &h->p.v[vi[3]];
        if (A->code & B->code & C->code & D->code) continue;
        const int32_t cy = under ? -c[1] : c[1], ny = under ? -n[1] : n[1];
        if (n[0] * ((_cam.x - c[0]) >> 2) + ny * ((_cam.y - cy) >> 2) + n[2] * ((_cam.z - c[2]) >> 2) <= 0) continue;
        int32_t z = A->z, zz = A->z;
        if (B->z < z) z = B->z;
        if (C->z < z) z = C->z;
        if (D->z < z) z = D->z;
        if (B->z > zz) zz = B->z;
        if (C->z > zz) zz = C->z;
        if (D->z > zz) zz = D->z;
        uint32_t gain = 256;
        if (under) {            /* the flatter you look across the water, the more it reflects */
            int32_t t = zz > NEAR_Z ? ((_cam.y - cy) << 4) / zz : 63;
            gain = wt_fresnel[t < 0 ? 0 : t > 63 ? 63 : t];
        }
        const uint32_t base = base0 + wt_mat[q] * mat_step;
        if (z < z4 || z < NEAR_Z) { _split4(h, q, vi, base, gain); continue; }
        if (z < z2) { _split2(h, q, vi, base, gain); continue; }
        uint32_t lv, l[4];
        if (smooth) {
            const uint16_t * const k = &wt_corner[q * 4];
            for (uint32_t i = 0; i < 4; i++) l[i] = _smooth_of((_corner(k[i]) * gain) >> 8);
            lv = l[0] | l[1] | l[2] | l[3] ? 0 : 0xFFFF;
        } else {
            const uint32_t e = _arrow(n[0], n[1], n[2], _light.x - c[0], _light.y - c[1], _light.z - c[2]);
            lv = _level_of(h->p.level, (((e > 32767 ? 32767 : e) + (uint32_t)_indirect[q]) * gain) >> 8);
        }
        if (lv == 0xFFFF) {
            if (wt_solid[q]) _emit(h, A, B, C, D, 0, 0, BLACK | h->p.bits);
            continue;
        }
        static const uint8_t size[4] = { 64, 32, 16, 8 };
        const uint32_t k = z < 4864 ? 0 : z < 9728 ? 1 : z < 19456 ? 2 : 3;    /* 48, 24, 12 pixels a metre */
        vdp1_cmdt_t * const m = _emit(h, A, B, C, D, wt_tex_base[wt_mat[q] * 12 + k], size[k], base + lv);
        if (smooth) _corners(m, l[0], l[1], l[2], l[3]);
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
    if (job & 1) { _transform(odd ? WT_VERTS / 2 : 0, odd ? WT_VERTS : WT_VERTS / 2); return; }
    half_t * const h = &_half[odd];
    for (uint32_t i = 0; i < NBUCKETS; i++) h->head[0][i] = h->head[1][i] = NO_CMD;
    h->next = (1 + odd) * BLOCK;
    h->quads = 0;
    _build(h, odd, 1);
    h->under = h->quads;
    _build(h, odd, 0);
}

/* a slice of the bounce, under a third of a millisecond: the arrow's light on every patch, then the gathering */
static void
_bounce_slice(const vec_t *light)
{
    static uint32_t at = 0;
    if (at < WT_QUADS) {
        const uint32_t to = at + 24 > WT_QUADS ? WT_QUADS : at + 24;
        const int16_t *c = &wt_cen[at * 3], *n = &wt_normal[at * 3];
        for (uint32_t q = at; q < to; q++, c += 3, n += 3) {
            const uint32_t e = _arrow(n[0], n[1], n[2], light->x - c[0], light->y - c[1], light->z - c[2]);
            _direct[q] = (int16_t)(e > 32767 ? 32767 : e);
        }
        lt1_send(&_lt, at, to);
        at = to;
    } else {
        const uint32_t p = at - WT_QUADS, to = p + 8 > WT_QUADS ? WT_QUADS : p + 8;
        lt1_gather(&_lt, p, to);
        at = WT_QUADS + to;
        if (to == WT_QUADS) { at = 0; _sweeps++; }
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

static void
_rgb_quad(vdp1_cmdt_t *c, const int16_vec2_t *v, uint32_t grd)
{
    static const vdp1_cmdt_draw_mode_t gouraud = { .cc_mode = 4 };
    const uint16_t link = c->cmd_link;
    memset(c, 0, sizeof(*c));
    vdp1_cmdt_polygon_set(c);
    vdp1_cmdt_color_set(c, RGB1555(1, 16, 16, 16));     /* gouraud's 16 is neutral: the tables are the colours */
    vdp1_cmdt_draw_mode_set(c, gouraud);
    vdp1_cmdt_vtx_set(c, v);
    vdp1_cmdt_gouraud_base_set(c, (vdp1_vram_t)&_vram.gouraud_base[grd]);
    vdp1_cmdt_link_type_set(c, VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);
    c->cmd_link = link;
}

#define DIAMOND(x, y, s, up) { INT16_VEC2_INITIALIZER((int16_t)(x), (int16_t)((y) - (up) * (s))), INT16_VEC2_INITIALIZER((int16_t)((x) + (s)), (int16_t)(y)), \
                               INT16_VEC2_INITIALIZER((int16_t)(x), (int16_t)((y) + (s))), INT16_VEC2_INITIALIZER((int16_t)((x) - (s)), (int16_t)(y)) }

static void
_flames(void)
{
    if (_bright == 0) return;
    if (_light_cam[0].z >= NEAR_Z) {
        vert_t f = { .x = _light_cam[0].x, .y = _light_cam[0].y, .z = _light_cam[0].z };
        _vert_finish(&f);
        if (!f.code) {
            int32_t s = (12 * 1024) / f.z;
            if (s < 2) s = 2;
            if (s > 24) s = 24;
            const uint32_t bk = (uint32_t)f.z >> 7;
            const int16_vec2_t in[4] = DIAMOND(f.sx, f.sy, (s + 1) / 2, 2), out[4] = DIAMOND(f.sx, f.sy, s, 2);
            _rgb_quad(_cmd(&_half[0], 0, bk), in, 1);              /* a bucket is last in, first drawn */
            _rgb_quad(_cmd(&_half[0], 0, bk), out, 0);
        }
    }
    /* its reflection: slivers down the water towards you, swaying. RGB can't go under the water, so flat colours */
    if (_light_cam[1].z >= NEAR_Z) {
        vert_t f = { .x = _light_cam[1].x, .y = _light_cam[1].y, .z = _light_cam[1].z };
        _vert_finish(&f);
        if (f.code & 3) return;
        int32_t s = (12 * 1024) / f.z;
        if (s < 2) s = 2;
        if (s > 24) s = 24;
        const uint32_t bk = (uint32_t)f.z >> 7;
        for (int32_t i = -2; i < 6; i++) {
            const int32_t w = i < 0 ? s + i * s / 3 : s - i * s / 7;
            if (w < 1) continue;
            const int32_t x = f.sx + ((_sin((int32_t)_time * 90 + i * 900) * (s + 2)) >> 16), y = f.sy + i * s * 3 / 4;
            const int32_t hh = s / 3 + 1;
            const int16_vec2_t v[4] = { INT16_VEC2_INITIALIZER((int16_t)x, (int16_t)(y - hh)), INT16_VEC2_INITIALIZER((int16_t)(x + w), (int16_t)y),
                                        INT16_VEC2_INITIALIZER((int16_t)x, (int16_t)(y + hh)), INT16_VEC2_INITIALIZER((int16_t)(x - w), (int16_t)y) };
            vdp1_cmdt_t * const m = _cmd(&_half[0], 1, bk);
            m->cmd_ctrl = _w_poly; m->cmd_pmod = _w_flat;
            m->cmd_colr = (uint16_t)(UNDER | (CRAM_FLAT + (i < 0 ? 2 : i < 3 ? 1 : 2)));
            vdp1_cmdt_vtx_set(m, v);
        }
    }
}

/* Join the buckets far to near: the reflection, then the room, then the hands' stand-in. */
static void
_finish(void)
{
    uint16_t *link = &_cmdts[FIRST - 1].cmd_link;
    for (int32_t u = 1; u >= 0; u--)
        for (int32_t b = NBUCKETS - 1; b >= 0; b--)
            for (uint32_t k = 0; k < 2; k++) {
                if (_half[k].head[u][b] == NO_CMD) continue;
                *link = (uint16_t)(_half[k].head[u][b] << 2);
                link = &_cmdts[_half[k].tail[u][b]].cmd_link;
            }
    _ncmd = _half[0].next > _half[1].next ? _half[0].next : _half[1].next;
    *link = (uint16_t)(_ncmd << 2);
    static const int16_vec2_t hand[4] = {
        INT16_VEC2_INITIALIZER(236, 176), INT16_VEC2_INITIALIZER(284, 164),
        INT16_VEC2_INITIALIZER(319, 223), INT16_VEC2_INITIALIZER(224, 223)
    };
    _cmdts[_ncmd].cmd_link = (uint16_t)((_ncmd + 1) << 2);
    _rgb_quad(&_cmdts[_ncmd++], hand, 2);
    memset(&_cmdts[_ncmd], 0, sizeof(vdp1_cmdt_t));
    vdp1_cmdt_end_set(&_cmdts[_ncmd++]);
    _list.count = (uint16_t)_ncmd;
}

static void
_video_init(void)
{
    static const int16_vec2_t clip = INT16_VEC2_INITIALIZER(319, 223);
    static const int16_vec2_t local = INT16_VEC2_INITIALIZER(0, 0);

    /* draw only once a list has fully arrived (see saturn/boot) */
    vdp1_sync_interval_set(-1);
    vdp1_vram_partitions_set(MAX_CMDS + 8, (WT_TEX_A + WT_TEX_B + 31) & ~31, MAX_CMDS + 4, 4);
    vdp1_vram_partitions_get(&_vram);
    memcpy((void *)_vram.texture_base, wt_tex_a, WT_TEX_A);
    memcpy((void *)((uintptr_t)_vram.texture_base + WT_TEX_A), wt_tex_b, WT_TEX_B);
    _tex0[0] = (uint16_t)(((uintptr_t)_vram.texture_base >> 3) & 0xFFFF);
    _tex0[1] = (uint16_t)(_tex0[0] + WT_TEX_A / 8);
    static const rgb1555_t g[3][4] = {
        { RGB1555_INITIALIZER(1, 20, 5, 0), RGB1555_INITIALIZER(1, 31, 14, 2), RGB1555_INITIALIZER(1, 31, 18, 4), RGB1555_INITIALIZER(1, 31, 14, 2) },
        { RGB1555_INITIALIZER(1, 31, 20, 6), RGB1555_INITIALIZER(1, 31, 28, 14), RGB1555_INITIALIZER(1, 31, 31, 26), RGB1555_INITIALIZER(1, 31, 28, 14) },
        { RGB1555_INITIALIZER(1, 14, 8, 4), RGB1555_INITIALIZER(1, 31, 21, 12), RGB1555_INITIALIZER(1, 12, 7, 4), RGB1555_INITIALIZER(1, 3, 2, 1) }
    };
    for (uint32_t i = 0; i < 3; i++)
        for (uint32_t k = 0; k < 4; k++) _vram.gouraud_base[i].colors[k] = g[i][k];

    volatile uint16_t * const cram = (volatile uint16_t *)VDP2_CRAM(0);
    /* gouraud's look-up tables: a texel's 16 colours at the middle brightness, for each material, then again
     * for the reflection. The low 5 bits are the brightness, the next 4 the colour. */
    _lut0 = (uint16_t)(((uintptr_t)_vram.clut_base >> 3) & 0xFFFF);
    _grd0 = (uint16_t)((((uintptr_t)&_vram.gouraud_base[4]) >> 3) & 0xFFFF);
    volatile uint16_t * const lut = (volatile uint16_t *)_vram.clut_base;
    for (uint32_t i = 0; i < 64; i++) lut[i] = (uint16_t)((i & 32 ? UNDER : 0) | (CRAM_ROCK + (i & 31) * 32 + 16));
    cram[BLACK] = 0x8000;
    cram[CRAM_FLAT + 1] = 0x8000 | 18 << 10 | 30 << 5 | 31;
    cram[CRAM_FLAT + 2] = 0x8000 | 3 << 10 | 16 << 5 | 31;

    /* sprite colour calculation against the black back screen; ratio 0 = 31:1, 31 = 0:32 */
    vdp2_ioregs_t * const r = vdp2_regs_get();
    r->spctl = (uint16_t)((r->spctl & ~0x3700) | (6 << 8));
    r->ccrsa = (uint16_t)((31 - wt_keep[1]) << 8 | (31 - wt_keep[0]));
    r->ccrsb = (uint16_t)((31 - wt_keep[3]) << 8 | (31 - wt_keep[2]));
    r->ccrsc = (uint16_t)((31 - wt_keep[5]) << 8 | (31 - wt_keep[4]));
    r->ccrsd = (uint16_t)((31 - wt_keep[7]) << 8 | (31 - wt_keep[6]));
    _plane_init();
    _regs_set();
    vdp2_sync();                    /* sends the registers */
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
}

/* the mode's palettes */
static void
_colours_set(void)
{
    static const struct { const uint16_t *c; uint32_t n; } set[MODES] = {
        { wt_cram_a, 512 }, { wt_cram_b, WT_CRAM_B }, { wt_cram_c, WT_CRAM_C }, { wt_cram_g, WT_CRAM_G }
    };
    volatile uint16_t * const cram = (volatile uint16_t *)VDP2_CRAM(CRAM_ROCK * 2);
    for (uint32_t i = 0; i < set[_mode].n; i++) cram[i] = set[_mode].c[i];
}

/* the words every rock quad shares: every index is a colour (no transparent 0, no end codes) */
static void
_words_set(void)
{
    const vdp1_cmdt_draw_mode_t mode = {
        .cc_mode = _mode == GOURAUD ? 4 : 0,
        .color_mode = _mode == GOURAUD ? VDP1_CMDT_CM_CLUT_16 : _mode == SHARED ? VDP1_CMDT_CM_CB_64 : VDP1_CMDT_CM_CB_16,
        .trans_pixel_disable = 1, .end_code_disable = 1
    };
    vdp1_cmdt_t t;
    memset(&t, 0, sizeof(t));
    vdp1_cmdt_distorted_sprite_set(&t);
    vdp1_cmdt_draw_mode_set(&t, mode);
    vdp1_cmdt_link_type_set(&t, VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);
    _w_ctrl = t.cmd_ctrl;
    _w_pmod = t.cmd_pmod;
    memset(&t, 0, sizeof(t));
    vdp1_cmdt_polygon_set(&t);
    vdp1_cmdt_link_type_set(&t, VDP1_CMDT_LINK_TYPE_JUMP_ASSIGN);
    _w_poly = t.cmd_ctrl;
    static const vdp1_cmdt_draw_mode_t flat = { .trans_pixel_disable = 1, .end_code_disable = 1 };
    vdp1_cmdt_draw_mode_set(&t, flat);
    _w_flat = t.cmd_pmod;
}

/* ------------------------------------------------------------------ the arrow, and where you can walk */

enum { HELD, FLYING, OUT, LIGHTING };

/* Has it met the water, or a wall? Behind (or within 8 cm of) a quad whose middle is under 0.9 m away. */
static bool
_hit(const vec_t *p)
{
    if (p->y < 30 || p->y > 4700) return true;
    const int16_t *c = wt_cen, *n = wt_normal;
    for (uint32_t q = 0; q < WT_QUADS; q++, c += 3, n += 3) {
        const int32_t dx = p->x - c[0], dy = p->y - c[1], dz = p->z - c[2];
        if (dx > 922 || dx < -922 || dz > 922 || dz < -922) continue;
        if (dx * dx + dy * dy + dz * dz > 850000) continue;
        if (n[0] * dx + n[1] * dy + n[2] * dz < 82 * 16384) return true;
    }
    return false;
}

static bool
_clear(int32_t x, int32_t z)
{
    const int32_t px = x - WT_PILLAR_X, pz = z - WT_PILLAR_Z, sx = x - WT_STUMP_X, sz = z - WT_STUMP_Z;
    if (px * px + pz * pz < 1400 * 1400 || sx * sx + sz * sz < 1400 * 1400 || z < -5000) return false;
    /* the wall, 0.9 m in: the nearest of its 64 directions */
    int32_t best = -0x7FFFFFFF, at = 0;
    for (int32_t i = 0; i < 64; i++) {
        const int32_t d = x * _cos(i * 64) + z * _sin(i * 64);
        if (d > best) { best = d; at = i; }
    }
    return (best >> 14) < wt_wall_r[at] - 920;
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
    _words_set();
    _colours_set();

    _lt = (lt1_system){
        .num_patches = WT_QUADS, .link_start = wt_link_start, .link_patch = wt_link_patch, .link_weight = wt_link_weight,
        .direct = _direct, .indirect = _indirect, .out = _out
    };
    for (uint32_t q = 0; q < WT_QUADS; q++) _indirect[q] = 0;
    for (uint32_t i = 0; i < WT_SHADES; i++) _lit[i] = 0;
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
    int32_t yaw = _views[0][2], pitch = 0, state = HELD, fade = 256;
    _cam.x = _views[0][0] * 1024 / 100;
    _cam.z = _views[0][1] * 1024 / 100;
    uint32_t last = _vblanks, t0 = last, s0 = 0, frames = 0;
    uint32_t t_move = 0, t_wait = 0, t_build = 0, t_vdp1 = 0, t_water = 0, t_waters = 0, quads = 0;
    uint16_t was = 0;
    bool hud = true, table = false;
    int32_t sv = -1, keep_x = 0, keep_z = 0, keep_yaw = 0, keep_pitch = 0;
    uint32_t keep_detail = DETAIL;
    static survey_t survey[4];
#ifdef SURVEY
    sv = 0;
    keep_x = _cam.x; keep_z = _cam.z;
#endif
#ifdef NO_HUD
    hud = false;
#endif

    static const char * const names[MODES] = { "SHARED", "PAL 31", "PAL 55", "GOURAUD" };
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
        _time = now;

        if (b & PERIPHERAL_DIGITAL_LEFT) yaw -= 15 * dt;
        if (b & PERIPHERAL_DIGITAL_RIGHT) yaw += 15 * dt;
        if (b & PERIPHERAL_DIGITAL_L) pitch -= 10 * dt;
        if (b & PERIPHERAL_DIGITAL_R) pitch += 10 * dt;
        if (hit & PERIPHERAL_DIGITAL_Z) _detail = (_detail + 1) & 3;
        if (hit & PERIPHERAL_DIGITAL_START) {
            hud = !hud;
            if (!hud) { dbgio_printf("\x1b[H\x1b[2J"); dbgio_flush(); vdp2_sync(); }
        }
        bool swap = false;
        if (hit & PERIPHERAL_DIGITAL_B) { _mode = (_mode + 1) % MODES; _words_set(); swap = true; }
        if (hit & PERIPHERAL_DIGITAL_X) { _water = !_water; swap = true; }
        bool shoot = (hit & (PERIPHERAL_DIGITAL_A | PERIPHERAL_DIGITAL_C)) != 0;
#ifdef AUTO_SHOOT
        shoot = true;
#endif
#ifdef AUTO_TURN
        yaw += 15 * dt;
#endif
#ifdef VIEW
        _cam.x = _views[VIEW][0] * 1024 / 100; _cam.z = _views[VIEW][1] * 1024 / 100;
  #ifndef AUTO_TURN
        yaw = _views[VIEW][2];
  #endif
#endif
#ifdef HOLD_YAW
        yaw = HOLD_YAW;
#endif
#ifdef HOLD_PITCH
        pitch = HOLD_PITCH;
#endif
#ifdef SYNC_TEST        /* nod every picture, under solid water: a reflection showing means the plane came late or early */
        pitch = frames & 1 ? 220 : 60;
#endif
        if (table && hit) table = false;
        if (sv < 0 && (hit & PERIPHERAL_DIGITAL_Y) && state == HELD) {
            sv = 0; keep_x = _cam.x; keep_z = _cam.z; keep_yaw = yaw; keep_pitch = pitch; keep_detail = _detail;
        }
        if (sv >= 0) {
            _detail = (uint32_t)(sv / SURVEY_FRAMES);
            const int32_t i = sv % SURVEY_FRAMES;
            _cam.x = _views[i / 12][0] * 1024 / 100; _cam.z = _views[i / 12][1] * 1024 / 100;
            yaw = (i % 12) * 4096 / 12;
            pitch = 0;
            shoot = false;
        }
        if (pitch < -500) pitch = -500;
        if (pitch > 500) pitch = 500;

        const uint16_t f0 = cpu_frt_count_get();
        const int32_t s = _sin(yaw), c = _cos(yaw), sp = _sin(pitch), cp = _cos(pitch);
        const int32_t go = (b & PERIPHERAL_DIGITAL_UP ? 34 * dt : 0) - (b & PERIPHERAL_DIGITAL_DOWN ? 34 * dt : 0);     /* 2 m/s */
        if (go && sv < 0) {     /* slide along what's in the way */
            const int32_t x = _cam.x + ((s * go) >> 14), z = _cam.z + ((c * go) >> 14);
            if (_clear(x, z)) { _cam.x = x; _cam.z = z; }
            else if (_clear(x, _cam.z)) _cam.x = x;
            else if (_clear(_cam.x, z)) _cam.z = z;
        }
        /* eyes 1.5 m over the ledge (0.3 m above the water), or the bed (0.5 m under it) */
        int32_t depth = (_cam.z + 2660) * 820 / 1024;
        if (depth < 0) depth = 0; else if (depth > 820) depth = 820;
        _cam.y = 1843 - depth;
        _s14 = s << 14; _c14 = c << 14; _sp14 = sp << 14; _cp14 = cp << 14;

        const vec_t fwd = { (s * cp) >> 14, -sp, (c * cp) >> 14 };
        if (state == HELD || state == LIGHTING) {               /* 0.35 right, 0.25 down, 0.5 forward */
            _light.x = _cam.x + ((c * 358 + fwd.x * 512) >> 14);
            _light.y = _cam.y - 256 + ((fwd.y * 512) >> 14);
            _light.z = _cam.z + ((fwd.z * 512 - s * 358) >> 14);
        }
        if (state == HELD && shoot) {                           /* 26 m/s */
            state = FLYING;
            _vel.x = (fwd.x * 444) >> 14; _vel.y = 10 + ((fwd.y * 444) >> 14); _vel.z = (fwd.z * 444) >> 14;
        } else if (state == FLYING) {
            for (int32_t i = 0; i < dt * 2 && state == FLYING; i++) {
                const vec_t n = { _light.x + _vel.x / 2, _light.y + _vel.y / 2, _light.z + _vel.z / 2 };
                if (_hit(&n)) { state = OUT; fade = 256; } else _light = n;
            }
            static int32_t fall = 0;
            fall += dt;
            while (fall >= 4) { _vel.y -= 3; fall -= 4; }       /* 2.5 m/s2: it's an arrow, not a stone */
        } else if (state == OUT) {
            fade -= 8 * dt;
            if (fade <= 0) { fade = 0; state = LIGHTING; }
        } else if (state == LIGHTING) {
            fade += 14 * dt;
            if (fade >= 256) { fade = 256; state = HELD; }
        }
        _bright = (uint32_t)fade;
#ifdef BRIGHT            /* hold the flame, of 256: how the dark parts go */
        _bright = BRIGHT;
#elif !defined VIEW
        _bright = (_bright * (uint32_t)(256 + ((_sin((int32_t)(now * 142)) * 18 + _sin((int32_t)(now * 323)) * 13) >> 14))) >> 8;
#endif
        _light_cam[0] = _turn(_light.x - _cam.x, _light.y - _cam.y, _light.z - _cam.z);
        _light_cam[1] = _turn(_light.x - _cam.x, -_light.y - _cam.y, _light.z - _cam.z);

        _stamp = _stamp % 32767 + 1;
        t_wait += _do_job();
        const uint16_t f1 = cpu_frt_count_get();
        t_wait += _do_job();
        _flames();
        quads = _half[0].quads + _half[1].quads;
#ifdef WIPE_TEST        /* half a second full, then half with nothing but the hand: what's left of the first wasn't cleared */
        for (uint32_t k = 0; k < 2; k++) {
            for (uint32_t i = 0; i < NBUCKETS; i++) _half[k].head[0][i] = _half[k].head[1][i] = NO_CMD;
            _half[k].next = (1 + k) * BLOCK;
        }
        if (_vblanks & 32) {
            const vert_t w[4] = { { .z = 1024, .sx = 0, .sy = 0 }, { .z = 1024, .sx = 319, .sy = 0 }, { .z = 1024, .sx = 319, .sy = 223 }, { .z = 1024, .sx = 0, .sy = 223 } };
            _emit(&_half[0], &w[0], &w[1], &w[2], &w[3], 0, 0, CRAM_FLAT + 2);
        }
#endif
        _finish();
        _plane_build();
        const uint16_t f2 = cpu_frt_count_get();
        t_move += (uint16_t)(f1 - f0);
        t_build += (uint16_t)(f2 - f1);

        vdp1_sync_wait();                                       /* the last list is drawn, and up on the screen */
        static uint16_t t_start = 0;
        const uint32_t took = _drawn ? (uint16_t)(_t_drawn - t_start) : 0;
        t_vdp1 += took;
        if (sv >= 0) {
            survey_t * const w = &survey[_detail];
            const uint32_t cpu = (uint16_t)(f2 - f0) + t_water;     /* the water's is the frame before's */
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
                _cam.x = keep_x; _cam.z = keep_z; yaw = keep_yaw; pitch = keep_pitch; _detail = keep_detail;
                dbgio_printf("\x1b[H\x1b[2JSURVEY %-7s average   worst\n", names[_mode]);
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
        const uint16_t f3 = cpu_frt_count_get();
        /* The plane has to change with the picture it was worked out for: this list shows after the next wait. */
        static uint32_t next_c[224], next_p[24];
        static bool ready = false;
        if (ready) {
            uint32_t tmp[24];
            memcpy(tmp, _param, sizeof(tmp)); memcpy(_param, next_p, sizeof(tmp)); memcpy(next_p, tmp, sizeof(tmp));
            for (uint32_t i = 0; i < 224; i++) { const uint32_t t = _coeff[i]; _coeff[i] = next_c[i]; next_c[i] = t; }
            _plane_show();
        } else { memcpy(next_c, _coeff, sizeof(next_c)); memcpy(next_p, _param, sizeof(next_p)); ready = true; }
        _water_light();
        t_water = (uint16_t)(cpu_frt_count_get() - f3);
        t_waters += t_water;

        vdp1_sync_cmdt_list_put(&_list, 0);
        vdp1_sync_put_wait();
        if (_mode == GOURAUD) {
            volatile uint32_t *o = (volatile uint32_t *)&_vram.gouraud_base[4 + FIRST];
            for (uint32_t i = FIRST; i < _ncmd; i++) { *o++ = _gt[i][0]; *o++ = _gt[i][1]; }
        }
        _drawn = false;
        t_start = cpu_frt_count_get();
        vdp1_sync_render();
        vdp1_sync();
        if (swap) { _regs_set(); _colours_set(); vdp2_sync(); }

        frames++;
        const uint32_t el = _vblanks - t0;
        if (el >= 60) {
            const uint32_t sw = _sweeps;
            /* tenths of a millisecond a frame: 1 tick = 4.77 us */
            #define MS10(t) ((t) * 477 / (frames * 10000))
            const uint32_t l = MS10(t_move), wt = MS10(t_wait), bu = MS10(t_build), v = MS10(t_vdp1), wa = MS10(t_waters);
            if (hud && !table) {
                dbgio_printf("\x1b[H\x1b[2J%lu fps  %lu quads (%lu mirrored)\n"
                             "draw %lu.%lu cpu %lu.%lu (wait %lu.%lu) water %lu.%lu\n"
                             "B %s  X water %s  Z detail %lu  %lu/s\n",
                             (frames * 60 + el / 2) / el, quads, _half[0].under + _half[1].under, v / 10, v % 10, (l + bu) / 10, (l + bu) % 10, wt / 10, wt % 10, wa / 10, wa % 10,
                             names[_mode], _water ? "on" : "off", _detail, (sw - s0) * 60 / el);
                dbgio_flush();
                vdp2_sync();
            }
            s0 = sw; t0 += el; frames = 0;
            t_move = t_wait = t_build = t_vdp1 = t_waters = 0;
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
