#pragma once
#include <stdint.h>
#define PET_SLOTS 10u
#define PET_MAX_SIZE 2621440u
typedef struct { uint32_t base,size,crc; } pet_extent_t;
static inline uint32_t pet_align(uint32_t n) { return (n+4095u)&~4095u; }

// Only reclaim the previous copy after the new directory is committed.
static inline int32_t pet_allocate(const pet_extent_t slots[PET_SLOTS],uint32_t first,
                                   uint32_t limit,uint32_t size)
{
    if (!size || size>PET_MAX_SIZE || first>limit || limit>INT32_MAX) return -1;
    uint32_t at=pet_align(first), need=pet_align(size);
    while (at<=limit && need<=limit-at) {
        uint32_t next=at;
        for (unsigned i=0;i<PET_SLOTS;i++) {
            pet_extent_t e=slots[i];
            if (!e.size) continue;
            if (e.base%4096 || e.size>PET_MAX_SIZE ||
                e.base>limit || pet_align(e.size)>limit-e.base) return -1;
            uint32_t end=e.base+pet_align(e.size);
            if (at<end && e.base<at+need && end>next) next=end;
        }
        if (next==at) return (int32_t)at;
        at=next;
    }
    return -1;
}
