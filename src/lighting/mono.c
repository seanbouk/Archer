#include "mono.h"

void lt1_send(lt1_system *s, uint32_t from, uint32_t to)
{
    for (uint32_t p = from; p < to; p++) {
        const int32_t v = (int32_t)s->direct[p] + s->indirect[p];
        s->out[p] = (int16_t)(v > 32767 ? 32767 : v);
    }
}

void lt1_gather(lt1_system *s, uint32_t from, uint32_t to)
{
    const int16_t *out = s->out;
    const uint16_t *lp = s->link_patch + s->link_start[from];
    const int16_t *lw = s->link_weight + s->link_start[from];
    for (uint32_t p = from; p < to; p++) {
        int32_t acc = 0;                /* weights sum to under 1, so this can't overflow */
        for (uint32_t k = s->link_start[p + 1] - s->link_start[p]; k > 0; k--)
            acc += (int32_t)*lw++ * out[*lp++];
        s->indirect[p] = (int16_t)((uint32_t)(acc << 1) >> 16);
    }
}

void lt1_sweep(lt1_system *s)
{
    lt1_send(s, 0, s->num_patches);
    lt1_gather(s, 0, s->num_patches);
}
