/* The check of the game's image against its red-zone table, and the second look after a mismatch
 * (src/red_zone.c), and tables that are damaged. No game: a small image and tables made here. */
#include <assert.h>
#include <stdio.h>
#include "../src/red_zone.c"

enum { SIZE = 100003, HEAD = 77 };       /* the image is the end of the boot file, after other data */
static unsigned char good[SIZE], image[SIZE];
static const char *const path = "red-zone-check-test.bin";
static uint8_t seen[32];

static void write_boot(const unsigned char *data) {
    static const unsigned char head[HEAD] = {1, 2, 3};
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(head, 1, HEAD, f) == HEAD && fwrite(data, 1, SIZE, f) == SIZE);
    assert(!fclose(f));
}

static void put(unsigned char *p, uint64_t v, int bytes) {
    for (int i = 0; i < bytes; i++) p[i] = (unsigned char)(v >> 8 * i);
}

/* A table as red_zone_table.py writes it, with some stub code and no patches; `damage` is a byte to
 * change after its checksum was made (-1: none, -2: an unknown version with a right checksum), `cut`
 * how many bytes are missing at the end. */
static int table_loads(int damage, int cut) {
    enum { CODE = 64, SECTION = RZ_SECTION_BYTES + RZ_STATS_BYTES + CODE, ALL = HEADER_BYTES + HASH_BYTES + SECTION };
    unsigned char data[ALL] = {0}, plain[HEADER_BYTES + SECTION];
    unsigned char *section = data + HEADER_BYTES + HASH_BYTES;
    memcpy(data, "G3RZTAB2", 8);
    put(data + 8, SIZE, 8);
    put(data + 48, SECTION, 8);
    memcpy(section, "G3RZONE1", 8);
    put(section + 8, 0x20000, 8);
    put(section + 16, CODE, 4);
    put(section + 28, RZ_VERSION + (damage == -2), 4);
    memcpy(plain, data, HEADER_BYTES);
    memcpy(plain + HEADER_BYTES, section, SECTION);
    sha256(plain, sizeof plain, data + HEADER_BYTES);
    if (damage >= 0) data[damage] ^= 1;
    FILE *f = fopen(path, "wb");
    assert(f && fwrite(data, 1, (size_t)(ALL - cut), f) == (size_t)(ALL - cut) && !fclose(f));
    RedZoneTable *t = red_zone_load(path);
    if (!t) return 0;
    assert(t->image_size == SIZE && red_zone_code_size(t) == CODE);
    free(t->file);
    free(t);
    return 1;
}

int main(void) {
    /* The table itself: whole, not one of ours, damaged in header, checksum, section and stub code, cut
     * off, gone. */
    assert(table_loads(-1, 0) && !table_loads(-2, 0));
    assert(!table_loads(20, 0) && !table_loads(60, 0) && !table_loads(100, 0));
    assert(!table_loads(HEADER_BYTES + HASH_BYTES + RZ_SECTION_BYTES + RZ_STATS_BYTES + 5, 0));
    assert(!table_loads(-1, 1) && !table_loads(-1, 200));
    assert(!red_zone_load("red-zone-check-test.none"));

    for (int i = 0; i < SIZE; i++) good[i] = (unsigned char)(i * 31 + i / 251);
    RedZoneTable table = {.image_size = SIZE};
    sha256(good, SIZE, table.sha256);
    write_boot(good);

    /* Right from the start; and the second look when nothing is wrong (any more). */
    memcpy(image, good, SIZE);
    assert(red_zone_matches(&table, image, SIZE, seen));
    assert(red_zone_recheck(&table, path, image, SIZE, seen));
    assert(!memcmp(image, good, SIZE));

    /* Wrong in memory, first and last byte included: loaded again. */
    image[0] ^= 1; image[5000] ^= 0x80; image[SIZE - 1] ^= 4;
    assert(!red_zone_matches(&table, image, SIZE, seen));
    assert(red_zone_recheck(&table, path, image, SIZE, seen));
    assert(!memcmp(image, good, SIZE));

    /* The table is for something else: no match, and the memory stays as it is. */
    RedZoneTable other = table;
    other.sha256[31] ^= 1;
    image[7] ^= 1;
    assert(!red_zone_recheck(&other, path, image, SIZE, seen));
    assert(image[7] == (good[7] ^ 1));
    other = table;
    other.image_size = SIZE + 1;
    assert(!red_zone_matches(&other, image, SIZE, seen) && !red_zone_recheck(&other, path, image, SIZE, seen));

    /* The file is wrong too, or gone. */
    write_boot(image);
    assert(!red_zone_recheck(&table, path, image, SIZE, seen));
    remove(path);
    assert(!red_zone_recheck(&table, path, image, SIZE, seen));
    puts("red-zone-check-test ok");
    return 0;
}
// Stragglers Online changes on 2026-12-27. See CHANGES.md.
