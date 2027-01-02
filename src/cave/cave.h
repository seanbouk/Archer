/*
 * The cave as the game sees it: chunks (a node, or a length of tunnel) that come and go, a field that says how far
 * the nearest rock is, and someone walking about in it. Plain C with no Saturn in it: tools/cave/walk_test.c runs
 * the same code on a PC. Positions are Q10 metres; y is up.
 */
#ifndef CAVE_H
#define CAVE_H

#include <stdint.h>
#include <stdbool.h>

#define CV_MAX_LOAD 14

typedef struct { int32_t x, y, z; } vec_t;

/* what's always known about a chunk */
typedef struct {
    char name[16];
    uint32_t sector, bytes;     /* its block in CAVE.DAT */
    int32_t org[3];             /* the middle everything in the block is measured from */
    int32_t box[3];             /* the field's low corner, from there */
    uint8_t grid[3];            /* the field's points each way, half a metre apart */
    uint8_t own[3];             /* a byte a metre: which spot of floor it's over, 255 if it's another chunk's */
    uint32_t grid_at, own_at;   /* where they are in the block */
    uint8_t slot;
    uint8_t cells;
    uint16_t quads, verts, shades, spots;
    uint8_t loads;
    uint8_t load[CV_MAX_LOAD];  /* what to have in memory when you're in it, soonest first */
} cv_index;

/* one that's in memory */
typedef struct {
    const cv_index *ix;         /* NULL: nothing here */
    const uint8_t *blob;
} cv_loaded;

typedef struct {
    cv_loaded at[CV_MAX_LOAD];
    uint32_t here;              /* the one you're in */
    uint32_t spot;              /* and which spot of its floor: what can be seen is listed for each */
} cv_world;

typedef struct {
    vec_t p;                    /* feet */
    int32_t vy;                 /* Q10 metres a tick */
    bool falling;
} cv_walker;

/* How far the nearest rock is: negative inside it. Rock everywhere that isn't loaded. Good to 4 m. */
int32_t cv_dist(const cv_world *w, vec_t p);

/* Can a light at b be seen from a? 256 if so, 0 if rock's in the way, and between when it only just clears it. `at` is the
 * chunk a is in. Within 32 m. Through chunks that aren't loaded, it can. */
uint32_t cv_clear(const cv_world *w, uint32_t at, vec_t a, vec_t b);

/* Which loaded chunk a place is in, and which spot of it (into *spot). Neither changes unless it has clearly moved on. */
uint32_t cv_find(const cv_world *w, vec_t p, uint32_t *spot);

/* One tick (a 60th of a second), stepping (dx, dz). Slides along walls, follows slopes, steps up a little, falls. */
void cv_walk(const cv_world *w, cv_walker *k, int32_t dx, int32_t dz);

#endif
