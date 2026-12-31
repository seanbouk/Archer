/* CAVE.DAT off the disc without waiting: the CD block reads ahead into its own buffer, and disc_poll() empties a few
 * sectors a frame. From Christmas Carol's audio.c, where it's proved on real hardware. */
#include <yaul.h>
#include <string.h>
#include "disc.h"

#define CD_HIRQ ((volatile uint16_t *)0x25890008UL)
#define CD_HIRQ_DRDY 0x0002
#define CD_DATA ((volatile uint32_t *)0x25818000UL)

static uint32_t _fad, _left, _tries;
static uint8_t *_to;

static bool
_transfer(void *dst, uint32_t nsec)
{
    if (cd_block_cmd_sector_data_get_delete(0, 0, (uint16_t)nsec) != 0) return false;
    uint32_t tries = 0;
    while (!(*CD_HIRQ & CD_HIRQ_DRDY)) if (++tries > 2000000u) return false;
    uint32_t *d = (uint32_t *)dst;
    for (uint32_t i = 0; i < nsec * (2048u / 4u); i++) d[i] = *CD_DATA;
    return cd_block_cmd_data_transfer_end() == 0;
}

static bool
_start(uint32_t fad, uint32_t nsec)
{
    if (cd_block_cmd_selector_reset(0, 0) != 0) return false;
    if (cd_block_cmd_cd_dev_connection_set(0) != 0) return false;
    return cd_block_cmd_disk_play(0, fad, (int32_t)nsec) == 0;
}

static void
_sector(sector_t sector, sector_buffer_t *buf)
{
    if (!_start(LBA2FAD(sector), 1)) return;
    while (cd_block_cmd_sector_number_get(0) == 0) { }
    (void)_transfer(buf, 1);
}

bool
disc_open(const char *name, uint32_t bytes)
{
    static cdfs_filelist_t fl;
    static sector_buffer_t sec __aligned(4);
    static const cdfs_config_t cfg = { .sector_read = _sector, .sectors = &sec, .sector_count = 1 };
    cdfs_filelist_entry_t * const e = cdfs_entries_alloc(-1);
    if (e == NULL) return false;
    cdfs_config_set(&cfg);
    cdfs_filelist_init(&fl, e, -1);
    cdfs_filelist_root_read(&fl);
    for (uint32_t i = 0; i < fl.entries_count; i++) {
        if (memcmp(fl.entries[i].name, name, strlen(name)) != 0) continue;
        _fad = fl.entries[i].starting_fad;
        return fl.entries[i].size >= bytes;
    }
    return false;
}

static uint32_t _want_sector, _want_n;

bool
disc_read(uint32_t sector, void *dst, uint32_t bytes)
{
    _want_sector = sector;
    _want_n = _left = (bytes + 2047u) / 2048u;
    _to = dst;
    _tries = 0;
    return _start(_fad + sector, _left);
}

/* sectors still to come. A read that stalls for five seconds is asked for again. */
uint32_t
disc_poll(uint32_t most)
{
    if (_left == 0) return 0;
    uint32_t n = (uint32_t)cd_block_cmd_sector_number_get(0);
    if (n == 0) {
        if (++_tries > 300) {
            _tries = 0;
            const uint32_t done = _want_n - _left;
            (void)_start(_fad + _want_sector + done, _left);
        }
        return _left;
    }
    if (n > most) n = most;
    if (n > _left) n = _left;
    if (!_transfer(_to, n)) return _left;
    _tries = 0;
    _to += n * 2048u;
    _left -= n;
    return _left;
}
