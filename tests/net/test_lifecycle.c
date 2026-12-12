// SPDX-License-Identifier: GPL-2.0-only
#include "test_support.h"
#include <stdlib.h>
#include "../../lib/string.h"
#include "../../system/net/core.c"
#include "../../system/heap.h"
#include "../../system/vmem.h"
#include "../../system/screen.h"
#include "udp.h"
vga_buffer_t shadow_buffer;

void pci_config_write16(int bus, int dev, int func, int reg, uint16_t value)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    (void)value;
}

static unsigned starts, polls, sends, stops;
static bool blocked = true, stop_fails, poll_fails;
static uint64_t time_ms;
static uint32_t start_offset;
static char last[512];
static char first[512];
static bool capture_first;
bool net_dma_platform_safe(net_iommu_t *d)
{
    if (d) {
        memset(d, 0, sizeof *d);
    }
    return true;
}
uint64_t net_now(void)
{
    return time_ms;
}
void usleep(unsigned usec)
{
    time_ms += (usec + 999) / 1000;
}
uintptr_t heap_mark(heap_type_t id)
{
    (void)id;
    return 0;
}
void heap_rewind(heap_type_t id, uintptr_t value)
{
    (void)id;
    (void)value;
}
uintptr_t heap_alloc(heap_type_t id, size_t size, uintptr_t alignment)
{
    (void)id;
    (void)size;
    (void)alignment;
    return 0x100000;
}
uintptr_t map_region(uintptr_t physical, size_t size, bool startup_flag)
{
    (void)physical;
    (void)startup_flag;
    void *p = calloc(1, size);
    assert(p);
    return (uintptr_t)p;
}
size_t net_driver_memory(net_driver_t driver)
{
    (void)driver;
    return 512;
}
size_t net_driver_budget(net_driver_t driver)
{
    (void)driver;
    return 40960;
}
bool net_driver_start(net_interface_t *n)
{
    assert(net_arena_take(&n->arena, 64, 16, &start_offset) != NULL);
    starts++;
    return true;
}
void net_driver_poll(net_interface_t *n)
{
    polls++;
    net_poll(runtime()->owner);
    if (poll_fails) {
        n->state = NET_FAILED;
    }
}
void net_driver_diag(net_interface_t *n)
{
    (void)n;
}
bool net_driver_stop(net_interface_t *n)
{
    (void)n;
    stops++;
    return !stop_fails;
}
bool net_driver_pending(net_interface_t *n)
{
    (void)n;
    return false;
}
static bool record_send(const void *data, size_t length)
{
    if (blocked) {
        return false;
    }
    if (capture_first) {
        memcpy(first, data, length);
        first[length] = 0;
        capture_first = false;
    }
    memcpy(last, data, length);
    last[length] = 0;
    sends++;
    return true;
}
bool net_udp_frame_begin(net_interface_t *n, net_udp_frame_t *frame)
{
    (void)n;
    (void)frame;
    return !blocked;
}
bool net_udp_frame_send(net_interface_t *n, net_udp_frame_t *frame, size_t length)
{
    (void)n;
    return record_send(frame->packet.bytes + NET_UDP_PAYLOAD_OFFSET, length);
}
bool net_udp_send(net_interface_t *n, const void *data, size_t length)
{
    (void)n;
    return record_send(data, length);
}
int main(void)
{
    net_config_reset();
    const char cfg[] = "log,1@10.0.0.1/pci:0000:00:03.0,2@10.0.0.2";
    assert(net_config_parse(cfg, sizeof cfg - 1));
    ready[0] = true;
    net_init();
    assert(starts == 1 && runtime()->count == 1);
    net_runtime_t *r = runtime();
    net_interface_t *n = (net_interface_t *)r->interfaces[0];

    /* Records sent to a target that is not running are counted as lost;
     * periodic ticks for a dead target are discarded silently. */
    static const char dropped[] = "MTLOG ts=1.7 ev=x\r\n";
    static const char failed_tick[] = "MTLOG ts=1.7 ev=tick\r\n";
    n->state = NET_FAILED;
    net_log_record(failed_tick, sizeof failed_tick - 1);
    assert(n->records_lost == 0);
    net_log_record(dropped, sizeof dropped - 1);
    assert(n->records_lost == 1);
    n->records_lost = 0;
    n->loss_ts_ds = 0;
    n->state = NET_RUNNING;

    /* A missing queue counts the record as lost too. */
    uint32_t saved_queue = n->queue_offset;
    n->queue_offset = n->arena.size;
    net_log_record(dropped, sizeof dropped - 1);
    assert(n->records_lost == 1);
    n->queue_offset = saved_queue;
    n->records_lost = 0;
    n->loss_ts_ds = 0;

    /* A zero offset must not alias the interface as the queue. */
    n->queue_offset = 0;
    net_log_record(dropped, sizeof dropped - 1);
    assert(n->records_lost == 1 && net_queue_depth(n) == 0);
    n->queue_offset = saved_queue;
    n->records_lost = 0;
    n->loss_ts_ds = 0;

    n->link_up = true;
    static const char tick[] = "MTLOG ts=1.7 ev=tick\r\n";

    /* Periodic ticks yield the last slots to boundary records. */
    blocked = false;

    /* A down link leaves the queue intact instead of retrying sends. */
    n->link_up = false;
    static const char down_boundary[] = "MTLOG ts=1.7 ev=test_end\r\n";
    net_log_record(down_boundary, sizeof down_boundary - 1);
    assert(net_queue_depth(n) == 1);
    unsigned down_sends = sends;
    net_queue_service(n);
    assert(sends == down_sends && net_queue_depth(n) == 1);
    n->link_up = true;
    net_tx_deadline_store(n, time_ms + 100);
    unsigned backoff_sends = sends;
    net_queue_service(n);
    assert(sends == backoff_sends && net_queue_depth(n) == 1);
    time_ms = net_tx_deadline_load(n);
    net_flush(1000);
    assert(!net_queue_depth(n));

    for (unsigned i = 0; i < NET_QUEUE_RECORDS + 8; i++) {
        net_log_record(tick, sizeof tick - 1);
    }
    assert(net_queue_depth(n) == NET_QUEUE_RECORDS - NET_QUEUE_RESERVED && n->records_lost == 0);
    /* A tick marker beyond the supplied length must not drop the record. */
    static char late_tick[32] = "MTLOG ev=x\r\n ev=tick";
    net_log_record(late_tick, 12);
    assert(net_queue_depth(n) == NET_QUEUE_RECORDS - 3);
    net_flush(1000);
    assert(!net_queue_depth(n));

    /* Ticks are shed outright while the link is down. */
    static const char down_tick[] = "MTLOG ts=1.7 ev=tick\r\n";
    n->link_up = false;
    net_log_record(down_tick, sizeof down_tick - 1);
    assert(!net_queue_depth(n));
    n->link_up = true;
    blocked = true;
    polls = 0;
    sends = 0;

    /* Oversized records are counted as lost instead of vanishing. */
    static char huge[NET_PAYLOAD_MAX + 8];
    memcpy(huge, "MTLOG ts=1.7 ev=x\r\n", 20);
    memset(huge + 20, 'x', sizeof huge - 21);
    huge[sizeof huge - 1] = '\0';
    net_log_record(huge, sizeof huge);
    assert(n->records_lost == 1);
    n->records_lost = 0;
    n->loss_reported = 0;
    n->loss_ts_ds = 0;

    /* Boundary records still fill and overflow the whole queue. */
    static const char boundary[] = "MTLOG ts=1.7 ev=test_end\r\n";
    for (unsigned i = 0; i < 38; i++) {
        net_log_record(boundary, sizeof boundary - 1);
    }
    assert(net_queue_depth(n) == 36 && n->records_lost == 2);
    net_poll(1);
    assert(!polls);
    net_poll(0);
    assert(polls == 1 && !sends); /* Reentrant call from driver is rejected. */
    assert(n->loss_deadline != 0); /* A failed loss report is backed off. */
    net_suspend();
    blocked = false;
    net_poll(0);
    assert(polls == 1);
    uintptr_t arena_cpu = n->arena.cpu;
    net_resume(1);
    net_poll(0);
    assert(polls == 1);
    time_ms = n->loss_deadline;
    capture_first = true;
    net_poll(1);
    assert(polls == 2 && net_queue_depth(n) == 20 && sends == 17);
    assert(!strncmp(first, "MTLOG ts=1.7 ev=net_loss records=2\r\n", sizeof first));
    assert(!n->loss_ts_valid); /* Consumed by the successful report. */
    /* A later loss without a decodable timestamp must not reuse the old one. */
    n->records_lost = 1;
    n->loss_reported = 0;
    n->loss_deadline = 0;
    capture_first = true;
    net_flush(100);
    assert(!strncmp(first, "MTLOG ts=? ev=net_loss records=1\r\n", sizeof first));
    assert(n->loss_deadline != 0);
    net_set_owner(0);
    net_flush(100);
    assert(!net_queue_depth(n) && n->arena.cpu == arena_cpu);
    blocked = true;
    net_log_record("MTLOG ev=done\r\n", 15);
    time_ms = 0;
    net_tx_deadline_store(n, time_ms + 1000);
    assert(net_flush(10) == 1); /* Blocked TX leaves the record pending. */
    assert(time_ms == 0 && net_queue_depth(n) == 1);
    unsigned before = sends;
    poll_fails = true;
    blocked = false;
    net_poll(0);
    assert(n->state == NET_FAILED && sends == before);
    stop_fails = true;
    net_shutdown();
    assert(stops == 1 && n->state == NET_QUARANTINED);
    assert(n->arena.cpu == arena_cpu);

    free((void *)arena_cpu);
    free((void *)runtime_arena.cpu);
}
