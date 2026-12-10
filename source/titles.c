#include "titles.h"

#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void err_json(SB* out, const char* msg) {
    sb_puts(out, "{\"ok\":false,\"error\":");
    sb_json_str(out, msg);
    sb_puts(out, "}");
}

static NsApplicationControlData* g_acd;

static void sanitize_utf8(const char* in, char* out, size_t out_sz) {
    size_t o = 0;
    const unsigned char* p = (const unsigned char*)in;
    if (out_sz == 0) return;
    while (*p && o + 1 < out_sz) {
        unsigned c = *p;
        if (c < 0x80) {
            out[o++] = (c < 0x20) ? ' ' : (char)c;
            p++;
            continue;
        }
        int len;
        if ((c & 0xE0) == 0xC0) len = 2;
        else if ((c & 0xF0) == 0xE0) len = 3;
        else if ((c & 0xF8) == 0xF0) len = 4;
        else { out[o++] = '?'; p++; continue; }

        bool ok = true;
        for (int i = 1; i < len; i++) {
            if ((p[i] & 0xC0) != 0x80) { ok = false; break; }
        }
        if (!ok) { out[o++] = '?'; p++; continue; }
        if (o + (size_t)len + 1 >= out_sz) break;
        for (int i = 0; i < len; i++) out[o++] = (char)p[i];
        p += len;
    }
    out[o] = '\0';
}

/* Finds the first non-empty language name, if the system language is empty. */
static const char* pick_name(NacpStruct* n) {
    NacpLanguageEntry* le = NULL;
    if (R_SUCCEEDED(nacpGetLanguageEntry(n, &le)) && le && le->name[0])
        return le->name;
    for (int i = 0; i < 16; i++) {
        if (n->lang_data.lang[i].name[0]) return n->lang_data.lang[i].name;
    }
    return "";
}

void titles_init(void) {
    if (!g_acd) g_acd = (NsApplicationControlData*)malloc(sizeof(NsApplicationControlData));
}

void titles_exit(void) {
    free(g_acd);
    g_acd = NULL;
}

void titles_list(SB* out) {
    titles_init();
    if (!g_acd) { err_json(out, "out of memory"); return; }

    static NsApplicationRecord recs[64];
    sb_puts(out, "{\"ok\":true,\"titles\":[");
    bool first = true;
    int count = 0;
    s32 offset = 0;

    for (;;) {
        s32 got = 0;
        Result rc = nsListApplicationRecord(recs, 64, offset, &got);
        if (R_FAILED(rc) || got <= 0) break;

        for (s32 i = 0; i < got; i++) {
            u64 id = recs[i].application_id;
            if (id == 0) continue;

            u64 actual = 0;
            rc = nsGetApplicationControlData(NsApplicationControlSource_Storage, id,
                                             g_acd, sizeof(NsApplicationControlData),
                                             &actual);
            char nm[512] = "";
            char ver[64] = "";
            if (R_SUCCEEDED(rc)) {
                sanitize_utf8(pick_name(&g_acd->nacp), nm, sizeof nm);
                sanitize_utf8(g_acd->nacp.display_version, ver, sizeof ver);
            }

            if (!first) sb_putc(out, ',');
            first = false;
            sb_puts(out, "{\"id\":");
            sb_printf(out, "\"%016llx\"", (unsigned long long)id);
            sb_puts(out, ",\"name\":");
            sb_json_str(out, nm);
            sb_puts(out, ",\"version\":");
            sb_json_str(out, ver);
            sb_putc(out, '}');
            count++;
        }

        offset += got;
        if (got < 64) break;
    }

    sb_printf(out, "],\"count\":%d}", count);
}

bool titles_launch(unsigned long long id, SB* out) {
    Result rc = appletRequestLaunchApplication(id, NULL);
    if (R_FAILED(rc)) {
        char msg[64];
        snprintf(msg, sizeof msg, "launch failed (0x%x)", rc);
        err_json(out, msg);
        return false;
    }
    sb_puts(out, "{\"ok\":true,\"id\":");
    sb_printf(out, "\"%016llx\"", id);
    sb_puts(out, ",\"launched\":true}");
    return true;
}
