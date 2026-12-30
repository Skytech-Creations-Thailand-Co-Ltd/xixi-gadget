#pragma once

// Called only by the setup worker after confirmation.
static bool phone_reset(const ble_addr_t *expected)
{
    int count = 0;
    int n = 0;
    ble_addr_t phones[2];

    /* 1. Only one stored secure phone is allowed. */
    if (ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &count) != 0 || count != 1) {
        return false;
    }

    if (ble_store_util_bonded_peers(phones, &n, 2) != 0 ||
        n != 1) {
        return false;
    }

    /* 3. Reject the any-address: it never identifies a real phone. */
    {
        bool is_any = true;
        for (int i = 0; i < 6; i++) {
            if (phones[0].val[i] != 0) {
                is_any = false;
                break;
            }
        }
        if (is_any) {
            return false;
        }
    }

    /* 4. Optional caller-supplied identity check. */
    if (expected != NULL && ble_addr_cmp(&phones[0], expected) != 0) {
        return false;
    }

    /* 5. The stored key must be an authenticated Secure Connections LTK. */
    {
        struct ble_store_key_sec key_sec = {0};
        struct ble_store_value_sec value_sec = {0};

        key_sec.peer_addr = phones[0];
        if (ble_store_read_our_sec(&key_sec, &value_sec) != 0) {
            return false;
        }
        if (!value_sec.sc || !value_sec.authenticated ||
            value_sec.key_size != 16 || !value_sec.ltk_present) {
            return false;
        }
    }

    /* 6. Delete only this peer, then require an empty secure store. */
    if (ble_store_util_delete_peer(&phones[0]) != 0) {
        return false;
    }
    {
        int remaining = 0;
        if (ble_store_util_count(BLE_STORE_OBJ_TYPE_OUR_SEC, &remaining) != 0 ||
            remaining != 0) {
            return false;
        }
    }

    /* 7. Clear only the paired-phone flag in NVS. */
    {
        nvs_handle_t handle;
        esp_err_t open_err = nvs_open("xixi_ble", NVS_READWRITE, &handle);
        if (open_err != ESP_OK) {
            return false;
        }
        esp_err_t erase_err = nvs_erase_key(handle, "phone_paired");
        esp_err_t commit_err = nvs_commit(handle);
        nvs_close(handle);
        if (erase_err != ESP_OK && erase_err != ESP_ERR_NVS_NOT_FOUND) {
            return false;
        }
        if (commit_err != ESP_OK) {
            return false;
        }
    }

    return true;
}
