#include "mono.h"

void lt1_sweep(lt1_system *s)
{
    const uint32_t n = s->num_patches;
    int16_t *out = s->out;
    for (uint32_t p = 0; p < n; p++) {
        const int32_t v = (int32_t)s->direct[p] + s->indirect[p];
        out[p] = (int16_t)(v > 32767 ? 32767 : v);
    }
    const uint16_t *lp = s->link_patch;
    const int16_t *lw = s->link_weight;
    for (uint32_t p = 0; p < n; p++) {
        int32_t acc = 0;                /* weights sum to under 1, so this can't overflow */
        for (uint32_t k = s->link_start[p + 1] - s->link_start[p]; k > 0; k--)
            acc += (int32_t)*lw++ * out[*lp++];
        s->indirect[p] = (int16_t)((uint32_t)(acc << 1) >> 16);
    }
}
