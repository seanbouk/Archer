/*
 * Boot test: does the toolchain work, and does the hardware darken quads the way the design needs?
 *
 *   text   - lighting.c run on the slave against the PC's answer, the bounce rate, the pad.
 *   ramp   - one texture at all 32 levels: 4 palette copies x 8 VDP2 ratio registers.
 *   strip  - an RGB gouraud polygon in the same framebuffer: it must stay at full brightness.
 *   tunnel - a round tunnel unrolled flat, lit by an arrow flying along it. The master does the
 *            arrow's direct light; the slave sweeps the bounce.
 *
 * A holds the arrow still, left/right move it, B turns its light off (the bounce drains away).
 */
#include <yaul.h>
#include <string.h>

#include "lighting.h"
#include "boot_data.h"

#define SCREEN_W 320
#define SCREEN_H 224
#define CRAM_BASE 256           /* past the text's colours; also keeps every pixel's code off 0 (transparent) */

#define RAMP_Y 64
#define RAMP_W 20
#define RAMP_H 34
#define STRIP_Y 136
#define STRIP_H 8
#define TUN_Y 148
#define TUN_W 10
#define TUN_H 9

#define CMDT_COUNT (2 + 32 + 1 + BOOT_PATCHES + 1)

/* Shared between the CPUs: cache-through, so neither sees stale data. */
static int16_t _direct[BOOT_PATCHES * 3] __uncached;
static int16_t _indirect[BOOT_PATCHES * 3] __uncached;
static volatile uint32_t _sweeps __uncached;
static volatile uint32_t _slave_up __uncached;
static volatile uint32_t _go __uncached;

/* Slave only. */
static int16_t _cluster_out[BOOT_CLUSTERS * 3];
static int32_t _cluster_acc[BOOT_CLUSTERS * 3];
static lt_system _lt;

static vdp1_cmdt_t _cmdts[CMDT_COUNT] __aligned(32);
static vdp1_cmdt_list_t _list = { .cmdts = _cmdts, .count = 0 };
static vdp1_vram_partitions_t _vram;
static uint32_t _first_patch_cmdt;
static volatile uint32_t _vblanks;
#ifdef TRACE
#define STAGE(s) do { dbgio_printf(s "\n"); dbgio_flush(); vdp2_sync(); vdp2_sync_wait(); } while (0)
#else
#define STAGE(s)
#endif

static void
_vblank_out(void *work __unused)
{
    _vblanks++;
    smpc_peripheral_intback_issue();
}

/* The bounce, for ever. It waits after the self-test's sweeps until the master has read the answer. */
static void
_slave_entry(void)
{
    _slave_up = 1;
    while (true) {
        if (_sweeps >= BOOT_TEST_SWEEPS && !_go) continue;
        lt_sweep(&_lt);
        _sweeps++;
    }
}

static void
_light_set(uint32_t step, bool on)
{
    const int16_t *d = &boot_direct[step * BOOT_PATCHES];
    for (uint32_t p = 0; p < BOOT_PATCHES; p++) {
        const int16_t v = on ? d[p] : 0;
        _direct[p * 3] = _direct[p * 3 + 1] = _direct[p * 3 + 2] = v;
    }
}

/* A palette quad's one lighting word: ratio register in bits 11-13, palette copy in bits 6-7. */
static inline uint16_t
_level_word(uint32_t level)
{
    const uint32_t copy = level < 28 ? level / 7 : level - 28;
    const uint32_t reg = level < 28 ? level % 7 : 7;
    return (uint16_t)(reg << 11 | (CRAM_BASE + copy * 64));
}

static void
_quad(vdp1_cmdt_t *c, int16_t x, int16_t y, int16_t w, int16_t h, uint32_t tex, uint16_t size, uint32_t level)
{
    /* every index is a colour: no transparent 0, no end codes */
    static const vdp1_cmdt_draw_mode_t mode = {
        .cc_mode = 0, .color_mode = VDP1_CMDT_CM_CB_64, .trans_pixel_disable = 1, .end_code_disable = 1
    };
    const int16_vec2_t v[4] = {
        INT16_VEC2_INITIALIZER(x, y), INT16_VEC2_INITIALIZER(x + w - 1, y),
        INT16_VEC2_INITIALIZER(x + w - 1, y + h - 1), INT16_VEC2_INITIALIZER(x, y + h - 1)
    };
    memset(c, 0, sizeof(*c));
    vdp1_cmdt_distorted_sprite_set(c);
    vdp1_cmdt_draw_mode_set(c, mode);
    vdp1_cmdt_char_base_set(c, (vdp1_vram_t)_vram.texture_base + tex);
    vdp1_cmdt_char_size_set(c, size, size);
    vdp1_cmdt_vtx_set(c, v);
    c->cmd_colr = _level_word(level);
}

static void
_video_init(void)
{
    static const int16_vec2_t clip = INT16_VEC2_INITIALIZER(SCREEN_W - 1, SCREEN_H - 1);
    static const int16_vec2_t local = INT16_VEC2_INITIALIZER(0, 0);

    /* Draw only once a list has fully arrived. libyaul's default (0, auto) starts the VDP1 at the top of
     * every frame, even half way through a copy: new head, old tail, and a gap of missing quads. */
    vdp1_sync_interval_set(-1);

    vdp1_vram_partitions_set(CMDT_COUNT + 8, 8192, 16, 1);
    vdp1_vram_partitions_get(&_vram);
    memcpy((void *)_vram.texture_base, boot_tex, 4096);
    memcpy((uint8_t *)_vram.texture_base + 4096, boot_tiles, 4096);

    volatile uint16_t * const cram = (volatile uint16_t *)VDP2_CRAM(CRAM_BASE * 2);
    for (uint32_t i = 0; i < 256; i++) cram[i] = boot_cram[i];

    /* sprite colour calculation against the black back screen, always on (priority <= 6) */
    vdp2_ioregs_t * const r = vdp2_regs_get();
    uint16_t cc[8];
    for (uint32_t i = 0; i < 8; i++) cc[i] = (uint16_t)(31 - boot_keep[i]);     /* 0 = 31:1, 31 = 0:32 */
    r->spctl = (uint16_t)((r->spctl & ~0x3700) | (6 << 8));
    r->ccrsa = (uint16_t)(cc[1] << 8 | cc[0]);
    r->ccrsb = (uint16_t)(cc[3] << 8 | cc[2]);
    r->ccrsc = (uint16_t)(cc[5] << 8 | cc[4]);
    r->ccrsd = (uint16_t)(cc[7] << 8 | cc[6]);
    r->ccctl |= 0x0040;

    vdp1_cmdt_t *c = _cmdts;
    memset(_cmdts, 0, sizeof(_cmdts));
    vdp1_cmdt_system_clip_coord_set(c);
    vdp1_cmdt_vtx_system_clip_coord_set(c++, clip);
    vdp1_cmdt_local_coord_set(c);
    vdp1_cmdt_vtx_local_coord_set(c++, local);
    for (uint32_t i = 0; i < 32; i++)
        _quad(c++, (int16_t)((i & 15) * RAMP_W), (int16_t)(RAMP_Y + (i >> 4) * RAMP_H), RAMP_W, RAMP_H, 0, 64, i);

    /* the RGB strip: black to orange by gouraud (16 is neutral, so the base is mid-grey) */
    static const vdp1_cmdt_draw_mode_t gouraud = { .cc_mode = 4 };
    const int16_vec2_t v[4] = {
        INT16_VEC2_INITIALIZER(0, STRIP_Y), INT16_VEC2_INITIALIZER(SCREEN_W - 1, STRIP_Y),
        INT16_VEC2_INITIALIZER(SCREEN_W - 1, STRIP_Y + STRIP_H - 1), INT16_VEC2_INITIALIZER(0, STRIP_Y + STRIP_H - 1)
    };
    vdp1_gouraud_table_t * const g = _vram.gouraud_base;
    g->colors[0] = g->colors[3] = RGB1555(1, 0, 0, 0);
    g->colors[1] = g->colors[2] = RGB1555(1, 31, 20, 8);
    vdp1_cmdt_polygon_set(c);
    vdp1_cmdt_color_set(c, RGB1555(1, 16, 16, 16));
    vdp1_cmdt_draw_mode_set(c, gouraud);
    vdp1_cmdt_vtx_set(c, v);
    vdp1_cmdt_gouraud_base_set(c++, (vdp1_vram_t)g);
    _first_patch_cmdt = (uint32_t)(c - _cmdts);
}

/* The unrolled tunnel: one word per quad says how bright; quads too dark to see aren't drawn. */
static uint32_t
_tunnel_draw(void)
{
    vdp1_cmdt_t *c = &_cmdts[_first_patch_cmdt];
    uint32_t p = 0, drawn = 0;
    for (uint32_t v = 0; v < BOOT_NV; v++)
        for (uint32_t u = 0; u < BOOT_NU; u++, p++) {
            uint32_t l = (uint32_t)(_direct[p * 3] + _indirect[p * 3]) >> 5;
            if (l > 128) l = 128;
            const uint32_t level = boot_level[l];
            if (level == 255) continue;
            _quad(c++, (int16_t)(u * TUN_W), (int16_t)(TUN_Y + v * TUN_H), TUN_W, TUN_H,
                  4096 + (((v & 3) << 2 | (u & 3)) << 8), 16, level);
            drawn++;
        }
    memset(c, 0, sizeof(*c));
    vdp1_cmdt_end_set(c++);
    _list.count = (uint16_t)(c - _cmdts);
    return drawn;
}

int
main(void)
{
    dbgio_init();
    dbgio_dev_default_init(DBGIO_DEV_VDP2_ASYNC);
    dbgio_dev_font_load();
    STAGE("1 text up");
    _video_init();
    STAGE("2 video up");

    _lt = (lt_system){
        .num_patches = BOOT_PATCHES, .num_clusters = BOOT_CLUSTERS,
        .link_start = boot_link_start, .link_cluster = boot_link_cluster, .link_weight = boot_link_weight,
        .patch_cluster = boot_patch_cluster, .patch_share = boot_patch_share, .patch_albedo = boot_patch_albedo,
        .direct = _direct, .indirect = _indirect, .cluster_out = _cluster_out, .cluster_acc = _cluster_acc
    };
    lt_reset(&_lt);
    _sweeps = _slave_up = _go = 0;
    _light_set(BOOT_TEST_STEP, true);

    cpu_dual_comm_mode_set(CPU_DUAL_ENTRY_ICI);
    cpu_dual_slave_set(_slave_entry);
    /* an early notify is lost while the slave is still booting: keep poking until it answers */
    while (!_slave_up) {
        cpu_dual_slave_notify();
        for (volatile uint32_t i = 0; i < 2000; i++) { }
    }
    STAGE("3 slave up");
    while (_sweeps < BOOT_TEST_SWEEPS) { }
    STAGE("4 swept");
    uint32_t hash = 2166136261u;
    for (uint32_t i = 0; i < BOOT_PATCHES * 3; i++) hash = (hash ^ (uint16_t)_indirect[i]) * 16777619u;
    _go = 1;

    smpc_peripheral_digital_t pad;
    memset(&pad, 0, sizeof(pad));
    uint32_t rate = 0, frames = 0, fps = 0, t0 = _vblanks, s0 = _sweeps;
    int32_t pos = 0, dir = 1;
    while (true) {
        smpc_peripheral_process();
        smpc_peripheral_digital_port(1, &pad);
        const uint16_t b = pad.pressed.raw;         /* libyaul: "pressed" = down now */

        if (b & PERIPHERAL_DIGITAL_LEFT) pos--;
        else if (b & PERIPHERAL_DIGITAL_RIGHT) pos++;
        else if (!(b & PERIPHERAL_DIGITAL_A)) pos += dir;
#ifdef HOLD_STEP
        pos = HOLD_STEP * 2;                        /* test builds: the arrow still */
#endif
        if (pos <= 0) { pos = 0; dir = 1; }
        if (pos >= BOOT_STEPS * 2 - 1) { pos = BOOT_STEPS * 2 - 1; dir = -1; }
        _light_set((uint32_t)pos >> 1, !(b & PERIPHERAL_DIGITAL_B));
        const uint32_t drawn = _tunnel_draw();

        frames++;
        const uint32_t dt = _vblanks - t0;
        if (dt >= 60) {
            const uint32_t s = _sweeps;
            rate = (s - s0) * 60 / dt;
            fps = frames * 60 / dt;
            s0 = s; t0 += dt; frames = 0;
        }

        dbgio_printf("\x1b[H\x1b[2J"
                     "Archer boot test\n"
                     "lighting.c on the slave: %s\n"
                     " got %08lX  want %08lX\n"
                     "bounce %lu sweeps/s, %u links\n"
                     "frames %lu/s   quads lit %lu/%u\n"
                     "pad %04X (A hold, B dark, < > move)\n",
                     hash == BOOT_TEST_HASH ? "PASS" : "FAIL", hash, (uint32_t)BOOT_TEST_HASH,
                     rate, BOOT_LINKS, fps, drawn, BOOT_PATCHES, b);
        dbgio_flush();

        vdp1_sync_wait();
        vdp1_sync_cmdt_list_put(&_list, 0);
        vdp1_sync_render();
        vdp1_sync();
        vdp2_sync();
        vdp2_sync_wait();
    }
    return 0;
}

void
user_init(void)
{
    smpc_peripheral_init();
    vdp2_tvmd_display_res_set(VDP2_TVMD_INTERLACE_NONE, VDP2_TVMD_HORZ_NORMAL_A, VDP2_TVMD_VERT_224);
    vdp2_cram_mode_set(1);                          /* 2048 colours, 15-bit */
    vdp2_scrn_back_color_set(VDP2_VRAM_ADDR(3, 0x01FFFE), RGB1555(1, 0, 0, 0));
    vdp2_sprite_priority_set(0, 6);
    vdp_sync_vblank_out_set(_vblank_out, NULL);
    vdp2_tvmd_display_set();
    vdp2_sync();
    vdp2_sync_wait();
}
