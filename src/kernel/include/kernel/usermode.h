#pragma once
#include <kernel/types.h>

void enter_usermode(uint64_t entry_rip, uint64_t user_rsp,
                    uint64_t user_rax) __attribute__((noreturn));
void user_task_trampoline(void);
