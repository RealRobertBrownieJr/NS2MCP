#include "fops.h"
#include "progress.h"

#include <switch.h>

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <dirent.h>
#include <errno.h>
#include <unistd.h>
#include <sys/stat.h>

#define MAX_CHUNK (4u * 1024u * 1024u)

extern Config g_config;

static void err_json(SB* out, const char* msg) {
    sb_puts(out, "{\"ok\":false,\"error\":");
    sb_json_str(out, msg);
    sb_puts(out, "}");
}

static bool sys_locked(const char* canon) {
    return path_is_sys(canon) && !g_config.allow_sys_write;
}

static void ensure_parents(const char* canon) {
    char tmp[600];
    snprintf(tmp, sizeof tmp, "%s", canon);
    char* base = strchr(tmp, ':');
    base = base ? base + 1 : tmp;
    for (char* p = base + 1; *p; p++) {
        if (*p == '/') {
            *p = '\0';
            mkdir(tmp, 0777);
            *p = '/';
        }
    }
}

void fops_list(const char* canon, SB* out) {
    char dev[700];
    dev_path(canon, dev, sizeof dev);

    DIR* d = opendir(dev);
    if (!d) {
        err_json(out, "cannot open directory");
        return;
    }

    sb_puts(out, "{\"ok\":true,\"path\":");
    sb_json_str(out, canon);
    sb_puts(out, ",\"entries\":[");

    bool first = true;
    struct dirent* e;
    while ((e = readdir(d))) {
        if (!strcmp(e->d_name, ".") || !strcmp(e->d_name, "..")) continue;
        if (!first) sb_putc(out, ',');
        first = false;

        char child[600];
        path_join(canon, e->d_name, child, sizeof child);
        char cdev[620];
        dev_path(child, cdev, sizeof cdev);

        struct stat st;
        bool isdir = false;
        long long sz = 0;
        if (stat(cdev, &st) == 0) {
            isdir = S_ISDIR(st.st_mode) ? true : false;
            sz = (long long)st.st_size;
        }

        sb_puts(out, "{\"name\":");
        sb_json_str(out, e->d_name);
        sb_printf(out, ",\"type\":\"%s\",\"size\":%lld}", isdir ? "dir" : "file", sz);
    }
    closedir(d);
    sb_puts(out, "]}");
}

void fops_stat(const char* canon, SB* out) {
    char dev[700];
    dev_path(canon, dev, sizeof dev);
    struct stat st;
    if (stat(dev, &st) != 0) {
        sb_puts(out, "{\"ok\":true,\"exists\":false,\"path\":");
        sb_json_str(out, canon);
        sb_puts(out, "}");
        return;
    }
    bool isdir = S_ISDIR(st.st_mode) ? true : false;
    sb_puts(out, "{\"ok\":true,\"exists\":true,\"path\":");
    sb_json_str(out, canon);
    sb_printf(out, ",\"type\":\"%s\",\"size\":%lld}", isdir ? "dir" : "file",
              (long long)st.st_size);
}

void fops_read(const char* canon, long long offset, size_t len, SB* out) {
    char dev[700];
    dev_path(canon, dev, sizeof dev);

    FILE* f = fopen(dev, "rb");
    if (!f) {
        err_json(out, "cannot open file");
        return;
    }
    if (fseek(f, 0, SEEK_END) != 0) {
        fclose(f);
        err_json(out, "seek failed");
        return;
    }
    long long size = ftell(f);
    if (size < 0) size = 0;
    if (offset < 0) offset = 0;
    if (offset > size) offset = size;
    if (len == 0) len = 65536;
    if (len > MAX_CHUNK) len = MAX_CHUNK;
    if (offset + (long long)len > size) len = (size_t)(size - offset);

    unsigned char* buf = (unsigned char*)malloc(len ? len : 1);
    if (!buf) {
        fclose(f);
        err_json(out, "out of memory");
        return;
    }
    fseek(f, (long)offset, SEEK_SET);
    progress_begin(false, canon, (uint64_t)len);
    size_t rd = 0;
    while (rd < len) {
        const size_t step = len - rd > 262144 ? 262144 : len - rd;
        const size_t r = fread(buf + rd, 1, step, f);
        if (!r) break;
        rd += r;
        progress_add(r);
    }
    progress_end(rd == len);
    fclose(f);

    char* b64 = (char*)malloc(b64_encoded_size(rd));
    if (!b64) {
        free(buf);
        err_json(out, "out of memory");
        return;
    }
    b64_encode(buf, rd, b64);

    sb_puts(out, "{\"ok\":true,\"path\":");
    sb_json_str(out, canon);
    sb_printf(out, ",\"offset\":%lld,\"size\":%zu,\"eof\":%s,\"base64\":",
              offset, rd, (offset + (long long)rd >= size) ? "true" : "false");
    sb_json_str(out, b64);
    sb_putc(out, '}');

    free(b64);
    free(buf);
}

void fops_write(const char* canon, const char* b64, bool append, long long offset,
                SB* out) {
    if (sys_locked(canon)) { err_json(out, "system partition read-only (allow_sys_write=0)"); return; }
    size_t b64len = strlen(b64);
    size_t cap = (b64len / 4 + 1) * 3 + 4;
    unsigned char* data = (unsigned char*)malloc(cap);
    if (!data) {
        err_json(out, "out of memory");
        return;
    }
    long n = b64_decode(b64, data, cap);
    if (n < 0) {
        free(data);
        err_json(out, "invalid base64");
        return;
    }

    ensure_parents(canon);
    char dev[700];
    dev_path(canon, dev, sizeof dev);

    const char* mode = append ? "ab" : "wb";
    FILE* f = fopen(dev, mode);
    if (!f) {
        /* one retry for append failing on a missing file */
        f = fopen(dev, "wb");
    }
    if (!f) {
        free(data);
        err_json(out, "cannot open file for write");
        return;
    }
    if (!append && offset >= 0) {
        fseek(f, (long)offset, SEEK_SET);
    }
    progress_begin(true, canon, (uint64_t)n + (append && offset > 0 ? (uint64_t)offset : 0));
    size_t wr = 0;
    while (wr < (size_t)n) {
        const size_t step = (size_t)n - wr > 262144 ? 262144 : (size_t)n - wr;
        const size_t w = fwrite(data + wr, 1, step, f);
        if (!w) break;
        wr += w;
        progress_add(w);
    }
    progress_end(wr == (size_t)n);
    fflush(f);
    fclose(f);
    free(data);

    if ((long)wr != n) {
        err_json(out, "short write");
        return;
    }
    sb_puts(out, "{\"ok\":true,\"path\":");
    sb_json_str(out, canon);
    sb_printf(out, ",\"written\":%ld}", n);
}

void fops_mkdir(const char* canon, SB* out) {
    if (sys_locked(canon)) { err_json(out, "system partition read-only (allow_sys_write=0)"); return; }
    ensure_parents(canon);
    char dev[700];
    dev_path(canon, dev, sizeof dev);
    int rc = mkdir(dev, 0777);
    if (rc != 0 && errno != EEXIST) {
        err_json(out, "mkdir failed");
        return;
    }
    sb_puts(out, "{\"ok\":true,\"path\":");
    sb_json_str(out, canon);
    sb_puts(out, "}");
}

void fops_remove(const char* canon, bool recursive, SB* out) {
    if (sys_locked(canon)) { err_json(out, "system partition read-only (allow_sys_write=0)"); return; }
    char dev[700];
    dev_path(canon, dev, sizeof dev);
    struct stat st;
    if (stat(dev, &st) != 0) {
        err_json(out, "not found");
        return;
    }
    if (S_ISDIR(st.st_mode)) {
        if (recursive) {
            Result rc = fsdevDeleteDirectoryRecursively(dev);
            if (R_FAILED(rc)) { err_json(out, "rmdir failed"); return; }
        } else {
            int rc = rmdir(dev);
            if (rc != 0) { err_json(out, "rmdir failed (not empty?)"); return; }
        }
    } else {
        if (remove(dev) != 0) { err_json(out, "remove failed"); return; }
    }
    sb_puts(out, "{\"ok\":true,\"path\":");
    sb_json_str(out, canon);
    sb_puts(out, "}");
}

void fops_move(const char* from, const char* to, SB* out) {
    if (sys_locked(from) || sys_locked(to)) { err_json(out, "system partition read-only (allow_sys_write=0)"); return; }
    ensure_parents(to);
    char dfrom[700], dto[700];
    dev_path(from, dfrom, sizeof dfrom);
    dev_path(to, dto, sizeof dto);
    if (rename(dfrom, dto) != 0) {
        err_json(out, "rename failed");
        return;
    }
    sb_puts(out, "{\"ok\":true,\"from\":");
    sb_json_str(out, from);
    sb_puts(out, ",\"to\":");
    sb_json_str(out, to);
    sb_puts(out, "}");
}
