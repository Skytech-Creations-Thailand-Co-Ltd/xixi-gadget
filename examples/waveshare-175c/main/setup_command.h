#ifndef OG_WAVESHARE_SETUP_COMMAND_H
#define OG_WAVESHARE_SETUP_COMMAND_H

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Maximum accepted request length in bytes (bounded messages, 2 KiB). */
#define OG_SETUP_COMMAND_MAX_REQUEST 2048u

/*
 * Handle one local setup request.
 *
 * The request is a JSON object with a string "id" and a string "op". The
 * reply is written into `reply` (NUL terminated, at most `size` bytes) as
 * either {"id":...,"ok":true,"result":{...}} or
 * {"id":...,"ok":false,"error":{"code":"unsupported"|"failed"}}.
 *
 * Returns true when a reply was serialized into `reply`, false when the
 * arguments are invalid or the reply does not fit in `size` bytes.
 *
 * Request payloads (passwords, enrollment codes, URLs) are never logged.
 */
bool setup_compact_info(char *reply, size_t size);
bool setup_command(const char *request, char *reply, size_t size);

#ifdef __cplusplus
}
#endif

#endif /* OG_WAVESHARE_SETUP_COMMAND_H */
