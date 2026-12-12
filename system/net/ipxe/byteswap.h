// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_BYTESWAP_H
#define IPXE_BYTESWAP_H
#include <stdint.h>

static inline uint16_t __ipxe_bswap16(uint16_t v) { return __builtin_bswap16(v); }
static inline uint32_t __ipxe_bswap32(uint32_t v) { return __builtin_bswap32(v); }
static inline uint64_t __ipxe_bswap64(uint64_t v) { return __builtin_bswap64(v); }

#define bswap_16(v) __ipxe_bswap16(v)
#define bswap_32(v) __ipxe_bswap32(v)
#define bswap_64(v) __ipxe_bswap64(v)

#if __BYTE_ORDER__ == __ORDER_LITTLE_ENDIAN__
#define cpu_to_le16(v) ((uint16_t)(v))
#define cpu_to_le32(v) ((uint32_t)(v))
#define cpu_to_le64(v) ((uint64_t)(v))
#define le16_to_cpu(v) ((uint16_t)(v))
#define le32_to_cpu(v) ((uint32_t)(v))
#define le64_to_cpu(v) ((uint64_t)(v))
#define cpu_to_be16(v) __ipxe_bswap16((uint16_t)(v))
#define cpu_to_be32(v) __ipxe_bswap32((uint32_t)(v))
#define cpu_to_be64(v) __ipxe_bswap64((uint64_t)(v))
#define be16_to_cpu(v) __ipxe_bswap16((uint16_t)(v))
#define be32_to_cpu(v) __ipxe_bswap32((uint32_t)(v))
#define be64_to_cpu(v) __ipxe_bswap64((uint64_t)(v))
#else
#define cpu_to_le16(v) __ipxe_bswap16((uint16_t)(v))
#define cpu_to_le32(v) __ipxe_bswap32((uint32_t)(v))
#define cpu_to_le64(v) __ipxe_bswap64((uint64_t)(v))
#define le16_to_cpu(v) __ipxe_bswap16((uint16_t)(v))
#define le32_to_cpu(v) __ipxe_bswap32((uint32_t)(v))
#define le64_to_cpu(v) __ipxe_bswap64((uint64_t)(v))
#define cpu_to_be16(v) ((uint16_t)(v))
#define cpu_to_be32(v) ((uint32_t)(v))
#define cpu_to_be64(v) ((uint64_t)(v))
#define be16_to_cpu(v) ((uint16_t)(v))
#define be32_to_cpu(v) ((uint32_t)(v))
#define be64_to_cpu(v) ((uint64_t)(v))
#endif

#endif
