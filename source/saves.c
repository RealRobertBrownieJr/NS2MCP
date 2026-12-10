#include "saves.h"

#include <switch.h>

#include <stdio.h>
#include <string.h>

/* Up to 8 mounted save filesystems at once. Names are "save0".."save7". */
#define SAVE_SLOTS 8
static bool g_slot_used[SAVE_SLOTS];
static char g_slot_name[SAVE_SLOTS][8];

static void err_json(SB* out, const char* msg) {
    sb_puts(out, "{\"ok\":false,\"error\":");
    sb_json_str(out, msg);
    sb_puts(out, "}");
}

static void uid_hex(char* out, size_t sz, const AccountUid* uid) {
    snprintf(out, sz, "%016llx%016llx",
             (unsigned long long)uid->uid[0], (unsigned long long)uid->uid[1]);
}

bool saves_is_device(const char* dev) {
    for (int i = 0; i < SAVE_SLOTS; i++)
        if (g_slot_used[i] && !strcmp(dev, g_slot_name[i])) return true;
    return false;
}

/* Reads every save data info into a caller array; returns count (bounded). */
static int read_all_infos(FsSaveDataInfo* infos, int cap) {
    FsSaveDataInfoReader reader;
    if (R_FAILED(fsOpenSaveDataInfoReader(&reader, FsSaveDataSpaceId_All)))
        return -1;
    int total = 0;
    while (total < cap) {
        s64 got = 0;
        int want = cap - total;
        if (want > 32) want = 32;
        if (R_FAILED(fsSaveDataInfoReaderRead(&reader, infos + total,
                                              (size_t)want, &got)))
            break;
        if (got <= 0) break;
        total += (int)got;
        if (got < want) break;
    }
    fsSaveDataInfoReaderClose(&reader);
    return total;
}

static bool info_to_attr(const FsSaveDataInfo* in, FsSaveDataAttribute* a) {
    memset(a, 0, sizeof *a);
    a->application_id = in->application_id;
    a->uid = in->uid;
    a->system_save_data_id = in->system_save_data_id;
    a->save_data_type = in->save_data_type;
    a->save_data_rank = in->save_data_rank;
    a->save_data_index = in->save_data_index;
    return true;
}

static const char* type_name(u8 t) {
    switch (t) {
        case FsSaveDataType_System:     return "system";
        case FsSaveDataType_Account:    return "account";
        case FsSaveDataType_Bcat:       return "bcat";
        case FsSaveDataType_Device:     return "device";
        case FsSaveDataType_Temporary:  return "temporary";
        case FsSaveDataType_Cache:      return "cache";
        case FsSaveDataType_SystemBcat: return "system_bcat";
        default:                        return "unknown";
    }
}

void saves_list(SB* out) {
    static FsSaveDataInfo infos[256];
    int n = read_all_infos(infos, 256);
    if (n < 0) { err_json(out, "save data reader unavailable"); return; }

    sb_puts(out, "{\"ok\":true,\"count\":");
    sb_printf(out, "%d,\"saves\":[", n);
    bool first = true;
    for (int i = 0; i < n; i++) {
        const FsSaveDataInfo* s = &infos[i];
        if (!first) sb_putc(out, ',');
        first = false;
        char uid[40];
        uid_hex(uid, sizeof uid, &s->uid);
        sb_puts(out, "{\"save_id\":");
        sb_printf(out, "\"%llu\"", (unsigned long long)s->save_data_id);
        sb_puts(out, ",\"program_id\":");
        sb_printf(out, "\"%016llx\"", (unsigned long long)s->application_id);
        sb_puts(out, ",\"system_save_id\":");
        sb_printf(out, "%llu", (unsigned long long)s->system_save_data_id);
        sb_printf(out, ",\"type\":\"%s\",\"space\":%u,\"rank\":%u,\"size\":%llu,\"uid\":\"%s\"}",
                  type_name(s->save_data_type), s->save_data_space_id,
                  s->save_data_rank, (unsigned long long)s->size, uid);
    }
    sb_puts(out, "]}");
}

bool saves_mount(unsigned long long program_id, unsigned long long save_id,
                 char* dev_out, size_t dev_sz, SB* out) {
    static FsSaveDataInfo infos[256];
    int n = read_all_infos(infos, 256);
    if (n < 0) { err_json(out, "save data reader unavailable"); return false; }

    const FsSaveDataInfo* match = NULL;
    for (int i = 0; i < n; i++) {
        if (save_id && infos[i].save_data_id == save_id) { match = &infos[i]; break; }
        if (!save_id && program_id && infos[i].application_id == program_id) {
            match = &infos[i]; break;
        }
    }
    if (!match) { err_json(out, "save data not found"); return false; }

    int slot = -1;
    for (int i = 0; i < SAVE_SLOTS; i++)
        if (!g_slot_used[i]) { slot = i; break; }
    if (slot < 0) { err_json(out, "no free save slots (max 8, unmount one)"); return false; }

    FsSaveDataAttribute attr;
    info_to_attr(match, &attr);

    FsFileSystem fs;
    Result rc;
    if (match->save_data_type == FsSaveDataType_System ||
        match->save_data_type == FsSaveDataType_SystemBcat) {
        rc = fsOpenSaveDataFileSystemBySystemSaveDataId(&fs, match->save_data_space_id, &attr);
    } else {
        rc = fsOpenSaveDataFileSystem(&fs, match->save_data_space_id, &attr);
        if (R_FAILED(rc))
            rc = fsOpenReadOnlySaveDataFileSystem(&fs, match->save_data_space_id, &attr);
    }
    if (R_FAILED(rc)) {
        err_json(out, "fsOpenSaveDataFileSystem failed");
        return false;
    }

    snprintf(g_slot_name[slot], sizeof g_slot_name[slot], "save%d", slot);
    int m = fsdevMountDevice(g_slot_name[slot], fs);
    if (m < 0) {
        fsFsClose(&fs);
        err_json(out, "fsdevMountDevice failed");
        return false;
    }
    g_slot_used[slot] = true;

    snprintf(dev_out, dev_sz, "%s", g_slot_name[slot]);

    sb_puts(out, "{\"ok\":true,\"device\":");
    sb_json_str(out, dev_out);
    sb_puts(out, ",\"save_id\":");
    sb_printf(out, "\"%llu\"", (unsigned long long)match->save_data_id);
    sb_puts(out, ",\"program_id\":");
    sb_printf(out, "\"%016llx\"", (unsigned long long)match->application_id);
    sb_printf(out, ",\"type\":\"%s\",\"size\":%llu}",
              type_name(match->save_data_type), (unsigned long long)match->size);
    return true;
}

bool saves_unmount(const char* dev, SB* out) {
    for (int i = 0; i < SAVE_SLOTS; i++) {
        if (g_slot_used[i] && !strcmp(dev, g_slot_name[i])) {
            fsdevUnmountDevice(g_slot_name[i]);
            g_slot_used[i] = false;
            g_slot_name[i][0] = '\0';
            sb_puts(out, "{\"ok\":true,\"device\":");
            sb_json_str(out, dev);
            sb_puts(out, "}");
            return true;
        }
    }
    err_json(out, "not a mounted save device");
    return false;
}
