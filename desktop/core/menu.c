// Menu component: global menu bar with system commands and search (stub)

#include <kernel/types.h>

#define MAX_MENU_ENTRIES 32

struct menu_entry {
    char label[64];
    int handler;
    int separator;
};

static struct menu_entry menu_items[MAX_MENU_ENTRIES];
static int menu_count = 0;

int menu_add(const char *label, int handler) {
    if (menu_count >= MAX_MENU_ENTRIES) return -1;
    
    /* Copy label safely */
    for (int i = 0; label[i] && i < (int)sizeof(menu_items[menu_count].label) - 1; i++) {
        menu_items[menu_count].label[i] = label[i];
    }
    menu_items[menu_count].label[sizeof(menu_items[menu_count].label) - 1] = '\0';
    menu_items[menu_count].handler = handler;
    menu_items[menu_count].separator = 0;
    menu_count++;
    
    return 0;
}

int menu_draw(void) {
    /* Stub: just return */
    return 0;
}

