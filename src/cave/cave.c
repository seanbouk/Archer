#include "cave.h"

#define ROCK (-4096)

static bool
_in(const cv_loaded *l, vec_t p, int32_t *x, int32_t *y, int32_t *z)
{
    const cv_index * const i = l->ix;
    if (!i) return false;
    *x = p.x - i->org[0] - i->box[0];
    *y = p.y - i->org[1] - i->box[1];
    *z = p.z - i->org[2] - i->box[2];
    return *x >= 0 && *y >= 0 && *z >= 0 && *x < (i->grid[0] - 1) << 9 && *y < (i->grid[1] - 1) << 9 && *z < (i->grid[2] - 1) << 9;
}

static int32_t
_field(const cv_loaded *l, int32_t x, int32_t y, int32_t z)
{
    const cv_index * const i = l->ix;
    const int32_t nz = i->grid[2], nyz = i->grid[1] * nz;
    const int8_t * const g = (const int8_t *)l->blob + i->grid_at + (x >> 9) * nyz + (y >> 9) * nz + (z >> 9);
    x &= 511; y &= 511; z &= 511;
    #define ALONG_Z(o) (g[o] * 512 + (g[(o) + 1] - g[o]) * z)                       /* Q9 */
    const int32_t a = ALONG_Z(0), b = ALONG_Z(nz), c = ALONG_Z(nyz), d = ALONG_Z(nyz + nz);
    const int32_t e = a + (((b - a) * y) >> 9), f = c + (((d - c) * y) >> 9);
    return (e + (((f - e) * x) >> 9)) >> 4;                                          /* 1/32 m, Q9 -> Q10 m */
}

int32_t
cv_dist(const cv_world *w, vec_t p)
{
    int32_t x, y, z;
    if (_in(&w->at[w->here], p, &x, &y, &z)) return _field(&w->at[w->here], x, y, z);
    for (uint32_t i = 0; i < CV_MAX_LOAD; i++)
        if (_in(&w->at[i], p, &x, &y, &z)) return _field(&w->at[i], x, y, z);
    return ROCK;
}

/* Steps along by how far the nearest rock is, so it's quick in the open. The nearest point of the field will do until
 * something's close. */
uint32_t
cv_clear(const cv_world *w, uint32_t at, vec_t a, vec_t b)
{
    const int32_t dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
    int32_t l = dx < 0 ? -dx : dx, m = dy < 0 ? -dy : dy, n = dz < 0 ? -dz : dz, s;
    if (l < m) { s = l; l = m; m = s; }
    if (l < n) { s = l; l = n; n = s; }
    const int32_t len = l + ((m + n) * 5 >> 4);             /* near enough */
    if (len < 500 || len > 32767) return len < 500 ? 256 : 0;
    const int32_t per = (65536 << 6) / len, end = 65536 - ((400 * per) >> 6);
    const cv_loaded *g = &w->at[at];
    int32_t ox = 0, oy = 0, oz = 0, nz = 0, nyz = 0, clear = 256;
    uint32_t sx = 0, sy = 0, sz = 0;
    const int8_t *f = 0;
    for (int32_t t = 0; t < end; ) {
        int32_t x = a.x + ((dx * (t >> 1)) >> 15), y = a.y + ((dy * (t >> 1)) >> 15), z = a.z + ((dz * (t >> 1)) >> 15);
        if ((uint32_t)(x - ox) >= sx || (uint32_t)(y - oy) >= sy || (uint32_t)(z - oz) >= sz) {     /* into another chunk's field */
            const vec_t p = { x, y, z };
            int32_t u, v, q;
            if (f || !_in(g, p, &u, &v, &q)) {
                uint32_t i = 0;
                while (i < CV_MAX_LOAD && !_in(&w->at[i], p, &u, &v, &q)) i++;
                if (i == CV_MAX_LOAD) { t += (1024 * per) >> 6; sx = 0; continue; }
                g = &w->at[i];
            }
            const cv_index * const i = g->ix;
            ox = x - u; oy = y - v; oz = z - q;
            sx = (uint32_t)(i->grid[0] - 1) << 9; sy = (uint32_t)(i->grid[1] - 1) << 9; sz = (uint32_t)(i->grid[2] - 1) << 9;
            nz = i->grid[2]; nyz = i->grid[1] * nz;
            f = (const int8_t *)g->blob + i->grid_at;
        }
        x -= ox; y -= oy; z -= oz;
        int32_t d = f[((x + 256) >> 9) * nyz + ((y + 256) >> 9) * nz + ((z + 256) >> 9)] << 5;
        if (d < 600) {
            d = _field(g, x, y, z);
            if (d < -60) return 0;
            if (d * 2 + 120 < clear) clear = d * 2 + 120;
        } else d -= 300;
        t += ((d > 250 ? d : 250) * per) >> 6;
    }
    return (uint32_t)clear;
}

static uint32_t
_spot(const cv_loaded *l, vec_t p)
{
    int32_t x, y, z;
    if (!_in(l, p, &x, &y, &z)) return 255;
    const cv_index * const i = l->ix;
    return l->blob[i->own_at + (uint32_t)(((x >> 10) * i->own[1] + (y >> 10)) * i->own[2] + (z >> 10))];
}

uint32_t
cv_find(const cv_world *w, vec_t p, uint32_t *spot)
{
    uint32_t s = _spot(&w->at[w->here], p);
    if (s != 255) { *spot = s; return w->here; }
    for (uint32_t i = 0; i < CV_MAX_LOAD; i++)
        if ((s = _spot(&w->at[i], p)) != 255) { *spot = s; return i; }
    return w->here;
}

#define HIP 768                 /* the body is a ball at each of these heights: it's what decides */
#define HIP_R 440               /* which slopes are too steep (about 50 degrees) and what's too narrow */
#define HEAD 1500
#define HEAD_R 300
#define STEP_DOWN 410           /* further than this below your feet is a drop */
#define GRAVITY 3               /* Q10 metres a tick, each tick: about 10 m/s2 */

static bool
_push(const cv_world *w, cv_walker *k, int32_t up, int32_t r)
{
    const vec_t p = { k->p.x, k->p.y + up, k->p.z };
    const int32_t d = cv_dist(w, p);
    if (d >= r) return false;
    const vec_t px = { p.x + 200, p.y, p.z }, nx = { p.x - 200, p.y, p.z }, pz = { p.x, p.y, p.z + 200 }, nz = { p.x, p.y, p.z - 200 };
    const int32_t gx = cv_dist(w, px) - cv_dist(w, nx), gz = cv_dist(w, pz) - cv_dist(w, nz);
    /* along the ground only. The gradient's flat part is short on slopes, so divide by its square, within reason. */
    int32_t g2 = (gx * gx + gz * gz) / 400;
    if (g2 < 100) g2 = 100;
    int32_t mx = (r - d) * gx / g2, mz = (r - d) * gz / g2;
    if (mx > 100) mx = 100; else if (mx < -100) mx = -100;
    if (mz > 100) mz = 100; else if (mz < -100) mz = -100;
    k->p.x += mx; k->p.z += mz;
    return true;
}

/* the ground under the hips: down through the field, no further than `most` below the feet */
static int32_t
_ground(const cv_world *w, const cv_walker *k, int32_t most)
{
    vec_t p = { k->p.x, k->p.y + HIP, k->p.z };
    for (uint32_t i = 0; i < 16 && p.y > k->p.y - most; i++) {
        const int32_t d = cv_dist(w, p);
        if (d < 12) break;
        p.y -= d;
    }
    return p.y;
}

void
cv_walk(const cv_world *w, cv_walker *k, int32_t dx, int32_t dz)
{
    const cv_walker was = *k;
    k->p.x += dx; k->p.z += dz;
    for (uint32_t i = 0; i < 3; i++) {
        const bool a = _push(w, k, HIP, HIP_R), b = _push(w, k, HEAD, HEAD_R);
        if (!a && !b) break;
    }
    /* never through anything: if it still doesn't fit, it didn't happen */
    const vec_t hip = { k->p.x, k->p.y + HIP, k->p.z };
    if (cv_dist(w, hip) < HIP_R / 2) { k->p.x = was.p.x; k->p.z = was.p.z; }

    if (k->falling) {
        k->vy -= GRAVITY;
        if (k->vy < -200) k->vy = -200;
        const int32_t g = _ground(w, k, 300);
        k->p.y += k->vy;
        if (k->p.y <= g) { k->p.y = g; k->vy = 0; k->falling = false; }
        return;
    }
    const int32_t g = _ground(w, k, STEP_DOWN);
    if (g < k->p.y - STEP_DOWN) { k->falling = true; k->vy = 0; return; }
    /* ease up and down small bumps, so the view doesn't jolt */
    const int32_t e = g - k->p.y;
    k->p.y += e > 64 || e < -64 ? e / 2 : (e + (e > 0 ? 3 : 0)) >> 2;
}
