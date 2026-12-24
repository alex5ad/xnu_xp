// Lightweight IPC mechanism for desktop components (stub)
// Freestanding: manual string ops, no standard library

#include <kernel/types.h>

/* Minimal string operations (inline, no stdlib) */
static inline int my_strcmp(const char *a, const char *b) {
    int diff = 0;
    while (!diff && *a && *b) {
        diff = (unsigned char)*a - (unsigned char)*b;
        a++; b++;
    }
    if (!diff) diff = (unsigned char)*a - (unsigned char)*b;
    return diff;
}

static inline void my_strncpy(char *dest, const char *src, size_t n) {
    size_t i = 0;
    for (; i < n && src[i] != '\0'; i++) {
        dest[i] = src[i];
    }
    for (; i < n; i++) dest[i] = '\0';
}

/* IPC topics */
#define MAX_IPC_TOPICS 16

struct ipc_topic {
    char name[32];
    int subscriber_count;
};

static struct ipc_topic ipc_topics[MAX_IPC_TOPICS];
static int ipc_topic_count = 0;

int ipc_publish(const char *topic, const char *msg) {
    /* Find or create topic */
    int ti = -1;
    for (int i = 0; i < ipc_topic_count; i++) {
        if (my_strcmp(ipc_topics[i].name, topic) == 0) {
            ti = i;
            break;
        }
    }
    if (ti < 0 && ipc_topic_count < MAX_IPC_TOPICS) {
        ti = ipc_topic_count++;
        my_strncpy(ipc_topics[ti].name, topic, sizeof(ipc_topics[ti].name) - 1);
        ipc_topics[ti].subscriber_count = 0;
    }
    if (ti < 0) return -1;
    
    /* Stub: acknowledge */
    (void)topic; (void)msg;
    return 0;
}

int ipc_subscribe(const char *topic) {
    /* Stub: acknowledge */
    (void)topic;
    return 0;
}

