/**
 * @file
 * xnu_xp port: lwIP configuration (lwipopts.h).
 *
 * Minimal configuration for a freestanding x86_64 kernel:
 * - IPv4 only (no IPv6)
 * - NO_SYS=0 with xnu_xp scheduler-based sys_arch port
 * - BSD socket API (LWIP_SOCKET=1) + netconn API
 * - ICMP for ping
 * - No DNS, no DHCP, no SNMP, no mbedTLS
 * - Modest memory pools for a small embedded system
 */

#ifndef LWIP_HDR_OPTS_H
#define LWIP_HDR_OPTS_H

/* ---- Operating system integration ---- */
#define NO_SYS                  0
#define LWIP_SOCKET             1
#define LWIP_NETCONN            1
#define LWIP_NETIF_API          1
#define LWIP_COMPAT_MUTEX       1   /* mutexes == binary semaphores */
#define LWIP_TCPIP_CORE_LOCKING 0

/* ---- Memory ---- */
#define MEM_ALIGNMENT           4
#define MEM_SIZE                (64 * 1024)
#define MEM_LIBC_MALLOC         0

/* Memory pools (MEMP_*). Keep small for a minimal footprint. */
#define MEMP_NUM_PBUF           16
#define MEMP_NUM_RAW_PCB        4
#define MEMP_NUM_UDP_PCB        4
#define MEMP_NUM_TCP_PCB        8
#define MEMP_NUM_TCP_SEG        16
#define MEMP_NUM_REASSDATA      4
#define MEMP_NUM_ARP_QUEUE      4
#define MEMP_NUM_SYS_TIMEOUT    16

/* ---- IPv4 ---- */
#define LWIP_IPV4               1
#define LWIP_IPV6               0
#define LWIP_ICMP               1
#define LWIP_MULTICAST_PING     0
#define LWIP_BROADCAST_PING     1
#define LWIP_IP_FRAG            0
#define IP_FRAG                 0
#define LWIP_IP_REASSEMBLY      0
#define IP_REASSEMBLY           0
#define LWIP_ARP                1
#define LWIP_ARP_TABLE_SIZE     4
#define LWIP_ARP_QUEUEING       0

/* ---- TCP ---- */
#define LWIP_TCP                1
#define TCP_WND                 (4 * TCP_MSS)
#define TCP_MSS                 536
#define TCP_SND_BUF             (4 * TCP_MSS)
#define TCP_SND_QUEUELEN        8
#define TCP_LISTEN_BACKLOG      4
#define TCP_OOSEQ_MAXPBUFS      4
#define TCP_WND_UPDATE_THRESHOLD  (TCP_WND / 2)

/* ---- UDP ---- */
#define LWIP_UDP                1
#define UDP_TTL                 100

/* ---- Socket API ---- */
#define LWIP_SO_RCVBUF          1
#define LWIP_SO_RCVTIMEO        1
#define LWIP_SO_SNDTIMEO        1
#define LWIP_SO_LINGER          0
#define LWIP_SOCKET_SELECT      0
#define LWIP_SOCKET_OFFSET      0
#define LWIP_NUM_NETIF_CLIENT_DATA  0
#define LWIP_SO_SNDRCVTIMEO_OPTIONS 0

/* ---- Debug / diagnostics (no stdout in freestanding kernel) ---- */
#define LWIP_DEBUG              0
#define LWIP_STATS              0
#define LWIP_STATS_DISPLAY      0

/* Platform hooks are defined in arch/cc.h:
 *   LWIP_PLATFORM_DIAG, LWIP_PLATFORM_ASSERT, LWIP_RAND,
 *   BYTE_ORDER, PACK_STRUCT_*, LWIP_NO_STD{DEF,INT,INTTYPES,LIMITS}_H
 */

/* ---- Features not needed in v1 ---- */
#define LWIP_DNS                0
#define LWIP_DHCP               0
#define LWIP_AUTOIP             0
#define LWIP_NETIF_HOSTNAME     0
#define LWIP_NETIF_STATUS_CALLBACK 0
#define LWIP_NETIF_LINK_CALLBACK    0
#define LWIP_IGMP               0
#define LWIP_IPV6_AUTOCONFIG    0
#define LWIP_NETIF_TX_SINGLE_PBUF 0
#define LWIP_CHECKSUM_ON_COPY   0
#define LWIP_TCP_KEEPALIVE      0
#define LWIP_TCP_TIMESTAMPS     0
#define LWIP_WND_SCALE          0
#define LWIP_TCPIP_CORE_LOCKING_INPUT 0

#endif /* LWIP_HDR_OPTS_H */
