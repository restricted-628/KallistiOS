#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "fatfs.h"

enum { SECTOR_BYTES = 512, MAX_COPIES = 2 };

typedef struct fat_media {
    uint8_t boot[SECTOR_BYTES];
    uint8_t fsinfo[SECTOR_BYTES];
    uint8_t *tables;
    uint32_t first_sector;
    uint32_t table_size;
    unsigned int table_count;
    uint64_t failed_sector;
    unsigned int writes[MAX_COPIES];
} fat_media_t;

#define CHECK(condition) do {                                      \
    if(!(condition)) {                                              \
        fprintf(stderr, "%s:%d: %s\n", __FILE__, __LINE__, #condition); \
        exit(EXIT_FAILURE);                                         \
    }                                                               \
} while(0)

static void put16(uint8_t *p, uint16_t value) {
    p[0] = (uint8_t)value;
    p[1] = (uint8_t)(value >> 8);
}

static void put32(uint8_t *p, uint32_t value) {
    put16(p, (uint16_t)value);
    put16(p + 2, (uint16_t)(value >> 16));
}

static uint8_t *table(fat_media_t *media, unsigned int copy) {
    return media->tables + (size_t)copy * media->table_size * SECTOR_BYTES;
}

static int media_lifecycle(kos_blockdev_t *device) {
    (void)device;
    return 0;
}

static int media_read(const kos_blockdev_t *device, uint64_t sector,
                      size_t count, void *dst) {
    fat_media_t *media = device->dev_data;
    CHECK(count == 1);

    if(sector == 0)
        memcpy(dst, media->boot, SECTOR_BYTES);
    else if(sector == 1 && media->first_sector > 1)
        memcpy(dst, media->fsinfo, SECTOR_BYTES);
    else {
        CHECK(sector >= media->first_sector);
        uint64_t relative = sector - media->first_sector;
        CHECK(relative < media->table_size * media->table_count);
        memcpy(dst, media->tables + relative * SECTOR_BYTES, SECTOR_BYTES);
    }
    return 0;
}

static int media_write(const kos_blockdev_t *device, uint64_t sector,
                       size_t count, const void *src) {
    fat_media_t *media = device->dev_data;
    CHECK(count == 1);

    if(sector == 1 && media->first_sector > 1) {
        memcpy(media->fsinfo, src, SECTOR_BYTES);
        return 0;
    }

    CHECK(sector >= media->first_sector);
    uint64_t relative = sector - media->first_sector;
    CHECK(relative < media->table_size * media->table_count);
    ++media->writes[relative / media->table_size];
    if(sector == media->failed_sector)
        return -EIO;

    memcpy(media->tables + relative * SECTOR_BYTES, src, SECTOR_BYTES);
    return 0;
}

static kos_blockdev_t media_device(fat_media_t *media) {
    return (kos_blockdev_t) {
        .dev_data = media,
        .l_block_size = 9,
        .init = media_lifecycle,
        .shutdown = media_lifecycle,
        .read_blocks = media_read,
        .write_blocks = media_write,
    };
}

static void media_init(fat_media_t *media, uint16_t reserved,
                       uint32_t fat_size, uint8_t copies, uint32_t clusters,
                       uint8_t sectors_per_cluster, int fat_type) {
    *media = (fat_media_t) {
        .first_sector = reserved,
        .table_size = fat_size,
        .table_count = copies,
        .failed_sector = UINT64_MAX,
    };
    media->tables = calloc((size_t)fat_size * copies, SECTOR_BYTES);
    CHECK(media->tables != NULL);

    uint8_t *boot = media->boot;
    uint32_t data_start = reserved + copies * fat_size;
    put16(boot + 11, SECTOR_BYTES);
    boot[13] = sectors_per_cluster;
    put16(boot + 14, reserved);
    boot[16] = copies;
    if(fat_type == FAT_FS_FAT32) {
        put32(boot + 36, fat_size);
        put32(boot + 44, 2);
        put16(boot + 48, 1);
        put32(media->fsinfo, 0x41615252);
        put32(media->fsinfo + 484, 0x61417272);
        put32(media->fsinfo + 488, clusters);
        put32(media->fsinfo + 492, 450000);
        put32(media->fsinfo + 508, 0xaa550000);
    }
    else {
        put16(boot + 17, 16);
        put16(boot + 22, (uint16_t)fat_size);
        ++data_start;
    }
    uint32_t total = data_start + clusters * sectors_per_cluster;
    if(total > UINT16_MAX)
        put32(boot + 32, total);
    else
        put16(boot + 19, (uint16_t)total);
    boot[510] = 0x55;
    boot[511] = 0xaa;
}

static void test_fat32_mirrors(void) {
    enum { RESERVED = 570, TABLE_SECTORS = 3811, CLUSTERS = 487680 };
    const uint32_t last = CLUSTERS + 1;
    const uint32_t tail_offset = last * sizeof(uint32_t);
    fat_media_t media;
    media_init(&media, RESERVED, TABLE_SECTORS, 2, CLUSTERS, 8, FAT_FS_FAT32);
    kos_blockdev_t device = media_device(&media);
    fat_fs_t *fs = fat_fs_init(&device, FAT_MNT_FLAG_RW);
    CHECK(fs && fat_fs_type(fs) == FAT_FS_FAT32);

    int error = 0;
    CHECK(fat_read_fat(fs, 2, &error) == 0);
    CHECK(fat_read_fat(fs, last, &error) == 0);
    CHECK(fat_allocate_cluster(fs, &error) == 450001);
    CHECK(fat_fs_sync(fs) == 0);
    CHECK(media.writes[0] == 1 && media.writes[1] == 1);
    CHECK(!memcmp(table(&media, 0), table(&media, 1), TABLE_SECTORS * SECTOR_BYTES));
    CHECK(table(&media, 0)[450001 * sizeof(uint32_t)] == 0xff);

    CHECK(fat_write_fat(fs, last, 0x42) == 0);
    media.failed_sector = RESERVED + 2 * TABLE_SECTORS - 1;
    CHECK(fat_fs_sync(fs) == -2 && errno == EIO);
    CHECK(table(&media, 0)[tail_offset] == 0x42);
    CHECK(table(&media, 1)[tail_offset] == 0);
    media.failed_sector = UINT64_MAX;
    CHECK(fat_fs_sync(fs) == 0);
    CHECK(table(&media, 1)[tail_offset] == 0x42);
    CHECK(media.writes[0] == 3 && media.writes[1] == 3);

    error = 0;
    CHECK(fat_read_fat(fs, TABLE_SECTORS * 128, &error) == FAT_INVALID_CLUSTER);
    CHECK(error == EIO);
    fat_fs_shutdown(fs);
    CHECK(media.writes[0] == 3 && media.writes[1] == 3);
    free(media.tables);
}

static void test_fat32_active_copy(void) {
    fat_media_t media;
    media_init(&media, 32, 550, 2, 70000, 1, FAT_FS_FAT32);
    const uint32_t offset = 69999 * sizeof(uint32_t);
    put32(table(&media, 0) + offset, 4);
    put32(table(&media, 1) + offset, 9);
    put16(media.boot + 40, 0x81);
    kos_blockdev_t device = media_device(&media);
    fat_fs_t *fs = fat_fs_init(&device, FAT_MNT_FLAG_RW);
    CHECK(fs && fat_fs_type(fs) == FAT_FS_FAT32);

    int error = 0;
    CHECK(fat_read_fat(fs, 69999, &error) == 9);
    CHECK(fat_write_fat(fs, 69999, 0x37) == 0);
    CHECK(fat_fs_sync(fs) == 0);
    CHECK(table(&media, 0)[offset] == 4);
    CHECK(table(&media, 1)[offset] == 0x37);
    fat_fs_shutdown(fs);
    CHECK(media.writes[0] == 0 && media.writes[1] == 1);

    put16(media.boot + 40, 0x82);
    CHECK(fat_fs_init(&device, FAT_MNT_FLAG_RO) == NULL);

    /* Mirrored volumes ignore the active index field. */
    put16(media.boot + 40, 0x02);
    fs = fat_fs_init(&device, FAT_MNT_FLAG_RO);
    CHECK(fs != NULL);
    CHECK(fat_read_fat(fs, 69999, &error) == 4);
    CHECK(fat_write_fat(fs, 69999, 1) == -EROFS);
    fat_fs_shutdown(fs);
    CHECK(media.writes[0] == 0 && media.writes[1] == 1);

    /* The FAT-copy range cannot extend past the BPB volume. */
    put32(media.boot + 36, 0x80000000);
    CHECK(fat_fs_init(&device, FAT_MNT_FLAG_RO) == NULL);
    free(media.tables);
}

static void test_fat12_and_fat16(void) {
    fat_media_t media;
    media_init(&media, 1, 2, 2, 500, 1, FAT_FS_FAT12);
    kos_blockdev_t device = media_device(&media);
    fat_fs_t *fs = fat_fs_init(&device, FAT_MNT_FLAG_RW);
    CHECK(fs && fat_fs_type(fs) == FAT_FS_FAT12);
    /* Odd entry 341 straddles the two FAT sectors. */
    CHECK(fat_write_fat(fs, 341, 0xabc) == 0);
    CHECK(fat_fs_sync(fs) == 0);
    CHECK(media.writes[0] == 2 && media.writes[1] == 2);
    CHECK(table(&media, 0)[511] == 0xc0 && table(&media, 0)[512] == 0xab);
    CHECK(!memcmp(table(&media, 0), table(&media, 1), 2 * SECTOR_BYTES));
    fat_fs_shutdown(fs);
    free(media.tables);

    media_init(&media, 3, 24, 1, 5900, 1, FAT_FS_FAT16);
    fs = fat_fs_init(&device, FAT_MNT_FLAG_RW);
    CHECK(fs && fat_fs_type(fs) == FAT_FS_FAT16);
    CHECK(fat_write_fat(fs, 5901, 0x22) == 0);
    CHECK(fat_fs_sync(fs) == 0);
    CHECK(table(&media, 0)[5901 * 2] == 0x22 && media.writes[0] == 1);
    fat_fs_shutdown(fs);
    free(media.tables);
}

int main(void) {
    test_fat32_mirrors();
    test_fat32_active_copy();
    test_fat12_and_fat16();
    puts("libkosfat table bounds, copy selection and retry passed");
    return 0;
}
