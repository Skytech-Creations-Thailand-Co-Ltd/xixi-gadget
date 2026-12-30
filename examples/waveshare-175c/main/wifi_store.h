#ifndef OG_WAVESHARE_WIFI_STORE_H
#define OG_WAVESHARE_WIFI_STORE_H

#include <stdbool.h>

#include "cJSON.h"
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Wi-Fi station setup and credential storage for the Waveshare 175C board.
 *
 * NVS must already be initialized (nvs_flash_init) before setup_wifi_init().
 * Up to WIFI_MAX_PROFILES profiles are kept in the "wifi_store" NVS namespace.
 * Credentials are never returned to the caller and never logged.
 */

/* Bring up netif, the event loop, Wi-Fi STA in RAM storage mode. */
esp_err_t setup_wifi_init(void);

/* True when the station holds a valid IP address. */
bool setup_wifi_online(void);

/* Store or update one profile. False when the profile table is full. */
bool wifi_save(const char *ssid, const char *password);

/* Connect to a stored profile and block until an IP is obtained or timeout. */
bool wifi_join(const char *ssid);
bool wifi_forget(const char *ssid);

/* {"networks":[{"ssid","secure"}],"max":8,"current":"ssid"} */
cJSON *wifi_list_json(void);

/*
 * {"networks":[{"ssid","rssi","channel","secure"}]} served in pages of at
 * most WIFI_SCAN_PAGE_SIZE records. Offset 0 starts a new scan, an offset
 * above 0 continues the snapshot of that scan. While access points remain the
 * reply carries "next" with the offset of the following page; the last page
 * omits it.
 */
cJSON *wifi_scan_json(int offset);

#ifdef __cplusplus
}
#endif

#endif
