# Hybrid kernel transition plan

## Status

xnu_xp is currently a **monolithic kernel with modular internal boundaries**,
not a hybrid kernel.  One freestanding kernel image contains the scheduler,
memory manager, VFS, filesystems, network stack (lwIP), framebuffer/KMS
path, ELF/Mach-O loaders, and the Linux/Darwin syscall personalities.

Phase 2 (this increment) starts the hybrid transition by adding the smallest
substrate that later user-space servers need:

- per-task capability handle tables;
- bounded message endpoints with blocking/non-blocking send and receive;
- page grants backed by externally owned physical frames;
- fork/thread-clone inheritance and exit/exec cleanup for both.

No existing subsystem has been moved to user space yet.  The kernel paths for
VFS, networking, storage, and display remain the production paths until a
replacement server passes the same QEMU tests.

## Implemented phase-2 ABI

Extension syscalls (not Linux numbers):

| Number | Name | Purpose |
|---:|---|---|
| 444 | `SYS_ipc_endpoint_create` | Create a message endpoint; returns a capability handle. |
| 445 | `SYS_ipc_handle_close` | Drop one endpoint or grant handle. |
| 446 | `SYS_ipc_send` | Copy `struct ipc_msg` into an endpoint queue. |
| 447 | `SYS_ipc_recv` | Copy the next `struct ipc_msg` to user space. |
| 448 | `SYS_ipc_grant_create` | Allocate a page grant; returns an owner handle. |
| 449 | `SYS_ipc_grant_map` | Map a grant by owner handle at a chosen VA. |
| 450 | `SYS_ipc_grant_map_token` | Map a grant by bearer token (receiver side). |
| 451 | `SYS_ipc_grant_revoke` | Seal a grant against new mappings. |
| 452 | `SYS_ipc_grant_info` | Read grant token/length/prot/refcounts. |

Core semantics:

- Message payloads are at most 256 bytes.  Bytes beyond `len` are zeroed by
  the kernel before delivery.
- Endpoint queues hold 16 messages.  Blocking send/recv use the same
  condition-loop + `sched_block_current()` pattern as pipes.
- A zero-length message with `sender_pid == 0` means EOF (all SEND rights
  gone and the queue drained).
- Handles encode a slot plus a generation, so a closed-and-reused slot does
  not validate an old numeric handle.
- Fork clones the capability table and increments object references.
  Page-grant mappings cloned by fork become new counted leases on the same
  external frames.
- Thread clones share an mm.  Their grant records are aliases of the same
  mm lease counter, so the grant reference is dropped only when the last
  thread alias goes away.
- Exec drops page-grant mapping leases tied to the old address space but
  keeps capability handles.
- Task exit closes handles, drops grant leases, unmaps still-matching grant
  pages, and wakes peers blocked on the affected endpoints.

Current limits (explicit scaffold limits, not final architecture):

- Each endpoint is a single FIFO mailbox.  Peers that need request/reply
  traffic should use separate endpoints per direction (as `ipc_test` does);
  a shared bidirectional FIFO lets either side dequeue the other's message.
- Endpoint handles created in phase 2 carry both SEND and RECV rights.  A
  later `ipc_handle_dup(handle, rights_mask)` should add attenuation and
  directional shutdown.
- Grant revoke seals against new mappings; it does not yet forcibly unmap
  existing mappings.
- There is no name/service registry and no poll/epoll integration for IPC
  endpoints.
- Grant tokens are bearer capabilities for this prototype.  They are unique
  per live grant, but production service design still needs authenticated
  server identity, audited delegation, and least-privilege grants.
- Waiter handling mirrors the existing pipe model and the current
  effectively single-active-CPU scheduler assumptions.

## Target architecture

```text
+------------------------------- user space -------------------------------+
|  shell/apps     init/service manager     nameserver                       |
|        |               |                     ^ lookup only               |
|        +------- IPC messages + page grants --+                           |
|  netd (lwIP)    fs servers    blockd    display/compositor                |
+--------------------------------------------------------------------------+
                           |  syscalls 444+     |
+------------------------------- kernel ----------------------------------+
|  scheduler | PMM/VMM | IRQ routing | capability tables | endpoint queues |
|  page-grant broker | syscall personalities (Linux/Darwin)               |
|  minimal VFS client stubs during migration                               |
+--------------------------------------------------------------------------+
```

The kernel should converge to owning only mechanisms that cannot safely move:
address spaces, scheduling, interrupt delivery, capability tables, page-frame
ownership, and policy-enforced syscall entry.  Protocol implementations
(networking, filesystems, drivers, compositors) should increasingly live in
restartable user-space servers.

## Migration sequence

### Phase 0 - foundations (complete)

Shared-memory and process fixes that hybrid IPC depends on:

- page-granular `/dev/shm` (`shmfs`) with external PTE ownership;
- `MAP_SHARED` file mappings through `inode_ops->mmap`;
- fork sharing of external frames;
- musl `fork` (57) and fork TLS inheritance.

Acceptance: `shm_test` passes aliasing, fork sharing, fresh child mmap,
persistence, and unlink checks in QEMU.

### Phase 1 - IPC substrate (complete in this increment)

Kernel endpoint queues, capability handles, page grants, lifecycle hooks,
and a cross-process test.

Acceptance: `ipc_test` passes non-blocking EAGAIN, self send/recv, invalid
handle rejection, fork inheritance, token mapping, cross-process grant
writes, revocation, close, and double-close checks in QEMU.

### Phase 2 - service naming and rights attenuation

Add the missing pieces needed by independent servers (rather than fork-only
tests):

- `SYS_ipc_handle_dup(handle, rights_mask)` for SEND-only/RECV-only and
  MAP-only attenuated copies;
- a small nameserver (kernel registry or a privileged user task) mapping
  service names such as `net`, `block`, `fs.ram`, and `display` to endpoint
  handles;
- poll/epoll readiness for endpoints;
- message types/codes for request/reply correlation (`call`/`reply` helpers
  in a future `libipc`).

Acceptance: an unprivileged client can discover a named echo service, obtain
an attenuated handle, and complete a request/reply exchange without fork
inheritance.

### Phase 3 - first real server: `netd`

Move lwIP behind IPC, one layer at a time:

1. Keep virtio-net in the kernel initially as a packet relay
   (`send_frame`/`recv_frame` endpoint messages or a grant-backed ring).
2. Port the network server's `sys_arch` to IPC threads/mailboxes and shared
   packet buffers.
3. Convert `socket.c` from direct lwIP calls to RPC over the endpoint.
4. Run the existing socket path against the server; retire the in-kernel
   lwIP link only after loopback and virtio-net tests pass.

Acceptance: shell networking tests pass with lwIP running in user space and
the server can be killed/restarted without panicking the kernel.

### Phase 4 - storage and block servers

- Add IRQ-to-user notification endpoints for device interrupts.
- Move virtio-blk behind a `blockd` request protocol.
- Prototype a user-space ramfs/FUSE-style server behind the existing VFS
  client ops before moving FAT/ext2.

Acceptance: a user-space filesystem server survives client crashes; block
requests are served by `blockd`; kernel FAT/ext2 paths remain available as
fallback until parity is demonstrated.

### Phase 5 - display server

Keep mode-setting and safety policy in the kernel, but move presentation
buffers to page grants:

- clients allocate grants for framebuffers;
- the compositor maps them read-only;
- KMS accepts a validated grant token rather than arbitrary user pointers.

Acceptance: `fbtest`-style draws work through grant-backed buffers, and a
crashed client cannot retain a mapping after revocation/exit cleanup.

### Phase 6 - remove duplicated in-kernel implementations

Only after the server paths pass the same tests:

- compile-time feature flags select kernel vs server backends;
- delete or isolate the in-kernel fallback per subsystem;
- add server supervision/restart policy to init;
- document the new failure model (server death != kernel panic).

## Immediate next steps

1. Add `ipc_handle_dup` rights attenuation and directional EOF/EPIPE tests.
2. Add poll/epoll readiness for endpoints.
3. Introduce a minimal nameserver task and `libipc` client helpers.
4. Stand up a toy user-space echo server that is *not* forked from its
   client, to prove discovery + attenuated handles end to end.
5. Then start the `netd` pilot; lwIP is already isolated behind
   `lwip_port/` and `net/socket.c`, making it the lowest-risk first service.

## Non-goals for the scaffold

- Rewriting the scheduler or VMM.
- Moving drivers before IRQ delivery exists.
- Replacing Linux/Darwin syscall personalities; they remain compatibility
  shims that can later become client libraries over IPC.
- Claiming production capability security before attenuation, naming, and
  authentication are implemented.
