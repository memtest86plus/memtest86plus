// SPDX-License-Identifier: GPL-2.0-only
#ifndef IPXE_LIST_H
#define IPXE_LIST_H
struct list_head {
    struct list_head *next;
    struct list_head *prev;
};
static inline void INIT_LIST_HEAD(struct list_head *list) {
    list->next = list;
    list->prev = list;
}
#endif
