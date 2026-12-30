/*
 * pet_allocator_test.c
 *
 * Standalone C11 contract tests for pet_allocate() (see pet_allocator.h).
 *
 * pet_allocator.h is expected to declare:
 *
 *     typedef struct { uint32_t base, size, crc; } pet_extent_t;
 *     int32_t pet_allocate(const pet_extent_t slots[10],
 *                           uint32_t first, uint32_t limit, uint32_t size);
 *
 * Contract exercised here:
 *   - the return value is the first-fit offset, 4096-aligned and >= first,
 *     with every offset relative to the partition start;
 *   - the granted region [off, off + size) must lie inside [0, limit);
 *   - the granted region must not overlap any occupied slot, and must not be
 *     handed out again once it has been committed as a slot;
 *   - size == 0 is an empty request: it must not consume or reserve space;
 *   - the documented size range is 1 .. 2621440 bytes (640 x 4096);
 *   - failure is reported with a negative return value.
 *
 * Notes on assumptions:
 *   - The meaning of pet_extent_t.crc is not part of the stated contract.
 *     The tests give every occupied extent a non-zero marker so that any
 *     "extent present" flagging is satisfied; unused slots are zeroed
 *     (base = 0, size = 0) and occupy nothing.
 *   - The size == 0 case has no defined offset in the contract, so the test
 *     accepts either "no allocation" (negative) or an aligned offset, and
 *     instead asserts the property that actually matters: no space is lost.
 *
 * Build (do NOT define NDEBUG, the checks live in assert()):
 *   cc -std=c11 -Wall -Wextra -I<dir-containing-pet_allocator.h> \
 *      pet_allocator_test.c -o pet_allocator_test
 */

#include "pet_allocator.h"

#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#ifdef NDEBUG
#error "pet_allocator_test.c must be compiled without NDEBUG"
#endif

#define PET_ALIGN      4096u
#define BANK_CAPACITY  2621440u          /* bytes per bank */
#define BANK_COUNT     11u

/* Round up to the next 4096 boundary (64-bit safe). */
#define ALIGN_UP(v) \
    ((uint32_t)((((uint64_t)(v)) + (uint64_t)(PET_ALIGN - 1u)) & ~((uint64_t)(PET_ALIGN - 1u))))

/* ------------------------------------------------------------------ */
/* helpers                                                            */
/* ------------------------------------------------------------------ */

static void slots_clear(pet_extent_t slots[PET_SLOTS])
{
    for (int i = 0; i < (int)PET_SLOTS; i++) {
        slots[i].base = 0u;
        slots[i].size = 0u;
        slots[i].crc = 0u;
    }
}

/* Install an occupied extent at slot index idx. */
static void slots_set(pet_extent_t slots[PET_SLOTS], int idx, uint32_t base, uint32_t size)
{
    assert(idx >= 0 && idx < (int)PET_SLOTS);
    slots[idx].base = base;
    slots[idx].size = size;
    slots[idx].crc = 0x5A5A0000u + (uint32_t)idx;   /* non-zero: "extent present" */
}

/* Half-open interval overlap test; zero-length ranges overlap nothing. */
static int extent_overlaps(uint32_t a_base, uint32_t a_size, uint32_t b_base, uint32_t b_size)
{
    if (a_size == 0u || b_size == 0u) {
        return 0;
    }
    uint64_t a_end = (uint64_t)a_base + (uint64_t)a_size;
    uint64_t b_end = (uint64_t)b_base + (uint64_t)b_size;
    return (((uint64_t)a_base < b_end) && ((uint64_t)b_base < a_end)) ? 1 : 0;
}

/* Every successful allocation must satisfy these invariants. */
static void assert_valid_allocation(int32_t result, const pet_extent_t slots[PET_SLOTS],
                                     uint32_t first, uint32_t limit, uint32_t size)
{
    if (result < 0) {
        return;                              /* allocation failed: nothing else to check */
    }
    uint64_t off = (uint64_t)(uint32_t)result;
    assert((off % (uint64_t)PET_ALIGN) == 0u);          /* 4096 aligned */
    assert(off >= (uint64_t)first);                     /* not before the requested start */
    assert((off + (uint64_t)size) <= (uint64_t)limit); /* fits inside the partition */
    for (int i = 0; i < (int)PET_SLOTS; i++) {
        assert(!extent_overlaps((uint32_t)off, size, slots[i].base, slots[i].size));
    }
}

/*
 * Independent reference first-fit model (literal reading of the contract).
 * Only used for size > 0; the zero-size case has no defined offset.
 */
static int32_t reference_allocate(const pet_extent_t slots[PET_SLOTS],
                                   uint32_t first, uint32_t limit, uint32_t size)
{
    if (size == 0u || size > limit) {
        return -1;
    }
    for (uint64_t off = (uint64_t)ALIGN_UP(first);
         (off + (uint64_t)size) <= (uint64_t)limit;
         off += (uint64_t)PET_ALIGN) {
        int clash = 0;
        for (int i = 0; i < (int)PET_SLOTS; i++) {
            if (extent_overlaps((uint32_t)off, size, slots[i].base, slots[i].size)) {
                clash = 1;
                break;
            }
        }
        if (!clash) {
            return (int32_t)off;
        }
    }
    return -1;
}

/* ------------------------------------------------------------------ */
/* test cases                                                         */
/* ------------------------------------------------------------------ */

/* Empty partition: nothing is occupied, the first aligned hole wins. */
static void test_empty_partition(void)
{
    pet_extent_t slots[PET_SLOTS];
    slots_clear(slots);

    const uint32_t limit = 10u * PET_ALIGN;    /* 40960 */

    int32_t r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r == 0);
    assert_valid_allocation(r, slots, 0u, limit, PET_ALIGN);

    r = pet_allocate(slots, 3u * PET_ALIGN, limit, PET_ALIGN);
    assert(r == 3 * (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 3u * PET_ALIGN, limit, PET_ALIGN);

    /* unaligned start rounds up to the next boundary */
    r = pet_allocate(slots, 100u, limit, PET_ALIGN);
    assert(r == (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 100u, limit, PET_ALIGN);

    /* larger request still starts at the beginning */
    r = pet_allocate(slots, 0u, limit, 4u * PET_ALIGN);
    assert(r == 0);
    assert_valid_allocation(r, slots, 0u, limit, 4u * PET_ALIGN);
}

/* Extents given in scrambled order must be handled by base, not by slot index. */
static void test_unsorted_extents(void)
{
    pet_extent_t slots[PET_SLOTS];
    slots_clear(slots);
    slots_set(slots, 0, 3u * PET_ALIGN, PET_ALIGN);        /* block 3      */
    slots_set(slots, 1, 0u, PET_ALIGN);                    /* block 0      */
    slots_set(slots, 2, 7u * PET_ALIGN, 2u * PET_ALIGN);   /* blocks 7,8   */
    slots_set(slots, 3, 5u * PET_ALIGN, PET_ALIGN);        /* block 5      */

    const uint32_t limit = 10u * PET_ALIGN;

    /* free blocks are 1, 2, 4, 6, 9 -> first fit is block 1 */
    int32_t r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r == (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 0u, limit, PET_ALIGN);

    r = pet_allocate(slots, 0u, limit, 2u * PET_ALIGN);
    assert(r == (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 0u, limit, 2u * PET_ALIGN);

    /* no run of three free blocks exists */
    r = pet_allocate(slots, 0u, limit, 3u * PET_ALIGN);
    assert(r < 0);

    /* search starts at the given offset, skipping occupied blocks below it */
    r = pet_allocate(slots, 3u * PET_ALIGN, limit, PET_ALIGN);
    assert(r == 4 * (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 3u * PET_ALIGN, limit, PET_ALIGN);

    /* last block of the partition is still usable when it fits exactly */
    r = pet_allocate(slots, 9u * PET_ALIGN, limit, PET_ALIGN);
    assert(r == 9 * (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 9u * PET_ALIGN, limit, PET_ALIGN);
}

/* No free space anywhere in the partition. */
static void test_full_partition(void)
{
    pet_extent_t slots[PET_SLOTS];
    const uint32_t limit = 10u * PET_ALIGN;

    /* every block covered by three extents */
    slots_clear(slots);
    slots_set(slots, 0, 0u, 4u * PET_ALIGN);
    slots_set(slots, 1, 4u * PET_ALIGN, 4u * PET_ALIGN);
    slots_set(slots, 2, 8u * PET_ALIGN, 2u * PET_ALIGN);
    int32_t r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r < 0);

    /* one extent covering the whole partition */
    slots_clear(slots);
    slots_set(slots, 0, 0u, limit);
    r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r < 0);
    r = pet_allocate(slots, 0u, limit, limit);
    assert(r < 0);

    /* only the final block is free: it still fits, exactly */
    slots_clear(slots);
    slots_set(slots, 0, 0u, limit - PET_ALIGN);
    r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r == 9 * (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 0u, limit, PET_ALIGN);
}

/* The first hole is the one used, even when it is at the very beginning. */
static void test_first_gap(void)
{
    pet_extent_t slots[PET_SLOTS];
    const uint32_t limit = 10u * PET_ALIGN;

    /* leading gap before the first occupied block */
    slots_clear(slots);
    slots_set(slots, 0, PET_ALIGN, PET_ALIGN);
    slots_set(slots, 1, 4u * PET_ALIGN, PET_ALIGN);
    int32_t r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r == 0);
    assert_valid_allocation(r, slots, 0u, limit, PET_ALIGN);

    /* hole in the middle */
    slots_clear(slots);
    slots_set(slots, 0, 0u, PET_ALIGN);
    slots_set(slots, 1, 2u * PET_ALIGN, PET_ALIGN);
    r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r == (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 0u, limit, PET_ALIGN);

    /* free space below "first" must not be used */
    slots_clear(slots);
    slots_set(slots, 0, 0u, PET_ALIGN);
    r = pet_allocate(slots, 3u * PET_ALIGN, limit, PET_ALIGN);
    assert(r == 3 * (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 3u * PET_ALIGN, limit, PET_ALIGN);
}

/* size == 0 is an empty request: no space may be consumed. */
static void test_zero_size_is_empty(void)
{
    pet_extent_t slots[PET_SLOTS];
    slots_clear(slots);
    slots_set(slots, 0, 0u, PET_ALIGN);            /* block 0      */
    slots_set(slots, 1, 2u * PET_ALIGN, 2u * PET_ALIGN); /* blocks 2,3 */

    const uint32_t limit = 10u * PET_ALIGN;

    int32_t zero = pet_allocate(slots, 0u, limit, 0u);
    if (zero >= 0) {
        /* an offset may be returned, but it must be aligned and overlap nothing */
        assert(((uint32_t)zero % PET_ALIGN) == 0u);
        for (int i = 0; i < (int)PET_SLOTS; i++) {
            assert(!extent_overlaps((uint32_t)zero, 0u, slots[i].base, slots[i].size));
        }
    }

    /* the empty request must not have consumed or reserved anything */
    pet_extent_t fresh[PET_SLOTS];
    slots_clear(fresh);
    slots_set(fresh, 0, 0u, PET_ALIGN);
    slots_set(fresh, 1, 2u * PET_ALIGN, 2u * PET_ALIGN);

    int32_t after_zero = pet_allocate(slots, 0u, limit, PET_ALIGN);
    int32_t without_zero = pet_allocate(fresh, 0u, limit, PET_ALIGN);
    assert(after_zero == without_zero);
    assert(after_zero == (int32_t)PET_ALIGN);       /* block 1 is the first hole */

    /* empty request against a completely full partition: must not report garbage */
    pet_extent_t full[PET_SLOTS];
    slots_clear(full);
    slots_set(full, 0, 0u, limit);
    int32_t zero_full = pet_allocate(full, 0u, limit, 0u);
    if (zero_full >= 0) {
        assert(((uint32_t)zero_full % PET_ALIGN) == 0u);
    }
}

/* Maximum documented size: 2621440 bytes (exactly one bank). */
static void test_max_size(void)
{
    pet_extent_t slots[PET_SLOTS];
    slots_clear(slots);

    const uint32_t limit = PET_MAX_SIZE;

    /* fits an empty partition exactly */
    int32_t r = pet_allocate(slots, 0u, limit, PET_MAX_SIZE);
    assert(r == 0);
    assert_valid_allocation(r, slots, 0u, limit, PET_MAX_SIZE);

    /* one occupied block pushes the request to the next boundary, still exact */
    slots_clear(slots);
    slots_set(slots, 0, 0u, PET_ALIGN);
    const uint32_t limit2 = PET_MAX_SIZE + PET_ALIGN;
    r = pet_allocate(slots, 0u, limit2, PET_MAX_SIZE);
    assert(r == (int32_t)PET_ALIGN);
    assert_valid_allocation(r, slots, 0u, limit2, PET_MAX_SIZE);

    /* no room for a bank-sized request in a bank with one block taken */
    slots_clear(slots);
    slots_set(slots, 0, 0u, PET_ALIGN);
    r = pet_allocate(slots, 0u, limit, PET_MAX_SIZE);
    assert(r < 0);

    /* request larger than the partition itself */
    slots_clear(slots);
    r = pet_allocate(slots, 0u, limit - PET_ALIGN, PET_MAX_SIZE);
    assert(r < 0);
}

/* 11 banks of 2621440 bytes, 10 of them occupied. */
static void test_eleven_banks(void)
{
    pet_extent_t slots[PET_SLOTS];
    slots_clear(slots);
    for (int i = 0; i < 10; i++) {
        slots_set(slots, i, (uint32_t)i * BANK_CAPACITY, BANK_CAPACITY);
    }

    const uint32_t limit = BANK_COUNT * BANK_CAPACITY;   /* 28835840 */

    /* a small request lands at the start of the only free bank (bank 10) */
    int32_t r = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(r == (int32_t)(10u * BANK_CAPACITY));
    assert_valid_allocation(r, slots, 0u, limit, PET_ALIGN);

    /* a bank-sized request fills the free bank exactly */
    r = pet_allocate(slots, 0u, limit, BANK_CAPACITY);
    assert(r == (int32_t)(10u * BANK_CAPACITY));
    assert_valid_allocation(r, slots, 0u, limit, BANK_CAPACITY);

    /* searching from inside an occupied bank still ends in the free bank */
    r = pet_allocate(slots, 3u * BANK_CAPACITY, limit, PET_ALIGN);
    assert(r == (int32_t)(10u * BANK_CAPACITY));
    assert_valid_allocation(r, slots, 3u * BANK_CAPACITY, limit, PET_ALIGN);

    /* last block of the free bank fits exactly */
    const uint32_t last_block = 10u * BANK_CAPACITY + (BANK_CAPACITY - PET_ALIGN);
    r = pet_allocate(slots, last_block, limit, PET_ALIGN);
    assert(r == (int32_t)last_block);
    assert_valid_allocation(r, slots, last_block, limit, PET_ALIGN);

    /* but nothing bigger fits there */
    r = pet_allocate(slots, last_block, limit, 2u * PET_ALIGN);
    assert(r < 0);

    /* single-bank view: a bank fully covered by 10 occupied extents */
    pet_extent_t bank[PET_SLOTS];
    slots_clear(bank);
    for (int i = 0; i < 10; i++) {
        slots_set(bank, i, (uint32_t)i * (BANK_CAPACITY / 10u), BANK_CAPACITY / 10u);
    }
    r = pet_allocate(bank, 0u, BANK_CAPACITY, PET_ALIGN);
    assert(r < 0);
}

/* A committed target must not be handed out again (no overlap until commit). */
static void test_no_overlap_until_commit(void)
{
    pet_extent_t slots[PET_SLOTS];
    slots_clear(slots);
    slots_set(slots, 0, 0u, PET_ALIGN);            /* block 0 */
    slots_set(slots, 1, 2u * PET_ALIGN, PET_ALIGN); /* block 2 */

    const uint32_t limit = 10u * PET_ALIGN;

    int32_t first_pick = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(first_pick == (int32_t)PET_ALIGN);       /* block 1 is free */

    /* commit the result into a slot and ask again */
    slots_set(slots, 2, (uint32_t)first_pick, PET_ALIGN);
    int32_t second_pick = pet_allocate(slots, 0u, limit, PET_ALIGN);
    assert(second_pick >= 0);
    assert(second_pick != first_pick);
    assert_valid_allocation(second_pick, slots, 0u, limit, PET_ALIGN);
    assert(second_pick == 3 * (int32_t)PET_ALIGN);  /* blocks 0,1,2 taken */

    /* a request may not straddle a committed extent */
    slots_clear(slots);
    slots_set(slots, 0, 0u, PET_ALIGN);            /* block 0 */
    slots_set(slots, 1, 3u * PET_ALIGN, PET_ALIGN); /* block 3 */
    int32_t straddling = pet_allocate(slots, 0u, limit, 3u * PET_ALIGN);
    assert(straddling == 4 * (int32_t)PET_ALIGN);  /* block 2 would overlap block 3 */
    assert_valid_allocation(straddling, slots, 0u, limit, 3u * PET_ALIGN);
}

/* Differential test: implementation vs. the independent reference model. */
static uint32_t lcg_state = 0x2545F491u;

static uint32_t lcg_next(void)
{
    lcg_state = lcg_state * 1664525u + 1013904223u;
    return lcg_state;
}

static void test_differential_random(void)
{
    const uint32_t limit_blocks = 64u;            /* 256 KiB partitions */
    const uint32_t block = PET_ALIGN;
    uint8_t used[64];

    for (int iter = 0; iter < 2000; iter++) {
        uint32_t limit = (1u + lcg_next() % limit_blocks) * block;
        uint32_t first = (lcg_next() % (limit / block + 1u)) * block;
        if ((lcg_next() & 1u) != 0u) {
            first += 1u + (lcg_next() % 4000u);     /* sometimes unaligned */
        }
        uint32_t max_blocks = limit / block;
        uint32_t size = (1u + lcg_next() % max_blocks) * block;
        assert(size >= 1u && size <= PET_MAX_SIZE);

        pet_extent_t slots[PET_SLOTS];
        slots_clear(slots);
        memset(used, 0, sizeof used);

        int wanted = (int)(lcg_next() % (PET_SLOTS + 1u));
        int added = 0;
        for (int s = 0; s < wanted; s++) {
            uint32_t start = lcg_next() % limit_blocks;
            uint32_t len = 1u + lcg_next() % 4u;
            int ok = (start + len <= limit / block);
            for (uint32_t b = start; b < start + len && b < limit_blocks; b++) {
                if (used[b]) {
                    ok = 0;
                }
            }
            if (!ok) {
                continue;
            }
            for (uint32_t b = start; b < start + len && b < limit_blocks; b++) {
                used[b] = 1u;
            }
            slots_set(slots, added, start * block, len * block);
            added++;
        }

        int32_t got = pet_allocate(slots, first, limit, size);
        int32_t want = reference_allocate(slots, first, limit, size);
        if (got != want) {
            printf("mismatch iter=%d first=%u limit=%u size=%u got=%d want=%d\n",
                   iter, first, limit, size, got, want);
            assert(got == want);
        }
        assert_valid_allocation(got, slots, first, limit, size);
    }
}

/* ------------------------------------------------------------------ */

int main(void)
{
    printf("empty partition\n");      test_empty_partition();
    printf("unsorted extents\n");     test_unsorted_extents();
    printf("full partition\n");       test_full_partition();
    printf("first gap\n");            test_first_gap();
    printf("zero size (empty)\n");   test_zero_size_is_empty();
    printf("max size\n");             test_max_size();
    printf("11 banks / 10 occupied\n"); test_eleven_banks();
    printf("no overlap until commit\n"); test_no_overlap_until_commit();
    printf("differential vs reference model\n"); test_differential_random();

    printf("pet_allocator_test: all tests passed\n");
    return 0;
}
