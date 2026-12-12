// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_COMPILER_H
#define IPXE_COMPILER_H
#include <stddef.h>
#include <stdint.h>

#define FILE_LICENCE(x)
#define FILE_SECBOOT(x)
#define __unused __attribute__((unused))
#define __ipxe_nonnull(...) __attribute__((nonnull(__VA_ARGS__)))
#ifndef __always_inline
#define __always_inline __attribute__((always_inline))
#endif
#define __packed __attribute__((packed))
#define __malloc
#define __table(type,name)
#define __table_entry(table,index)
#define __pci_driver
#define __profiler
#define likely(x) (x)
#define unlikely(x) (x)
#define barrier() __asm__ __volatile__ ( "" : : : "memory" )
static inline void mb(void) {
    __atomic_thread_fence(__ATOMIC_SEQ_CST);
}
#define ARRAY_SIZE(x) (sizeof(x) / sizeof((x)[0]))
#define container_of(ptr,type,member) \
    ((type *)((char *)(ptr) - offsetof(type, member)))

static inline void ipxe_dbg(const void *ctx, const char *fmt, ...) {
    (void)ctx;
    (void)fmt;
}
static inline const char *strerror(int rc) {
    (void)rc;
    return "error";
}
#define DBG(fmt, ...) do { if (0) ipxe_dbg(NULL, (fmt), ##__VA_ARGS__); } while (0)
#define DBGP(fmt, ...) do { if (0) ipxe_dbg(NULL, (fmt), ##__VA_ARGS__); } while (0)
#define DBGCP(ctx, fmt, ...) do { if (0) ipxe_dbg((ctx), (fmt), ##__VA_ARGS__); } while (0)
#define DBGIO(fmt, ...) do { if (0) ipxe_dbg(NULL, (fmt), ##__VA_ARGS__); } while (0)
#define DBG2(fmt, ...) do { if (0) ipxe_dbg(NULL, (fmt), ##__VA_ARGS__); } while (0)
#define DBGLVL_MAX 0
#define DBG_LOG 0
#define DBG_DISABLE(level) do { (void)(level); } while (0)
#define DBG_ENABLE(level) do { (void)(level); } while (0)
#define DBGC(ctx, fmt, ...) do { if (0) ipxe_dbg((ctx), (fmt), ##__VA_ARGS__); } while (0)
#define DBGC2(ctx, fmt, ...) do { if (0) ipxe_dbg((ctx), (fmt), ##__VA_ARGS__); } while (0)
#define DBGC_HDA(ctx, offset, data, len) do { \
    (void)(ctx); (void)(offset); (void)(data); (void)(len); \
} while (0)
#define DBGC2_HDA(ctx, offset, data, len) DBGC_HDA(ctx, offset, data, len)

typedef uint64_t physaddr_t;

#endif
