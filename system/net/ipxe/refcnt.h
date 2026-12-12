// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_REFCOUNT_H
#define IPXE_REFCOUNT_H
struct refcnt {
    unsigned int count;
};
static inline void ref_init(struct refcnt *refcnt) {
    refcnt->count = 1;
}
#endif
