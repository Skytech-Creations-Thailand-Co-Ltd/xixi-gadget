#include "mode_settings.h"
/*
 * File: examples/waveshare-175c/main/setup_command.c
 *
 * Bridge command handler for the Waveshare 175C setup channel.
 *
 * Supported ops
 *   wifi.add       {ssid, password?}       persist a network
 *   wifi.join      {ssid}                  join a network
 *   wifi.list      {}                      stored networks
 *   wifi.scan      {}                      visible networks
 *   hub.configure  {url, enrollment_code?} enroll with the hub
 *   audio.routes   {}                      built-in routes only
 *   device.info    {}                      identity and capability document
 *
 * Any other op is answered with error code "unsupported".
 * No request content (ssid, password, url, enrollment_code) is ever logged.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_err.h"

#if defined(__has_include)
#  if __has_include("esp_app_desc.h")
#    include "esp_app_desc.h"
#    define SETUP_COMMAND_HAVE_APP_DESC 1
#  endif
#  if __has_include("esp_efuse.h")
#    include "esp_efuse.h"
#    define SETUP_COMMAND_HAVE_EFUSE 1
#  endif
#  if __has_include("esp_mac.h")
#    include "esp_mac.h"
#    define SETUP_COMMAND_HAVE_MAC 1
#  endif
#endif

#include "setup_command.h"
#include "setup_ble.h"
#include "wifi_store.h"
#include "pet_upload.h"
extern cJSON *gadget_pet_reply(const char *, unsigned, uint32_t, uint32_t);
extern cJSON *gadget_preview(unsigned, uint32_t, uint32_t, uint32_t);

extern const char *configured_hub_url(void);
extern bool configure_hub(const char *url, const char *enrollment_code);

#define SETUP_CODE_UNSUPPORTED     "unsupported"
#define SETUP_CODE_FAILED          "failed"

#define SETUP_PROFILE_ID           "waveshare-175c"
#define SETUP_PROTOCOL_VERSION     1
#define SETUP_ABI_VERSION          1
#define SETUP_DEVICE_ID_PREFIX     "ST112-"
#define SETUP_FIRMWARE_FALLBACK    "0.0.0"

static const char *const setup_capabilities[] = {
    "phone.unpair",
    "wifi.add",
    "j26.scan",
#ifdef OG_J26
    "j26.status", "j26.pair", "audio.select",
#endif
    "wifi.join",
    "wifi.list", "modes.get", "modes.set",
    "wifi.forget",
    "life.get","life.set","pet.growth",
    "pet.list","pet.select","pet.preview","pet.select_slot","pet.slots","pet.begin","pet.write","pet.commit","pet.cancel",
    "wifi.scan",
    "hub.configure",
    "audio.routes",
    "device.info",
};

/* Result of one op: either an owned result object or an error code. */
typedef struct {
    cJSON *result;   /* owned by the caller when non NULL */
    const char *code;    /* error code, used only when result == NULL */
    const char *message; /* error detail, used only when result == NULL */
} setup_op_result_t;

/* ------------------------------------------------------------------ */
/* helpers                                                             */
/* ------------------------------------------------------------------ */

static bool setup_get_string(cJSON *root, const char *key, const char **out)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        return false;
    }
    *out = item->valuestring;
    return true;
}

static bool setup_get_optional_string(cJSON *root, const char *key,
                                      const char *fallback, const char **out)
{
    cJSON *item = cJSON_GetObjectItemCaseSensitive(root, key);
    if (item == NULL || cJSON_IsNull(item)) {
        *out = fallback;
        return true;
    }
    if (!cJSON_IsString(item) || item->valuestring == NULL) {
        return false;
    }
    *out = item->valuestring;
    return true;
}

/*
 * Reads the factory MAC. The efuse default MAC is preferred because it is the
 * value burned at production time; the derived station MAC is only a fallback.
 */
static void setup_read_factory_mac(uint8_t mac[6])
{
    memset(mac, 0, 6);
#if SETUP_COMMAND_HAVE_EFUSE
    if (esp_efuse_mac_get_default(mac) == ESP_OK) {
        return;
    }
#endif
#if SETUP_COMMAND_HAVE_MAC
    if (esp_read_mac(mac, ESP_MAC_WIFI_STA) == ESP_OK) {
        return;
    }
#endif
}

/* Builds "ST112-" plus the last three factory MAC bytes, uppercase hex. */
void setup_make_device_id(char *out, size_t out_size)
{
    uint8_t mac[6];
    setup_read_factory_mac(mac);
    snprintf(out, out_size, SETUP_DEVICE_ID_PREFIX "%02X%02X%02X",
             mac[3], mac[4], mac[5]);
}

static const char *setup_firmware_version(void)
{
#if SETUP_COMMAND_HAVE_APP_DESC
    const esp_app_desc_t *desc = esp_app_get_description();
    if (desc != NULL && desc->version[0] != '\0') {
        return desc->version;
    }
#endif
    return SETUP_FIRMWARE_FALLBACK;
}

/* ------------------------------------------------------------------ */
/* reply serialization                                                 */
/* ------------------------------------------------------------------ */

static bool setup_write_reply(char *reply, size_t size, cJSON *root)
{
    char *text = cJSON_PrintUnformatted(root);
    cJSON_Delete(root);
    if (text == NULL) {
        reply[0] = '\0';
        return false;
    }

    size_t len = strlen(text);
    if (len + 1 <= size) {
        memcpy(reply, text, len + 1);
        cJSON_free(text);
        return true;
    }
    cJSON_free(text);

    /* Reply did not fit: fall back to the smallest possible error document. */
    char compact[160];
    int n = snprintf(compact, sizeof(compact),
                     "{\"id\":\"\",\"ok\":false,\"error\":"
                     "{\"code\":\"failed\",\"message\":\"reply too large\"}}");
    if (n > 0 && (size_t)n + 1 <= size) {
        memcpy(reply, compact, (size_t)n + 1);
        return true;
    }

    reply[0] = '\0';
    return false;
}

static bool setup_reply_ok(char *reply, size_t size, const char *id, cJSON *result)
{
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        cJSON_Delete(result);
        return false;
    }

    if (result == NULL) {
        result = cJSON_CreateObject();
        if (result == NULL) {
            cJSON_Delete(root);
            return false;
        }
    }
    if (!cJSON_IsObject(result)) {
        cJSON *wrapped = cJSON_CreateObject();
        if (wrapped == NULL) {
            cJSON_Delete(result);
            cJSON_Delete(root);
            return false;
        }
        cJSON_AddItemToObject(wrapped, "value", result);
        result = wrapped;
    }

    if (!cJSON_AddStringToObject(root, "id", (id != NULL) ? id : "")) {
        cJSON_Delete(result);
        cJSON_Delete(root);
        return false;
    }
    cJSON_AddBoolToObject(root, "ok", true);
    if (!cJSON_AddItemToObject(root, "result", result)) {
        cJSON_Delete(result);
        cJSON_Delete(root);
        return false;
    }

    return setup_write_reply(reply, size, root);
}

static bool setup_reply_error(char *reply, size_t size, const char *id,
                              const char *code, const char *message)
{
    cJSON *root = cJSON_CreateObject();
    if (root == NULL) {
        return false;
    }

    if (!cJSON_AddStringToObject(root, "id", (id != NULL) ? id : "")) {
        cJSON_Delete(root);
        return false;
    }
    cJSON_AddBoolToObject(root, "ok", false);

    cJSON *error = cJSON_AddObjectToObject(root, "error");
    if (error == NULL) {
        cJSON_Delete(root);
        return false;
    }
    cJSON_AddStringToObject(error, "code",
                            (code != NULL) ? code : SETUP_CODE_FAILED);
    if (message != NULL) {
        cJSON_AddStringToObject(error, "message", message);
    }

    return setup_write_reply(reply, size, root);
}

/* ------------------------------------------------------------------ */
/* op handlers                                                         */
/* ------------------------------------------------------------------ */

static setup_op_result_t setup_op_wifi_add(cJSON *root)
{
    setup_op_result_t out = { NULL, SETUP_CODE_FAILED, "missing ssid" };

    const char *ssid = NULL;
    if (!setup_get_string(root, "ssid", &ssid) || ssid[0] == '\0') {
        return out;
    }

    const char *password = "";
    if (!setup_get_optional_string(root, "password", "", &password)) {
        out.message = "invalid password";
        return out;
    }

    if (!wifi_save(ssid, password)) {
        out.message = "wifi save failed";
        return out;
    }

    out.result = cJSON_CreateObject();
    if (out.result == NULL) {
        out.message = "out of memory";
    }
    return out;
}

static setup_op_result_t setup_op_wifi_join(cJSON *root)
{
    setup_op_result_t out = { NULL, SETUP_CODE_FAILED, "missing ssid" };

    const char *ssid = NULL;
    if (!setup_get_string(root, "ssid", &ssid) || ssid[0] == '\0') {
        return out;
    }

    if (!wifi_join(ssid)) {
        out.message = "wifi join failed";
        return out;
    }

    out.result = cJSON_CreateObject();
    if (out.result == NULL) {
        out.message = "out of memory";
    }
    return out;
}

static setup_op_result_t setup_op_wifi_list(void)
{
    setup_op_result_t out = { NULL, SETUP_CODE_FAILED, "wifi list unavailable" };

    cJSON *store = wifi_list_json();
    if (store == NULL) {
        return out;
    }
    if (!cJSON_IsObject(store)) {
        cJSON *wrapped = cJSON_CreateObject();
        if (wrapped == NULL) {
            cJSON_Delete(store);
            out.message = "out of memory";
            return out;
        }
        cJSON_AddItemToObject(wrapped, "value", store);
        store = wrapped;
    }

    out.result = store;
    out.code = NULL;
    out.message = NULL;
    return out;
}

static setup_op_result_t setup_op_wifi_scan(cJSON *root)
{
    setup_op_result_t out = { NULL, SETUP_CODE_FAILED, "wifi scan unavailable" };
    cJSON *arg=cJSON_GetObjectItemCaseSensitive(root,"offset");
    if (arg && (!cJSON_IsNumber(arg) || arg->valueint<0 || arg->valueint>65535 ||
                arg->valuedouble!=arg->valueint)) {
        out.message="invalid offset";
        return out;
    }
    cJSON *store = wifi_scan_json(arg ? arg->valueint : 0);
    if (store == NULL) {
        return out;
    }
    if (!cJSON_IsObject(store)) {
        cJSON *wrapped = cJSON_CreateObject();
        if (wrapped == NULL) {
            cJSON_Delete(store);
            out.message = "out of memory";
            return out;
        }
        cJSON_AddItemToObject(wrapped, "value", store);
        store = wrapped;
    }

    out.result = store;
    out.code = NULL;
    out.message = NULL;
    return out;
}

static setup_op_result_t setup_op_hub_configure(cJSON *root)
{
    setup_op_result_t out = { NULL, SETUP_CODE_FAILED, "missing url" };

    const char *url = NULL;
    if (!setup_get_string(root, "url", &url) || url[0] == '\0') {
        return out;
    }

    const char *enrollment_code = "";
    if (!setup_get_optional_string(root, "enrollment_code", "", &enrollment_code)) {
        out.message = "invalid enrollment_code";
        return out;
    }

    if (!configure_hub(url, enrollment_code)) {
        out.message = "hub configure failed";
        return out;
    }

    out.result = cJSON_CreateObject();
    if (out.result == NULL) {
        out.message = "out of memory";
    }
    return out;
}

/*
 * The board exposes a fixed set of built-in audio routes. There is no runtime
 * API to enumerate or reconfigure them, so the op is answered with the
 * built-in (read only) view and carries no configurable fields.
 */
#ifdef OG_J26
extern bool j26_ready(void);
extern bool j26_select(const char *id);
static volatile bool use_j26;
static bool discovered;
bool j26_active(void) { return use_j26 && j26_ready(); }
#else
static bool j26_active(void) { return false; }
#endif

static setup_op_result_t setup_op_audio_routes(void)
{
    setup_op_result_t out = { NULL, SETUP_CODE_FAILED, "out of memory" };

    out.result = cJSON_CreateObject();
    if (out.result == NULL) {
        return out;
    }

    cJSON *routes = cJSON_AddArrayToObject(out.result, "routes");
    if (routes) cJSON_AddItemToArray(routes, cJSON_CreateString("built-in"));
#ifdef OG_J26
    if (routes && j26_ready()) cJSON_AddItemToArray(routes,cJSON_CreateString("J26"));
#endif
    cJSON_AddStringToObject(out.result,"active_route",j26_active()?"J26":"built-in");
    out.code = NULL;
    out.message = NULL;
    return out;
}

/* A single GATT attribute is limited to 512 bytes. The command channel
 * retains the full device.info response, delivered in indications. */
bool setup_compact_info(char *reply, size_t size)
{
    char serial[16];
    setup_make_device_id(serial, sizeof(serial));
    cJSON *result = cJSON_CreateObject();
    if (!result) return false;
    cJSON_AddStringToObject(result, "device_id", serial);
    cJSON_AddStringToObject(result, "serial", serial);
    cJSON_AddStringToObject(result, "part_number", "ST112");
    cJSON_AddBoolToObject(result, "compact", true);
    cJSON *caps = cJSON_AddArrayToObject(result, "capabilities");
    if (caps) {
        for (size_t i = 0; i < sizeof(setup_capabilities)/sizeof(setup_capabilities[0]); ++i)
            cJSON_AddItemToArray(caps, cJSON_CreateString(setup_capabilities[i]));
    }
    return setup_reply_ok(reply, size, "info", result);
}

static setup_op_result_t setup_op_device_info(void)
{
    setup_op_result_t out = { NULL, SETUP_CODE_FAILED, "out of memory" };

    cJSON *result = cJSON_CreateObject();
    if (result == NULL) {
        return out;
    }

    char device_id[16];
    setup_make_device_id(device_id, sizeof(device_id));

    const char *hub = configured_hub_url();
    if (hub && *hub) cJSON_AddStringToObject(result, "hub_url", hub);
    cJSON_AddStringToObject(result, "part_number", "ST112");
    cJSON_AddStringToObject(result, "model", "ESP32-S3-Touch-AMOLED-1.75C");
    cJSON_AddStringToObject(result, "app", "gadget-hub");
    cJSON_AddStringToObject(result, "description", "Touch display, mic, speaker, BLE and Wi-Fi. No GPS or 4G.");
    cJSON_AddStringToObject(result, "telemetry_schema", "none");
    cJSON_AddArrayToObject(result, "sensors");
    cJSON_AddFalseToObject(result, "obd");
    cJSON_AddStringToObject(result, "profile_id", SETUP_PROFILE_ID);
    cJSON_AddNumberToObject(result, "protocol_version", SETUP_PROTOCOL_VERSION);
    cJSON_AddNumberToObject(result, "abi_version", SETUP_ABI_VERSION);
    cJSON_AddStringToObject(result, "serial", device_id);
    cJSON_AddStringToObject(result, "device_id", device_id);
    cJSON_AddStringToObject(result, "firmware_version", setup_firmware_version());

    cJSON *capabilities = cJSON_AddArrayToObject(result, "capabilities");
    if (capabilities != NULL) {
        for (size_t i = 0; i < (sizeof(setup_capabilities) / sizeof(setup_capabilities[0])); i++) {
            cJSON_AddItemToArray(capabilities, cJSON_CreateString(setup_capabilities[i]));
        }
    }

    out.result = result;
    out.code = NULL;
    out.message = NULL;
    return out;
}

/* ------------------------------------------------------------------ */
/* public entry point                                                  */
/* ------------------------------------------------------------------ */

bool setup_command(const char *request, char *reply, size_t size)
{
    if (reply == NULL || size == 0) {
        return false;
    }
    reply[0] = '\0';

    if (request == NULL) {
        return setup_reply_error(reply, size, "", SETUP_CODE_FAILED, "missing request");
    }

    size_t len = strlen(request);
    if (len == 0) {
        return setup_reply_error(reply, size, "", SETUP_CODE_FAILED, "empty request");
    }
    if (len > OG_SETUP_COMMAND_MAX_REQUEST) {
        return setup_reply_error(reply, size, "", SETUP_CODE_FAILED, "request too large");
    }

    /* Bounded parse: the whole buffer must be consumed by one JSON value. */
    cJSON *root = cJSON_ParseWithLengthOpts(request, len + 1, NULL, 1);
    if (root == NULL || !cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return setup_reply_error(reply, size, "", SETUP_CODE_FAILED, "malformed request");
    }

    const char *id = NULL;
    if (!setup_get_string(root, "id", &id)) {
        cJSON_Delete(root);
        return setup_reply_error(reply, size, "", SETUP_CODE_FAILED, "missing id");
    }

    char saved_id[65];
    if(strlen(id)>=sizeof(saved_id)){cJSON_Delete(root);return false;}
    strcpy(saved_id,id);
    id=saved_id;
    const char *op = NULL;
    if (!setup_get_string(root, "op", &op)) {
        cJSON_Delete(root);
        return setup_reply_error(reply, size, id, SETUP_CODE_FAILED, "missing op");
    }

    extern bool xixi_audio_busy(void);
    if (xixi_audio_busy() && (!strcmp(op,"wifi.scan") || !strcmp(op,"j26.scan") ||
        !strcmp(op,"j26.unpair") || !strcmp(op,"j26.pair") || !strcmp(op,"pet.preview") || !strcmp(op,"pet.begin") ||
        !strcmp(op,"pet.write") || !strcmp(op,"pet.commit"))) {
        cJSON_Delete(root);
        return setup_reply_error(reply,size,id,SETUP_CODE_FAILED,"Audio active. Retry after playback.");
    }
    setup_op_result_t out;
    if (!strcmp(op,"life.get") || !strcmp(op,"life.set")){
        extern cJSON *companion_command(cJSON *,bool);
        out=(setup_op_result_t){companion_command(root,!strcmp(op,"life.set")),SETUP_CODE_FAILED,"Cannot verify companion settings"};
    } else if (!strcmp(op, "phone.unpair")) {
        const char *serial=NULL, *confirm=NULL;
        char own[40];
        setup_make_device_id(own,sizeof(own));
        out=(setup_op_result_t){NULL,SETUP_CODE_FAILED,"unpair not confirmed"};
        if (setup_get_string(root,"device_id",&serial) && !strcmp(own,serial) &&
            setup_get_string(root,"confirm",&confirm) && !strcmp(confirm,"unpair")) {
            cJSON *ack=cJSON_CreateObject();
            if (ack && cJSON_AddStringToObject(ack,"device_id",own) &&
                cJSON_AddBoolToObject(ack,"unpaired",true) && setup_ble_unpair_current())
                out.result=ack;
            else cJSON_Delete(ack);
        }
    } else if (strcmp(op, "wifi.add") == 0) {
        out = setup_op_wifi_add(root);
    } else if (strcmp(op, "wifi.join") == 0) {
        out = setup_op_wifi_join(root);
    } else if (!strcmp(op,"wifi.forget")) {
        const char *ssid=NULL,*confirmation=NULL;
        bool ok=setup_get_string(root,"confirm",&confirmation) && !strcmp(confirmation,"forget") &&
                setup_get_string(root,"ssid",&ssid) && wifi_forget(ssid);
        out=(setup_op_result_t){ok?cJSON_CreateObject():NULL,SETUP_CODE_FAILED,"Could not forget Wi-Fi"};
    } else if (!strcmp(op,"modes.get") || !strcmp(op,"modes.set")) {
        bool valid=true;
        if (!strcmp(op,"modes.set")) {
            const char *mode=NULL;
            const cJSON *voice=cJSON_GetObjectItemCaseSensitive(root,"voice");
            valid=setup_get_string(root,"mode",&mode) && cJSON_IsBool(voice) &&
                (!strcmp(mode,"meeting") || !strcmp(mode,"translation")) &&
                og_board_mode_save(!strcmp(mode,"translation"),cJSON_IsTrue(voice));
        }
        cJSON *result=valid ? cJSON_CreateObject() : NULL;
        if (result) {
            uint8_t flags=og_board_mode_flags();
            cJSON_AddBoolToObject(result,"meeting",(flags&1)!=0);
            cJSON_AddBoolToObject(result,"translation",(flags&2)!=0);
        }
        out=(setup_op_result_t){result,SETUP_CODE_FAILED,"Cannot update activation settings"};
    } else if (strcmp(op, "wifi.list") == 0) {
        out = setup_op_wifi_list();
    } else if (strcmp(op, "wifi.scan") == 0) {
        out = setup_op_wifi_scan(root);
    } else if (!strcmp(op,"pet.list") || !strcmp(op,"pet.select")) {
        const char *pet_id=NULL;
        bool valid=!strcmp(op,"pet.list") || setup_get_string(root,"pet_id",&pet_id);
        out=(setup_op_result_t){valid?gadget_pet_reply(pet_id,0,0,0):NULL,SETUP_CODE_FAILED,"Pet unavailable"};
    } else if (!strcmp(op,"pet.preview") || !strcmp(op,"pet.select_slot")) {
        int64_t slot, crc, size, offset;
        cJSON *result = NULL;
        if (pet_int(root,"slot",1,PET_SLOTS,&slot) &&
            pet_int(root,"crc32",0,UINT32_MAX,&crc) && pet_int(root,"size",1,UINT32_MAX,&size)) {
            if (!strcmp(op,"pet.select_slot"))
                result = gadget_pet_reply(NULL,slot,crc,size);
            else if (pet_int(root,"offset",0,81919,&offset))
                result = gadget_preview(slot-1,crc,size,offset);
        }
        out=(setup_op_result_t){result,SETUP_CODE_FAILED,"Reload pet list"};
    } else if (!strncmp(op,"pet.",4)) {
        out=(setup_op_result_t){pet_upload(op,root),SETUP_CODE_FAILED,"Pet upload rejected"};
    } else if (strcmp(op, "hub.configure") == 0) {
        out = setup_op_hub_configure(root);
    } else if (strcmp(op, "j26.scan") == 0) {
        extern cJSON *j26_scan(void);
        out = (setup_op_result_t){j26_scan(), SETUP_CODE_FAILED, "Scan unavailable"};
#ifdef OG_J26
        discovered=cJSON_GetArraySize(cJSON_GetObjectItemCaseSensitive(out.result,"devices"))>0;
    } else if (!strcmp(op,"j26.status")) {
        out=setup_op_audio_routes();
        bool ready=j26_ready();
        cJSON_AddBoolToObject(out.result,"paired",ready);
        cJSON_AddBoolToObject(out.result,"connected",ready);
        cJSON_AddBoolToObject(out.result,"discovered",ready || discovered);
    } else if (!strcmp(op,"j26.pair")) {
        const char *target=NULL;
        out=(setup_op_result_t){NULL,SETUP_CODE_FAILED,"Both earbuds must be ready"};
        if (setup_get_string(root,"device_id",&target) && j26_select(target) && j26_ready()) {
            use_j26=true;
            out=setup_op_audio_routes();
        }
    } else if (!strcmp(op,"audio.select")) {
        const char *route=NULL;
        out=(setup_op_result_t){NULL,SETUP_CODE_FAILED,"Route unavailable"};
        if (setup_get_string(root,"route_id",&route) &&
            (!strcmp(route,"built-in") || (!strcmp(route,"J26") && j26_ready()))) {
            use_j26=!strcmp(route,"J26");
            out=setup_op_audio_routes();
        }
#endif
    } else if (strcmp(op, "audio.routes") == 0) {
        out = setup_op_audio_routes();
    } else if (strcmp(op, "device.info") == 0) {
        out = setup_op_device_info();
    } else {
        /* Unknown command. */
        out.result = NULL;
        out.code = SETUP_CODE_UNSUPPORTED;
        out.message = "unsupported op";
    }

    cJSON_Delete(root);

    if (out.result == NULL) {
        const char *code = (out.code != NULL) ? out.code : SETUP_CODE_FAILED;
        return setup_reply_error(reply, size, id, code, out.message);
    }

    return setup_reply_ok(reply, size, id, out.result);
}
