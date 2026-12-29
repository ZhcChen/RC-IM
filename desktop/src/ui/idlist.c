#include "ui/idlist.h"

#include <stdlib.h>
#include <string.h>

#include "chatly_core.h"
#include "test_alloc.h"

void idl_clear(char **a, int *n) {
    for (int i = 0; i < *n; i++) free(a[i]);
    *n = 0;
}
bool idl_has(char **a, int n, const char *id) {
    for (int i = 0; i < n; i++)
        if (strcmp(a[i], id) == 0) return true;
    return false;
}
bool idl_toggle(char **a, int *n, int max, const char *id) {
    for (int i = 0; i < *n; i++)
        if (strcmp(a[i], id) == 0) {
            free(a[i]);
            a[i] = a[--*n];
            return true;
        }
    if (*n >= max) return false;
    char *c = chatly_strdup(id);
    if (!c) return false;
    a[(*n)++] = c;
    return true;
}
int idl_load(char **a, int *n, int max, const char *const *src, int cnt) {
    idl_clear(a, n);
    int skipped = 0;
    for (int i = 0; i < cnt; i++) {
        char *c = src && src[i] && *n < max ? chatly_strdup(src[i]) : NULL;
        if (!c) {
            skipped++;
            continue;
        }
        a[(*n)++] = c;
    }
    if (skipped) cc_log(CC_LOG_WARN, "folders", "id list: skipped %d of %d (max %d)", skipped, cnt, max);
    return skipped;
}
