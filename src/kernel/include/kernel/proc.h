#pragma once
#include <kernel/types.h>
#include <kernel/fs.h>
#include <kernel/ipc.h>

#define MAX_TASKS 64
#define KSTACK_SIZE 16384

/* Linux x86_64 signal numbers used by the M2 ABI subset. */
#define SIGABRT  6
#define SIGFPE   8
#define SIGILL   4
#define SIGKILL  9
#define SIGPIPE  13
#define SIGUSR1 10
#define SIGSEGV 11
#define SIGUSR2 12
#define SIGTERM 15
#define SIGCHLD 17
#define SIGCONT 18
#define SIGSTOP 19

#define SIG_DFL 0ULL
#define SIG_IGN 1ULL

#define SA_RESTORER 0x04000000ULL
#define SA_NODEFER  0x40000000ULL

#define sigbit(sig) (1ULL << ((sig) - 1))

enum task_state {
    TASK_UNUSED = 0,
    TASK_RUNNABLE = 1,
    TASK_RUNNING = 2,
    TASK_BLOCKED = 3,
    TASK_ZOMBIE = 4
};

/* Register order must match the push order in syscall_entry.S. */
struct user_context {
    uint64_t rax;
    uint64_t rbx;
    uint64_t rdx;
    uint64_t rsi;
    uint64_t rdi;
    uint64_t rbp;
    uint64_t r8;
    uint64_t r9;
    uint64_t r10;
    uint64_t r12;
    uint64_t r13;
    uint64_t r14;
    uint64_t r15;
    uint64_t rip;
    uint64_t rflags;
    uint64_t user_rsp;
};

/* Kernel-side mirror of Linux struct sigaction (handler/flags/restorer/mask). */
struct kernel_sigaction {
    uint64_t handler;
    uint64_t flags;
    uint64_t restorer;
    uint64_t mask;
};

struct signal_state {
    struct kernel_sigaction action[65];
    uint64_t blocked;
    uint64_t pending;
};

/* Minimal anonymous user mapping bookkeeping (file mappings are M3). */
enum vma_kind {
    VMA_ANON = 0,
    VMA_STACK = 1,
    VMA_IMAGE = 2,
    VMA_SHARED = 3   /* MAP_SHARED file mapping; frames owned by the inode */
};

struct user_vma {
    vaddr_t base;
    uint64_t len;
    uint64_t flags;
    enum vma_kind kind;
    struct user_vma *next;
};

struct task {
    int id;
    enum task_state state;
    uint64_t *kernel_stack_base;
    uint64_t kernel_stack_top;
    uint64_t rsp;
    uint64_t cr3;              /* user PML4 physical; 0 means kernel PML4 */
    int is_macho;              /* 1 if this task's image came from a Mach-O file
                                 (Darwin syscall personality applies) */
    uint64_t user_rip;
    uint64_t user_rsp;
    uint64_t user_rax;
    uint64_t fs_base;     /* IA32_FS_BASE; saved/restored on context switch */
    uint64_t irq_flags;
    uint64_t wake_tick;
    uint64_t slice_start; /* tick when this task was scheduled in */
    int on_cpu;

    /* Process lifecycle (Linux pid/tid are the same in this subset). */
    struct task *parent;
    struct task *children[MAX_TASKS];
    int exit_code;
    int wait_pid;              /* pid requested by wait4, 0 = any */

    /* User address space. */
    uint64_t brk_start;
    uint64_t brk;
    uint64_t brk_limit;
    uint64_t user_stack_top;
    struct user_vma *vmas;

    struct signal_state sig;

    /* M3 per-task file state (see kernel/fs.h). */
    struct file **fdtab;       /* MAX_FD slots; shared by CLONE_FILES threads */
    uint32_t *fdtab_refs;      /* shared refcount; NULL => sole owner */
    char cwd[VFS_PATH_MAX];

    /* Hybrid IPC state (see kernel/ipc.h): capability handles and live
     * page-grant mappings.  Handles are inherited by fork/thread-clone and
     * released by ipc_task_exit(); mapping records are dropped on exec. */
    struct ipc_handle ipc_handles[IPC_MAX_HANDLES];
    struct ipc_map_record *ipc_maps;

    /* Thread/clone compat. */
    uint32_t *mm_refs;         /* shared refcount for CLONE_VM; NULL => sole owner */
    uint64_t clear_child_tid;  /* CLONE_CHILD_CLEARTID user addr */

    char name[32];
    char exe_path[128];
};

void sched_init(void);
void sched_init_ap(uint64_t stack_top);
struct task *task_create_kernel(const char *name, void (*entry)(void *), void *arg);
struct task *task_create_user(const char *name, uint64_t entry, uint64_t user_stack,
                              uint64_t cr3);
void sched_add(struct task *t);
void sched_start(void);
void sched_yield(void);
void sched_on_timer_tick(void); /* IRQ-safe: wake sleepers only */
extern volatile int g_need_resched; /* set by timer tick; honoured at syscall return */
void sched_tick(void);
struct task *sched_current(void);
void sched_sleep_ticks(uint64_t ticks);
void sched_exit_current(void);
void sched_exit_current_with_code(int code);
void sched_block_current(int wait_pid);
void sched_wake_task(struct task *t);

/* Process helpers used by the Linux syscall layer. */
struct task *task_by_pid(int pid);
int task_clone_user(struct user_context *f, struct task **child_out);
int task_clone_thread(struct user_context *f, uint64_t flags, uint64_t child_stack,
                      uint64_t ptid, uint64_t ctid, uint64_t tls);
void task_reap(struct task *t);
int task_add_vma(struct task *t, vaddr_t base, uint64_t len, uint64_t flags,
                 enum vma_kind kind);
void task_free_vmas(struct task *t);
