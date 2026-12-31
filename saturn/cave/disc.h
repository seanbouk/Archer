#ifndef DISC_H
#define DISC_H
#include <stdint.h>
#include <stdbool.h>
bool disc_open(const char *name, uint32_t bytes);
/* start reading (only when nothing is being read); then poll once a frame, taking up to `most` sectors */
bool disc_read(uint32_t sector, void *dst, uint32_t bytes);
uint32_t disc_poll(uint32_t most);
#endif
