/* pet_upload.h - ESP-IDF 5.5 (S3) static pet upload module.
   Include only from setup_command.c; single BLE worker task, no locking,
   no dynamic buffers except the returned cJSON object. */
#pragma once
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <math.h>
#include "cJSON.h"
#include "esp_err.h"
#include "esp_partition.h"
#include "esp_timer.h"
#include "esp_rom_crc.h"
#include "mbedtls/base64.h"

#include "pet_allocator.h"
#define PET_IDLE_US     (120LL * 1000000LL)
#define PET_MAX_B64     384
#define PET_MAX_RAW     288

extern int32_t gadget_allocate_pet(uint32_t size);
extern bool gadget_install_slot(int slot, uint32_t base, uint32_t size, uint32_t crc);

static struct {
    bool busy; int slot; uint32_t size, expect_crc, crc, written, base;
    const esp_partition_t *part;
} s_pet;
static int64_t s_pet_touch;
extern unsigned setup_session_number(void);
extern void setup_extend_upload(void);
static unsigned upload_session;
static uint8_t s_pet_raw[PET_MAX_RAW];

static cJSON *pet_upload(const char *op, cJSON *root);

static bool pet_int(cJSON *root, const char *key, int64_t lo, int64_t hi, int64_t *out)
{
    cJSON *it = cJSON_GetObjectItem(root, key);
    double d; int64_t v;
    if (it == NULL || !cJSON_IsNumber(it)) return false;
    d = cJSON_GetNumberValue(it);
    if (!isfinite(d) || d < (double)lo || d > (double)hi) return false;
    v = (int64_t)d;
    if ((double)v != d) return false;               /* integer fields only */
    *out = v;
    return true;
}

static cJSON *pet_reply(uint32_t next)
{
    cJSON *num = cJSON_CreateNumber((double)next), *obj = cJSON_CreateObject();
    if (num == NULL || obj == NULL) { cJSON_Delete(num); cJSON_Delete(obj); return NULL; }
    cJSON_AddItemToObject(obj, "next", num);         /* void in cJSON < 1.7 */
    return obj;
}

static bool pet_expired(void)
{
    if (s_pet.busy && esp_timer_get_time() - s_pet_touch > PET_IDLE_US) {   /* 120 s idle */
        memset(&s_pet, 0, sizeof(s_pet)); return true;
    }
    return false;
}

static cJSON *pet_upload(const char *op, cJSON *root)
{
    const esp_partition_t *part = NULL; const char *b64 = NULL; cJSON *d = NULL; uint32_t base = 0, align = 0, psize = 0, size = 0;
    int64_t off = 0, sz = 0, crc = 0; size_t blen = 0, olen = 0; int slot = 0;
    if (op == NULL || root == NULL || !cJSON_IsObject(root)) return NULL;
    if (upload_session != setup_session_number()) s_pet.busy=false;
    if (strcmp(op, "pet.begin") == 0) {
        if (!pet_int(root, "size", 1, (int64_t)PET_MAX_SIZE, &sz)) return NULL;
        if (!pet_int(root, "crc32", 0, 4294967295LL, &crc)) return NULL;
        part = esp_partition_find_first(ESP_PARTITION_TYPE_ANY, ESP_PARTITION_SUBTYPE_ANY, "pets");
        if (part == NULL) return NULL;
        int64_t target;
        if (!pet_int(root,"slot",1,PET_SLOTS,&target) || (s_pet.busy && !pet_expired())) return NULL;
        slot=(int)target-1;
        int32_t available=gadget_allocate_pet((uint32_t)sz);
        if (available<0) return NULL;
        base=(uint32_t)available;
        align = ((uint32_t)sz + 4096u - 1) & ~(uint32_t)(4096u - 1);
        psize = part->size;
        if (base >= psize || align > PET_MAX_SIZE || base + align > psize) return NULL;
        upload_session=setup_session_number();
        s_pet.busy=false;
        setup_extend_upload();
        if (esp_partition_erase_range(part, base, align) != ESP_OK) return NULL;
        memset(&s_pet, 0, sizeof(s_pet));
        s_pet.busy = true; s_pet.slot = slot; s_pet.size = (uint32_t)sz;
        s_pet.expect_crc = (uint32_t)crc; s_pet.crc = 0; s_pet.written = 0;
        s_pet.base = base; s_pet.part = part;
        s_pet_touch = esp_timer_get_time();
        return pet_reply(0);
    }
    if (strcmp(op, "pet.write") == 0) {
        if (!s_pet.busy || pet_expired()) return NULL;
        if (!pet_int(root, "offset", 0, (int64_t)s_pet.size - 1, &off)) return NULL;
        if ((uint32_t)off != s_pet.written) return NULL;     /* exact sequential */
        d = cJSON_GetObjectItem(root, "data");
        b64 = (d && cJSON_IsString(d)) ? cJSON_GetStringValue(d) : NULL;
        if (b64 == NULL) return NULL;
        blen = strlen(b64);
        if (blen == 0 || blen > PET_MAX_B64) return NULL;
        if (mbedtls_base64_decode(s_pet_raw, sizeof(s_pet_raw), &olen, (const unsigned char *)b64, blen) != 0) return NULL;
        if (olen == 0 || olen > PET_MAX_RAW || s_pet.written + olen > s_pet.size) return NULL;
        if (esp_partition_write(s_pet.part, s_pet.base + s_pet.written, s_pet_raw, olen) != ESP_OK) return NULL;
        s_pet.crc = esp_rom_crc32_le(s_pet.crc, s_pet_raw, olen);   /* rolling, init 0 = zlib crc32 */
        s_pet.written += (uint32_t)olen;
        s_pet_touch = esp_timer_get_time();
        setup_extend_upload();
        return pet_reply(s_pet.written);
    }
    if (strcmp(op, "pet.commit") == 0) {
        if (!s_pet.busy || pet_expired()) return NULL;
        if (s_pet.written != s_pet.size) return NULL;        /* all bytes written */
        if (s_pet.crc != s_pet.expect_crc) return NULL;      /* CRC must match */
        if (!gadget_install_slot(s_pet.slot, s_pet.base, s_pet.size, s_pet.crc)) return NULL;
        size = s_pet.size;
        memset(&s_pet, 0, sizeof(s_pet));
        return pet_reply(size);
    }
    if (strcmp(op, "pet.cancel") == 0) {                    /* stop */
        size = s_pet.busy ? s_pet.written : 0;
        memset(&s_pet, 0, sizeof(s_pet));
        return pet_reply(size);
    }
    return NULL;
}
