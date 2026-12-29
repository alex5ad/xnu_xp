/**
 * @file
 * xnu_xp port: compiler/platform abstraction for lwIP.
 *
 * xnu_xp is a freestanding x86_64 kernel with no standard C library.
 * All lwIP platform hooks are wired to xnu_xp primitives (serial output,
 * panic, scheduler).  This file must be on the compiler include path so
 * that lwip/arch.h can find it via #include "arch/cc.h".
 */

#ifndef XNU_XP_LWIP_CC_H
#define XNU_XP_LWIP_CC_H

#include <kernel/types.h>
#include <kernel/serial.h>
#include <kernel/panic.h>

/* xnu_xp provides size_t, uint8_t/16_t/32_t via kernel/types.h which
 * includes <stdint.h> and <stddef.h>.  Let lwIP use stdint.h for its
 * generic types (u8_t, u16_t, u32_t...). */
#define LWIP_NO_STDDEF_H      1
#define LWIP_NO_STDINT_H      0
#define LWIP_NO_INTTYPES_H    1
#define LWIP_NO_LIMITS_H      0
#define LWIP_NO_CTYPE_H       1
#define LWIP_NO_UNISTD_H      1
#define LWIP_NO_STDARG_H      1

/* x86_64 is little-endian. */
#define BYTE_ORDER            LITTLE_ENDIAN

/* ---- Platform diagnostics / assertions (no printf/abort) ---- */

#define LWIP_PLATFORM_DIAG(x) do { serial_write((const char *)(x)); } while (0)

#define LWIP_PLATFORM_ASSERT(x) do {                                            \
    if (!(x)) {                                                                 \
        serial_write("lwIP assertion failed: " #x "\n");                      \
        panic("lwIP assertion", 0);                                             \
    }                                                                           \
} while (0)

/* ---- Random number generator ---- */
#define LWIP_RAND() ((u32_t)xnu_lwip_rand())
uint32_t xnu_lwip_rand(void);

/* ---- Packed structures: use include files (bpstruct/epstruct) ---- */
#define PACK_STRUCT_USE_INCLUDES      1
#define PACK_STRUCT_BEGIN
#define PACK_STRUCT_END
#define PACK_STRUCT_FIELD(x)          x
#define PACK_STRUCT_FLD_8(x)          x
#define PACK_STRUCT_FLD_16(x)         x

/* lwIP uses these for aligned memory declarations; xnu_xp kmalloc is
 * 8-byte aligned which is sufficient. */
#define LWIP_DECLARE_MEMORY_ALIGNED(variable_name, size) \
    u8_t variable_name[size] __attribute__((aligned(4)))

/* lwIP expects these format macros if inttypes.h is disabled; we don't
 * use formatted lwIP diagnostics in the freestanding port, so define
 * stubs to avoid undefined-macro warnings. */
#ifndef X8_F
#define X8_F  "02x"
#endif
#ifndef U16_F
#define U16_F "u"
#endif
#ifndef S16_F
#define S16_F "d"
#endif
#ifndef X16_F
#define X16_F "x"
#endif
#ifndef U32_F
#define U32_F "u"
#endif
#ifndef S32_F
#define S32_F "d"
#endif
#ifndef X32_F
#define X32_F "x"
#endif
#ifndef SZT_F
#define SZT_F "u"
#endif

/* ---- POSIX errno variable (lwIP set_errno() writes to it) ---- */
extern int xnu_errno_val;
#define errno xnu_errno_val
#define EPERM     1
#define ENOENT    2
#define ESRCH     3
#define EINTR     4
#define EIO       5
#define ENXIO     6
#define E2BIG     7
#define ENOEXEC   8
#define EBADF     9
#define ECHILD   10
#define EAGAIN   11
#define EWOULDBLOCK EAGAIN
#define ENOMEM   12
#define EACCES   13
#define EFAULT   14
#define ENOTBLK  15
#define EBUSY    16
#define EEXIST   17
#define EXDEV    18
#define ENODEV   19
#define ENOTDIR  20
#define EISDIR   21
#define EINVAL   22
#define ENFILE   23
#define EMFILE   24
#define ENOTTY   25
#define ENXIO2   26
#define ERANGE   34
#define ENOSYS   38
#define ENOTEMPTY 39
#define ELOOP    40
#define ENOMSG   42
#define EIDRM    43
#define ENOLINK  67
#define ENODATA  61
#define ETIME    62
#define ENOSR    63
#define ENONET   64
#define ENOPKG   65
#define EREMOTE  66
#define ENOSTR   60
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define EHOSTDOWN 112
#define EHOSTUNREACH 113
#define EALREADY 114
#define EINPROGRESS 115
#define ESTALE   116
#define EUCLEAN  117
#define ENOTNAM  118
#define ENAVAIL  119
#define EISNAM   120
#define EREMOTEIO 121
#define EDQUOT   122
#define ENOMEDIUM 123
#define EMEDIUMTYPE 124
#define ECANCELED 125
#define ENOKEY   126
#define EKEYEXPIRED 127
#define EKEYREVOKED 128
#define EKEYREJECTED 129
#define EOWNERDEAD 130
#define ENOTRECOVERABLE 131
#define EOPNOTSUPP 95
#define ENOSPC   28
#define ESPIPE   29
#define EROFS    30
#define EMLINK   31
#define EPIPE    32
#define EDOM     33
#define ENOLCK   37
#define ENOTSUP  EOPNOTSUPP
#define EAFNOSUPPORT 97
#define EADDRINUSE 98
#define ENOTSOCK 99
#define ENOTCONN 107
#define ESHUTDOWN 108
#define ETOOMANYREFS 109
#define ECONNRESET 104
#define ECONNABORTED 103
#define ENOBUFS 105
#define EISCONN 106
#define ETIMEDOUT 110
#define EMSGSIZE 90
#define ENOPROTOOPT 92

#endif /* XNU_XP_LWIP_CC_H */
