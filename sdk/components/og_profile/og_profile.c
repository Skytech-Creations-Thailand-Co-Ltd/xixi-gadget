#include "og_profile.h"

#include <string.h>

static bool has_cap(const og_device_profile_t *profile,
                    og_capability_t capability) {
    return (profile->capabilities & (uint32_t)capability) != 0;
}

og_err_t og_profile_validate(const og_device_profile_t *profile) {
    if (profile == NULL || profile->ops == NULL || profile->profile_id == NULL) {
        return OG_ERR_INVALID_ARG;
    }

    if (profile->abi_version != OG_PROFILE_ABI_VERSION) {
        return OG_ERR_UNSUPPORTED;
    }

    const size_t id_len = strnlen(profile->profile_id, OG_PROFILE_ID_MAX);
    if (id_len == 0 || id_len >= OG_PROFILE_ID_MAX ||
        profile->ops->init == NULL) {
        return OG_ERR_INVALID_ARG;
    }

    if (has_cap(profile, OG_DISPLAY) &&
        (profile->display_width == 0 || profile->display_height == 0 ||
         profile->ops->display_blit_rgb565 == NULL)) {
        return OG_ERR_INVALID_ARG;
    }

    if (has_cap(profile, OG_TOUCH) && profile->ops->read_touch == NULL) {
        return OG_ERR_INVALID_ARG;
    }

    if (has_cap(profile, OG_BUTTONS) && profile->ops->read_buttons == NULL) {
        return OG_ERR_INVALID_ARG;
    }

    if (has_cap(profile, OG_AUDIO_INPUT) &&
        (profile->audio_frame_max_samples == 0 ||
         profile->ops->audio_start == NULL || profile->ops->audio_read == NULL ||
         profile->ops->audio_stop == NULL)) {
        return OG_ERR_INVALID_ARG;
    }

    if (has_cap(profile, OG_AUDIO_OUTPUT) &&
        (profile->audio_frame_max_samples == 0 ||
         profile->ops->audio_start == NULL || profile->ops->audio_write == NULL ||
         profile->ops->audio_stop == NULL)) {
        return OG_ERR_INVALID_ARG;
    }

    return OG_OK;
}
