/*
 * Walks everywhere in the cave with the game's own code (src/cave/cave.c), loading chunks as the game does, and
 * checks that every place you can get to has a way to every node: you can always walk out.
 * Usage: tools/cave/walk_test.sh
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "cave.h"
#include "cave_data.h"

#define MOST 60000
#define DIRS 16
static uint8_t *dat;
static cv_world w;
static struct { cv_walker k; int32_t here; } st[MOST];
static int32_t to[MOST][DIRS], n;
static uint8_t ok[MOST];
static int32_t hash[1 << 18];

static void enter(int32_t c)
{
    memset(&w, 0, sizeof(w));
    for (int i = 0; i < cv_chunk[c].loads; i++) {
        const cv_index *x = &cv_chunk[cv_chunk[c].load[i]];
        w.at[i] = (cv_loaded){ x, dat + x->sector * 2048 };
    }
}

static int32_t state(const cv_walker *k, int32_t here)
{
    const int32_t x = k->p.x >> 9, y = (k->p.y + 256) >> 10, z = k->p.z >> 9;
    uint32_t h = (uint32_t)(x * 73856093 ^ y * 19349663 ^ z * 83492791) & 0x3FFFF;
    for (; hash[h]; h = (h + 1) & 0x3FFFF) {
        const vec_t q = st[hash[h] - 1].k.p;
        if (q.x >> 9 == x && (q.y + 256) >> 10 == y && q.z >> 9 == z) return hash[h] - 1;
    }
    if (n == MOST) { printf("too many places\n"); exit(1); }
    st[n].k = *k; st[n].here = here; hash[h] = ++n;
    return n - 1;
}

int main(int argc, char **argv)
{
    static const int c16[DIRS] = { 16,15,11,6,0,-6,-11,-15,-16,-15,-11,-6,0,6,11,15 };
    char path[300];
    (void)argc;
    snprintf(path, 300, "%s/cd/CAVE.DAT", argv[1]);
    FILE *f = fopen(path, "rb"); dat = malloc(CV_DAT_BYTES);
    if (!f || fread(dat, 1, CV_DAT_BYTES, f) != CV_DAT_BYTES) { printf("no CAVE.DAT\n"); return 1; }
    fclose(f);
    int32_t least = 9999, hops = 0, fell = 0, deepest = 0, lost = 0; vec_t tight = { 0, 0, 0 };
    enter(0);
    cv_walker k = { { CV_START_X, CV_START_Y, CV_START_Z }, 0, true };
    for (int i = 0; i < 60; i++) cv_walk(&w, &k, 0, 0);
    state(&k, 0);
    for (int32_t s = 0; s < n; s++) {
        for (int d = 0; d < DIRS; d++) {
            k = st[s].k;
            int32_t here = st[s].here;
            enter(here);
            const int32_t y0 = k.p.y;
            bool air = false;
            for (int i = 0; i < 14 || k.falling; i++) {
                cv_walk(&w, &k, i < 14 ? 51 * c16[d] / 16 : 0, i < 14 ? 51 * c16[(d + 12) % DIRS] / 16 : 0);
                air |= k.falling;
                if (i > 600) { lost++; k = st[s].k; break; }
                const uint32_t c = cv_find(&w, (vec_t){ k.p.x, k.p.y + 768, k.p.z }, &w.spot);
                if (c != w.here) { here = cv_chunk[here].load[c]; enter(here); hops++; }
                const int32_t e = cv_dist(&w, (vec_t){ k.p.x, k.p.y + 1536, k.p.z });
                if (e < least) { least = e; tight = k.p; }
            }
            if (air) { fell++; if (y0 - k.p.y > deepest) deepest = y0 - k.p.y; }
            to[s][d] = state(&k, here);
        }
    }
    printf("%d places, %d crossings between chunks, %d falls (deepest %.1f m), %d never landed\n", n, hops, fell, deepest / 1024.0, lost);
    printf("closest the eye gets to rock: %.2f m, at %.1f %.1f %.1f\n", least / 1024.0, tight.x / 1024.0, tight.y / 1024.0, tight.z / 1024.0);
    snprintf(path, 300, "%s/gen/nodes.txt", argv[1]);
    f = fopen(path, "r");
    char name[32]; int32_t x, y, z, bad = 0;
    while (fscanf(f, "%31s %d %d %d", name, &x, &y, &z) == 4) {
        int32_t cnt = 0, was = -1;
        memset(ok, 0, sizeof(ok));
        for (int32_t s = 0; s < n; s++) {
            const vec_t p = st[s].k.p;
            const int64_t dx = p.x - x, dz = p.z - z;
            if (dx * dx + dz * dz < 1536 * 1536 && abs(p.y - y) < 1024) ok[s] = 1;
        }
        while (cnt != was) {
            was = cnt; cnt = 0;
            for (int32_t s = n - 1; s >= 0; s--) {
                for (int d = 0; d < DIRS && !ok[s]; d++) ok[s] |= ok[to[s][d]];
                cnt += ok[s];
            }
        }
        printf("  %-10s reached from %d of %d%s\n", name, cnt, n, cnt == n ? "" : "   <-- TRAPPED");
        if (cnt != n) { bad++; int shown = 0; for (int32_t s = 0; s < n && shown < 5; s++) if (!ok[s]) { shown++; printf("     from %.1f %.1f %.1f\n", st[s].k.p.x / 1024.0, st[s].k.p.y / 1024.0, st[s].k.p.z / 1024.0); } }
    }
    printf(bad || lost ? "FAILED\n" : "PASS: you can walk out of anywhere\n");
    return bad || lost;
}
