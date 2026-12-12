// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include "../../system/net/netconsole.c"

static char sent[256];
static size_t sent_length;
static uint64_t now;
static net_queue_t test_queue;

uint64_t net_now(void)
{
    return now;
}
bool net_udp_send(net_interface_t *n, const void *data, size_t length)
{
    (void)n;
    assert(length <= sizeof sent);
    memcpy(sent, data, length);
    sent_length = length;
    return true;
}
void *net_arena_cpu(const net_arena_t *a, uint32_t offset, size_t size)
{
    (void)a;
    (void)offset;
    (void)size;
    return &test_queue;
}

int main(void)
{
    net_interface_t n = {0};
    n.target.mode = NET_MODE_LOG;
    n.queue_offset = 1;
    n.link_up = true;
    n.state = NET_RUNNING;
    n.records_lost = 5;
    n.loss_ts_ds = 123;
    n.loss_ts_valid = true;
    now = 1000;
    net_queue_service(&n);
    static const char expected[] = "MTLOG ts=12.3 ev=net_loss records=5\r\n";
    assert(sent_length == sizeof expected - 1);
    assert(!memcmp(sent, expected, sizeof expected - 1));
    assert(n.loss_reported == 5);
    assert(!n.loss_ts_valid && n.loss_ts_ds == 0);
    /* An out-of-range head/tail is reported once, not silently clamped. */
    test_queue.head = NET_QUEUE_RECORDS + 1;
    test_queue.tail = 0;
    n.records_lost = 5;
    n.loss_reported = 5;
    n.loss_deadline = 0;
    now = 3000;
    net_queue_service(&n);
    assert(test_queue.corrupt && n.records_lost == 6);
    net_queue_service(&n);
    assert(n.records_lost == 6);
    /* A corrupt queue rejects producer writes and counts boundary losses. */
    uint32_t corrupt_head = test_queue.head;
    uint32_t corrupt_lost = n.records_lost;
    static const char boundary[] = "MTLOG ts=7.5 ev=test_end\r\n";
    net_queue_record(&n, boundary, sizeof boundary - 1);
    assert(test_queue.head == corrupt_head && n.records_lost == corrupt_lost + 1);
    /* A stuck loss lock must not hang record loss accounting. */
    n.loss_lock = true;
    uint32_t stuck_lost = n.records_lost;
    net_queue_record(&n, boundary, NET_PAYLOAD_MAX + 1);
    assert(n.records_lost == stuck_lost + 1);
    n.loss_lock = false;
    return 0;
}
