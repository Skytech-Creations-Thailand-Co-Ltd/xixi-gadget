// Included by ui.c. The caller holds the gallery lock while inspecting a slot.
#include "mbedtls/base64.h"
typedef struct { uint32_t size, crc, frame, length; } pet_sync_info_t;
static pet_sync_info_t factory_info[PET_SLOTS];

static bool pet_info(unsigned i, pet_sync_info_t *out)
{
    if (!pet_view_part || !occupied(i)) return false;
    const pet_extent_t *slot = &gallery.slots[i];
    bool user = slot->size != 0;
    if (!user && !flight_size && factory_info[i].size) {
        *out = factory_info[i];
        return true;
    }
    uint32_t base = user ? slot->base : 0;
    uint32_t limit = user ? slot->size : gallery_start;
    if(!user && flight_size)limit=flight_size;
    if((user||flight_size) && !stage_range(&base,&limit))return false;
    uint32_t off[PET_VIEW_CELLS + 1];
    uint32_t pos = 16 + (user ? 0 : i * PET_VIEW_CELLS * 4);
    if (base > pet_view_part->size || limit > pet_view_part->size - base ||
        pos > limit || sizeof(off) > limit - pos ||
        esp_partition_read(pet_view_part, base + pos, off, sizeof(off)) != ESP_OK ||
        off[PET_VIEW_CELLS] > limit || off[0] < pos + sizeof(off)) return false;
    for (unsigned k = 0; k < PET_VIEW_CELLS; k++)
        if (off[k+1] <= off[k]) return false;
    out->frame = base + off[6];
    out->length = off[7] - off[6];
    if (user) {
        out->size = slot->size;
        out->crc = slot->crc;
    } else {
        // Factory assets share a container. Fingerprint this pet's frame data.
        out->size = off[PET_VIEW_CELLS] - off[0];
        const void *ptr;
        esp_partition_mmap_handle_t map;
        if (esp_partition_mmap(pet_view_part, base+off[0], out->size,
                               ESP_PARTITION_MMAP_DATA, &ptr, &map) != ESP_OK) return false;
        out->crc = esp_rom_crc32_le(0, ptr, out->size);
        esp_partition_munmap(map);
        factory_info[i] = *out;
    }
    return true;
}

cJSON *gadget_preview(unsigned i, uint32_t crc, uint32_t size, uint32_t offset)
{
    if (!ui_lock()) return NULL;
    pet_sync_info_t info;
    cJSON *reply = NULL;
    if (pet_info(i, &info) && info.crc == crc && info.size == size &&
        offset < info.length && info.length <= 81920) {
        uint8_t *data = malloc(768 + 1025);
        size_t n = info.length - offset, written;
        if (n > 768) n = 768;
        if (data && esp_partition_read(pet_view_part, info.frame + offset, data, n) == ESP_OK &&
            mbedtls_base64_encode(data + 768, 1025, &written, data, n) == 0) {
            reply = cJSON_CreateObject();
            if (reply) {
                cJSON_AddNumberToObject(reply, "total", info.length);
                cJSON_AddNumberToObject(reply, "offset", offset);
                cJSON_AddStringToObject(reply, "data", (char *)data + 768);
            }
        }
        free(data);
    }
    ui_unlock();
    return reply;
}
