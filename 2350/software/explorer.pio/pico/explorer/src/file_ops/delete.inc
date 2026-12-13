// Delete folder and file
//
// Part of the Explorer firmware translation unit: this file is #included by
// explorer.c (see the feature list there) and is not compiled on its own.

static bool flash_store_delete_entry(uint16_t record_index);

// D on a folder: remove it only when it is empty (f_unlink refuses otherwise).
// CTRL_MAPPER tells the menu why a delete failed (DELETE_ERR_*).
static void __noinline process_delete_folder_request(const char *name) {
    char path[SD_PATH_MAX];
    int written = snprintf(path, sizeof(path), "%s/%s", is_root_path(sd_current_path) ? "" : sd_current_path, name);

    ctrl_mapper_value = DELETE_ERR_IO;
    if (is_excluded_folder(name) || !sd_mount_card() || written <= 0 || (size_t)written >= sizeof(path)) {
        ctrl_cmd_state = 0;
        return;
    }
    sd_activity_note();
    FRESULT fr = f_unlink(path);
    if (fr == FR_OK) {
        printf("RMDIR: %s removed\n", path);
        ctrl_mapper_value = 0;
        refresh_requested = true;
        ctrl_ack_value = 1;
    } else {
        printf("RMDIR: %s failed fr=%d\n", path, (int)fr);
        if (fr == FR_DENIED) {
            ctrl_mapper_value = DELETE_ERR_NOT_EMPTY;
        }
        ctrl_cmd_state = 0;
    }
}

static void process_delete_sd_file_request(void) {
    ctrl_ack_value = 0;
    ctrl_mapper_value = 0;
    cancel_refresh_work();

    uint16_t index = query_filtered_index();
    if (index >= total_record_count) {
        ctrl_cmd_state = 0;
        return;
    }

    uint16_t record_index = filtered_indices[index];
    if (record_index >= full_record_count) {
        ctrl_cmd_state = 0;
        return;
    }
    if ((records[record_index].Mapper & FOLDER_FLAG) != 0) {
        char folder[sizeof(records[0].Name) + 1];
        memcpy(folder, records[record_index].Name, sizeof(records[0].Name));
        folder[sizeof(records[0].Name)] = '\0';
        process_delete_folder_request(folder);
        return;
    }

    if ((records[record_index].Mapper & SOURCE_SD_FLAG) == 0) {
        if (flash_store_delete_entry(record_index)) {
            refresh_requested = true;
            ctrl_ack_value = 1;
        } else {
            ctrl_cmd_state = 0;
        }
        return;
    }

    if (!sd_mount_card() || sd_path_offsets[record_index] == 0xFFFF) {
        ctrl_cmd_state = 0;
        return;
    }

    char pvc_path[SD_PATH_MAX];
    bool has_pvc_path = build_pvc_options_path(record_index, pvc_path, sizeof(pvc_path));
    sd_activity_note();
    if (f_unlink(sd_path_buffer + sd_path_offsets[record_index]) == FR_OK) {
        refresh_requested = true;
        FRESULT pvc_result = has_pvc_path ? f_unlink(pvc_path) : FR_NO_FILE;
        if (pvc_result == FR_OK || pvc_result == FR_NO_FILE || pvc_result == FR_NO_PATH) {
            ctrl_ack_value = 1;
        } else {
            ctrl_cmd_state = 0;
        }
    } else {
        ctrl_cmd_state = 0;
    }
}
