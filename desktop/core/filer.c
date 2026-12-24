// Filer component: file manager for .app/.AppDir bundles (stub)
// Freestanding: uses kernel types only

#include <kernel/types.h>

#define MAX_OPEN_FILES 64

struct open_file {
    char path[128];
    int refcount;
};

static struct open_file open_files[MAX_OPEN_FILES];
static int open_file_count = 0;

int filer_init(void) {
    open_file_count = 0;
    return 0;
}

int filer_resolve_path(const char *rel_path, char *abs_path, size_t max_len) {
    /* Stub: just copy the relative path */
    size_t len = 0;
    while (rel_path[len] && len < max_len - 1) {
        abs_path[len] = rel_path[len];
        len++;
    }
    abs_path[len] = '\0';
    return 0;
}

int filer_find_app(const char *app_name) {
    /* TODO: Search for .app bundle or .AppDir in the system */
    (void)app_name;
    return -1; /* not implemented yet */
}

