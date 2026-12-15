/*
 * state.c - The state of the bridge library, kept in a file across a
 * restart. The file is replaced by a rename, so that a crash during the
 * write never leaves a half-written state.
 */
#include "state.h"

#include <stdio.h>

static uint8_t Buffer[BRIDGE_SAVE_MAX];

bool state_load(struct bridge *b, const char *path, uint64_t now_ms)
{
    FILE *file = fopen(path, "rb");
    size_t len;

    if (!file) {
        return false;
    }
    len = fread(Buffer, 1, sizeof(Buffer), file);
    fclose(file);
    return bridge_load(b, Buffer, len, now_ms);
}

bool state_save(const struct bridge *b, const char *path)
{
    char temporary[512];
    FILE *file;
    size_t len = bridge_save(b, Buffer, sizeof(Buffer));
    bool ok;

    if (len == 0) {
        return false;
    }
    snprintf(temporary, sizeof(temporary), "%s.tmp", path);
    file = fopen(temporary, "wb");
    if (!file) {
        return false;
    }
    ok = (fwrite(Buffer, 1, len, file) == len);
    ok = (fclose(file) == 0) && ok;
    if (ok) {
        ok = (rename(temporary, path) == 0);
    }
    if (!ok) {
        remove(temporary);
    }
    return ok;
}
