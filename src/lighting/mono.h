/*
 * One-channel bounce light, for lighting with a single hue. The darkening scheme gives each quad one
 * brightness (docs/design.md section 1), so three channels would be three times the work for nothing.
 * Every patch is its own cluster. Formats and threading are lighting.h's: Q12 light, Q15 weights; the
 * master writes direct[], the slave writes indirect[], and either may be read at any time.
 */
#ifndef MONO_H
#define MONO_H

#include <stdint.h>

typedef struct lt1_system {
    uint16_t num_patches;
    const uint16_t *link_start;    /* [num_patches + 1]                         */
    const uint16_t *link_patch;    /* [links] patch that sends                  */
    const int16_t  *link_weight;   /* [links] Q15 form factor x albedo          */
    const int16_t *direct;         /* [num_patches] Q12                         */
    int16_t *indirect;             /* [num_patches] Q12                         */
    int16_t *out;                  /* [num_patches] scratch: light on each patch */
} lt1_system;

/* one more bounce everywhere */
void lt1_sweep(lt1_system *s);

/* the same in slices, for a CPU with other work to do: send every patch, then gather every patch */
void lt1_send(lt1_system *s, uint32_t from, uint32_t to);
void lt1_gather(lt1_system *s, uint32_t from, uint32_t to);

#endif
