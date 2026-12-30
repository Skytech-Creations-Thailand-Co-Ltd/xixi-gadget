/*
 * setup_ble.h - BLE setup service for the xixi computer bridge.
 *
 *   service  b6f30000-4d54-4c6a-a44b-0f774d640100   (advertised)
 *     info   b6f30001-...  read         JSON status produced by setup_command()
 *     cmd    b6f30002-...  write + rsp  request, queued to the setup worker
 *     reply  b6f30003-...  indicate     chunked command reply
 *     event  b6f30004-...  notify       asynchronous events
 *
 * The pairing is "display only": the bridge renders a fresh random six digit
 * passkey through the display callback, the peer types it in.  Only an
 * authenticated and encrypted (LE Secure Connections) link may use the
 * service.
 *
 * ESP-IDF 5.5.2 / NimBLE.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "esp_err.h"
void setup_ble_reset_local(void);
void setup_ble_resume_saved(void);
bool setup_ble_unpair_current(void);
#include "setup_command.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SETUP_BLE_UUID_SERVICE_STR "b6f30000-4d54-4c6a-a44b-0f774d640100"
#define SETUP_BLE_UUID_INFO_STR    "b6f30001-4d54-4c6a-a44b-0f774d640100"
#define SETUP_BLE_UUID_COMMAND_STR "b6f30002-4d54-4c6a-a44b-0f774d640100"
#define SETUP_BLE_UUID_REPLY_STR   "b6f30003-4d54-4c6a-a44b-0f774d640100"
#define SETUP_BLE_UUID_EVENT_STR   "b6f30004-4d54-4c6a-a44b-0f774d640100"

/* Maximum size of a command request and of a command reply, in bytes. */
#define SETUP_BLE_REQUEST_MAX 2048
#define SETUP_BLE_REPLY_MAX   2048

/*
 * Idle budget of every phone setup window, in seconds.  The countdown is
 * suspended while a link is being paired and runs again as soon as the
 * pairing is over.  When the budget is used up the window is closed and
 * setup_ble_take_idle_timeout() reports the idle timeout once.
 */
#define SETUP_BLE_WINDOW_SECONDS 900

/*
 * Initialise the NimBLE stack and the setup service.
 *
 * The display callback is invoked as follows:
 *   0           open the setup screen,
 *   1 .. 999999 show this six digit passkey,
 *   -1          close the setup screen and the session.
 *
 * display may be NULL.
 */
esp_err_t setup_ble_init(void (*display)(int code));

/*
 * Open the setup window: start advertising the service UUID and arm the
 * idle countdown (SETUP_BLE_WINDOW_SECONDS).  When the countdown expires
 * the peer is disconnected, the advertising stops and the idle timeout is
 * reported.  Calling it again re-opens the window and drops an idle
 * timeout that was not consumed yet.
 */
void setup_ble_open(void);

/*
 * One shot idle timeout flag.
 *
 * true is returned once after a setup window was closed because its idle
 * budget ran out.  An explicit close (setup_ble_finish) and the end of a
 * verified session never raise the flag.  The call that returns true
 * clears the flag.
 */
bool setup_ble_take_idle_timeout(void);

bool setup_repair_pending(void);
bool setup_repair_decide(bool approve);

#ifdef __cplusplus
}
#endif
