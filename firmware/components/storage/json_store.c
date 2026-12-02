#include "json_store.h"
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define JSON_FILE_LIMIT (32u * 1024)

cJSON *gw_json_load(const char *path)
{
    FILE *f = path ? fopen(path, "rb") : NULL;
    if (!f)
        return NULL;
    if (fseek(f, 0, SEEK_END) || ftell(f) <= 0 || ftell(f) > (long)JSON_FILE_LIMIT) {
        fclose(f);
        return NULL;
    }
    long length = ftell(f);
    rewind(f);
    char *raw = malloc((size_t)length + 1);
    cJSON *root = NULL;
    if (raw && fread(raw, 1, (size_t)length, f) == (size_t)length) {
        raw[length] = 0;
        root = cJSON_ParseWithOpts(raw, NULL, true);
    }
    free(raw);
    fclose(f);
    return root;
}

bool gw_json_save(const char *path, const cJSON *root)
{
    if (!path || !root)
        return false;
    char temp[96];
    if (snprintf(temp, sizeof(temp), "%s.tmp", path) >= (int)sizeof(temp))
        return false;
    char *raw = cJSON_PrintUnformatted(root);
    if (!raw)
        return false;
    size_t length = strlen(raw);
    bool ok = length > 0 && length <= JSON_FILE_LIMIT;
    FILE *f = ok ? fopen(temp, "wb") : NULL;
    if (f) {
        ok = fwrite(raw, 1, length, f) == length && !fflush(f) && !fsync(fileno(f));
        if (fclose(f))
            ok = false;
        if (ok)
            ok = rename(temp, path) == 0;
        if (!ok)
            unlink(temp);
    } else
        ok = false;
    free(raw);
    return ok;
}
