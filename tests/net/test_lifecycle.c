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

static net_mmio_reason_t test_mmio_reason;

void net_mmio_reason_clear(void)
{
    test_mmio_reason = NET_MMIO_OK;
}

net_mmio_reason_t net_mmio_reason(void)
{
    return test_mmio_reason;
}

void pci_config_write16(int bus, int dev, int func, int reg, uint16_t value)
{
    (void)bus;
    (void)dev;
    (void)func;
    (void)reg;
    (void)value;
}

void net_pci_disable(const net_identity_t *id)
{
    (void)id;
}

void ipxe_compat_bind_contexts(struct ipxe_compat_context *contexts, unsigned int count)
{
    (void)contexts;
    (void)count;
}

void ipxe_compat_reset(void)
{
}

void ipxe_compat_validate(void)
{
}

bool ipxe_compat_faulted(void)
{
    return false;
}

void ipxe_compat_fault_detail(struct ipxe_compat_fault_detail *detail)
{
    (void)detail;
}

static unsigned starts, polls, sends, stops;
static unsigned announces;
static bool announce_fails;
static bool blocked = true, stop_fails, poll_fails, announce_busy;
static bool frozen_time;
static bool start_rejects;
static bool guard_on_start;
static uint64_t time_ms;
static uint32_t start_offset;
static char last[512];
static char first[512];
static bool capture_first;
static unsigned link_events, link_ups, link_downs;
static bool link_last_up;
static void test_link_event(const net_link_event_t *event)
{
    link_events++;
    link_last_up = event->up;
    if (event->up) {
        link_ups++;
    } else {
        link_downs++;
    }
}
static unsigned discover_calls;
static size_t discover_count = 1;
size_t net_pci_discover(net_controller_t *controllers, size_t capacity)
{
    discover_calls++;
    size_t count = discover_count < capacity ? discover_count : capacity;
    for (size_t i = 0; i < count; i++) {
        controllers[i] = (net_controller_t){
            .id = {.bus = i, .device = 3, .function = 0},
            .vendor = 0x8086, .device = 0x100e, .driver = NET_DRIVER_NONE,
        };
    }
    return count;
}
bool net_dma_platform_safe(net_iommu_t *d)
{
    if (d) {
        memset(d, 0, sizeof *d);
    }
    return true;
}
uint64_t net_now(void)
{
    return frozen_time ? 0 : time_ms;
}
void usleep(unsigned usec)
{
    if (!frozen_time) {
        time_ms += (usec + 999) / 1000;
    }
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
bool net_driver_start(net_interface_t *n, net_start_reason_t *reason)
{
    *reason = NET_START_NONE;
    assert(net_arena_take(&n->arena, 64, 16, &start_offset) != NULL);
    if (guard_on_start) {
        runtime()->compat_guard_before = 0;
    }
    net_link_event_changed(n, true);
    n->started = true;
    starts++;
    if (start_rejects) {
        n->started = true;
        *reason = NET_START_DRIVER;
        test_mmio_reason = NET_MMIO_MAP;
        return false;
    }
    return true;
}
bool net_driver_poll(net_interface_t *n)
{
    (void)n;
    polls++;
    net_poll(runtime()->owner);
    return !poll_fails;
}
void net_driver_diag(net_interface_t *n)
{
    (void)n;
}
bool net_driver_stop_failed(net_interface_t *n)
{
    (void)n;
    stops++;
    return stop_fails;
}
bool net_arp_announce(net_interface_t *n, uint64_t now)
{
    (void)now;
    announces++;
    if (announce_fails) {
        n->tx_busy = announce_busy;
        return false;
    }
    n->tx_busy = false;
    return true;
}
static bool driver_pending;
bool net_driver_pending(net_interface_t *n)
{
    return !n->stopping && driver_pending;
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
    return record_send(frame->packet + NET_UDP_PAYLOAD_OFFSET, length);
}
bool net_udp_send(net_interface_t *n, const void *data, size_t length)
{
    (void)n;
    return record_send(data, length);
}
static void clear_guard(net_runtime_t *r)
{
    __atomic_store_n(&r->guard_failed, false, __ATOMIC_RELAXED);
    __atomic_store_n(&r->guard_reported, false, __ATOMIC_RELAXED);
    __atomic_store_n(&r->guard_pending, false, __ATOMIC_RELAXED);
    r->guard_compat = false;
    r->guard_message[0] = '\0';
}

int main(void)
{
    assert(!net_skip_reason(0) && !net_skip_reason(6));
    assert(!strncmp(net_skip_reason(1), "budget", 6));
    assert(!strncmp(net_skip_reason(2), "arena", 5));
    assert(!strncmp(net_skip_reason(3), "prepare", 7));
    assert(!strncmp(net_skip_reason(4), "start", 5));
    assert(!strncmp(net_skip_reason(5), "guard", 5));
    net_config_reset();
    const char cfg[] = "log,1@10.0.0.1/pci:0000:00:03.0,2@10.0.0.2";
    assert(net_config_parse(cfg, sizeof cfg - 1));
    ready[0] = true;
    init_prepare[0] = NET_PREPARE_BRIDGE;
    net_set_link_event_handler(test_link_event);
    net_init();
    /* net_init() must not discard the prepare sub-reason recorded earlier. */
    assert(init_prepare[0] == NET_PREPARE_BRIDGE);
    init_prepare[0] = NET_PREPARE_NONE;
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
    assert(!net_queue_reset(n));
    n->queue_offset = saved_queue;
    n->records_lost = 0;
    n->loss_ts_ds = 0;
    assert(n->frame_offset && net_interface_udp_frame(n) != NULL);

    assert(n->link_up_pending);
    net_link_event_flush();
    assert(link_events == 1 && link_ups == 1 && link_downs == 0 && link_last_up);
    n->neighbor_valid = true;
    n->neighbor_expires = time_ms + 100;
    n->neighbor_max = time_ms + 200;
    net_link_event_changed(n, false);
    assert(!n->neighbor_valid && !n->neighbor_expires && !n->neighbor_max);
    net_link_event_poll(n, time_ms);
    assert(!n->gratuitous_arp_pending);
    static const char down_tick[] = "MTLOG ts=1.7 ev=tick\r\n";
    net_log_record(down_tick, sizeof down_tick - 1);
    assert(!net_queue_depth(n));
    n->arp_retries = 3;
    n->arp_deadline = time_ms + 100;
    n->loss_deadline = time_ms + 100;
    net_tx_deadline_store(n, time_ms + 100);
    net_link_event_changed(n, true);
    net_link_event_poll(n, time_ms);
    assert(n->link_up_pending && n->link_down_pending && n->gratuitous_arp_pending);
    assert(!n->arp_retries && !n->arp_deadline && !n->loss_deadline && !net_tx_deadline_load(n));
    net_link_event_flush();
    assert(link_events == 3 && link_ups == 2 && link_downs == 1 && link_last_up);
    uint32_t first_start = start_offset;
    static const char tick[] = "MTLOG ts=1.7 ev=tick\r\n";

    /* Periodic ticks yield the last slots to boundary records. */
    blocked = false;

    /* A fresh link-up settles before the queue drains, so the first UDP
     * frame is not lost at the link-up edge. */
    static const char settle_boundary[] = "MTLOG ts=1.7 ev=test_end\r\n";
    net_log_record(settle_boundary, sizeof settle_boundary - 1);
    unsigned settle_sends = sends;
    net_queue_service(n, time_ms);
    assert(sends == settle_sends && net_queue_depth(n) == 1);
    time_ms = n->link_settle_deadline;
    net_queue_service(n, time_ms);
    assert(sends == settle_sends + 1 && !net_queue_depth(n));

    /* A down link leaves the queue intact instead of retrying sends. */
    n->link_up = false;
    static const char down_boundary[] = "MTLOG ts=1.7 ev=test_end\r\n";
    net_log_record(down_boundary, sizeof down_boundary - 1);
    assert(net_queue_depth(n) == 1);
    unsigned down_sends = sends;
    net_queue_service(n, time_ms);
    assert(sends == down_sends && net_queue_depth(n) == 1);
    n->link_up = true;
    net_tx_deadline_store(n, time_ms + 100);
    unsigned backoff_sends = sends;
    net_queue_service(n, time_ms);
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
    assert(!net_queue_depth(n) && announces == 1);

    /* net_flush(0) performs one bounded service pass. */
    for (unsigned i = 0; i < 20; i++) {
        net_log_record(tick, sizeof tick - 1);
    }
    assert(net_queue_depth(n) == 20);
    unsigned flush0_sends = sends;
    uint64_t flush0_time = time_ms;
    assert(net_flush(0) == 1);
    assert(sends == flush0_sends + NET_QUEUE_BUDGET_CATCHUP);
    assert(net_queue_depth(n) == 20 - NET_QUEUE_BUDGET_CATCHUP);
    assert(time_ms == flush0_time);
    net_flush(1000);
    assert(!net_queue_depth(n));

    /* A failed announce stays pending and is retried after a backoff. */
    n->gratuitous_arp_pending = true;
    n->gratuitous_arp_deadline = 0;
    announce_fails = true;
    unsigned announce_before = announces;
    net_poll(0);
    assert(announces == announce_before + 1 && n->gratuitous_arp_pending);
    net_poll(0);
    assert(announces == announce_before + 1 && n->gratuitous_arp_pending);
    announce_fails = false;
    time_ms = n->gratuitous_arp_deadline;
    net_poll(0);
    assert(announces == announce_before + 2 && !n->gratuitous_arp_pending);
    announces = 0;

    /* A queue-busy announce failure leaves the retry deadline expired. */
    n->gratuitous_arp_pending = true;
    n->gratuitous_arp_deadline = 0;
    announce_fails = true;
    announce_busy = true;
    announce_before = announces;
    net_poll(0);
    assert(announces == announce_before + 1 && n->gratuitous_arp_pending);
    assert(n->gratuitous_arp_deadline == 0 && n->tx_busy);
    net_poll(0);
    assert(announces == announce_before + 2 && n->gratuitous_arp_pending);
    announce_fails = false;
    announce_busy = false;
    net_poll(0);
    assert(announces == announce_before + 3 && !n->gratuitous_arp_pending);
    announces = 0;

    /* A TX backoff defers the announce only until the backoff ends. */
    unsigned blocked_announces = announces;
    n->gratuitous_arp_pending = true;
    n->gratuitous_arp_deadline = 0;
    time_ms += 10;
    net_tx_deadline_store(n, time_ms + 200);
    net_poll(0);
    assert(announces == blocked_announces && n->gratuitous_arp_pending);
    assert(n->gratuitous_arp_deadline == time_ms + 200);
    time_ms += 200;
    net_poll(0);
    assert(announces == blocked_announces + 1 && !n->gratuitous_arp_pending);
    announces = 0;

    /* A corrupt guard must not be read by the diagnostic paths. */
    uint8_t saved_mode = n->target.mode;
    n->target.mode = NET_MODE_CONSOLE;
    memset(n->dirty, 0, sizeof n->dirty);
    net_guard_words(n)[0] = 0;
    net_screen_dirty(0, 0, 0, 0);
    assert(!n->dirty[0]);
    net_guard_write(n);
    n->target.mode = saved_mode;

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
    net_tx_deadline_store(n, time_ms + 1000);
    assert(net_reinit(0));
    assert(starts == 2 && n->state == NET_RUNNING && !net_tx_deadline_load(n));
    assert(init_skip[0] == 0);
    assert(n->link_up_pending);
    net_link_event_flush();
    assert(link_events == 4 && link_ups == 3 && link_downs == 1 && link_last_up);
    assert(n->arena.cpu == arena_cpu);
    assert(start_offset == first_start && n->arena.used == start_offset + 64);
    assert(!net_queue_depth(n) && !n->records_lost && n->link_up);

    /* Console dirty rows are pending work for net_flush(). */
    n->target.mode = NET_MODE_CONSOLE;
    net_console_dirty(n, 0, 0, 0, 0);
    unsigned console_sends = sends;
    blocked = false;
    /* Let the recent link-up settle before console output is eligible. */
    time_ms += NET_LINK_SETTLE_MS;
    net_flush(100);
    assert(sends > console_sends && !net_console_pending(n));
    n->target.mode = NET_MODE_LOG;

    /* An undelivered loss report is pending even with an empty queue. */
    n->records_lost = 1;
    n->loss_reported = 0;
    n->loss_deadline = 0;
    n->loss_ts_ds = 17;
    n->loss_ts_valid = true;
    unsigned loss_sends = sends;
    capture_first = true;
    net_flush(100);
    assert(sends == loss_sends + 1 && n->loss_reported == 1);
    assert(!strncmp(first, "MTLOG ts=1.7 ev=net_loss records=1\r\n", sizeof first));

    /* Without a decoded timestamp the loss report says so explicitly. */
    n->records_lost = 2;
    n->loss_reported = 1;
    n->loss_deadline = 0;
    n->loss_ts_valid = false;
    capture_first = true;
    net_flush(100);
    assert(n->loss_reported == 2);
    assert(!strncmp(first, "MTLOG ts=? ev=net_loss records=2\r\n", sizeof first));
    n->records_lost = 0;
    n->loss_reported = 0;
    n->loss_ts_ds = 0;
    n->loss_ts_valid = false;
    announces = 0;

    unsigned before = sends;
    poll_fails = true;
    blocked = false;
    net_poll(0);
    assert(n->state == NET_FAILED && sends == before && announces == 0);
    stop_fails = true;
    assert(net_shutdown());
    assert(stops == 2 && n->state == NET_QUARANTINED);
    assert(n->arena.cpu == arena_cpu);

    /* A quarantined controller must not be touched by reinit. */
    unsigned reinit_starts = starts;
    assert(!net_reinit(0));
    assert(starts == reinit_starts && n->state == NET_QUARANTINED);

    r->suspended = false;
    r->owner = 0;
    clear_guard(r);
    n->state = NET_RUNNING;

    /* A stopping interface is not polled. */
    n->stopping = true;
    unsigned stopping_polls = polls;
    net_poll(0);
    assert(polls == stopping_polls);
    n->stopping = false;

    unsigned before_guard_polls = polls;
    r->compat_guard_before = 0;
    net_poll(0);
    assert(r->guard_failed && r->guard_pending && !r->guard_compat);
    assert(!strncmp(r->guard_message, "runtime arena", 14));
    assert(polls == before_guard_polls);
    net_poll(0);
    assert(r->guard_failed && !r->guard_pending && polls == before_guard_polls);

    n->target.mode = NET_MODE_CONSOLE;
    n->state = NET_RUNNING;
    memset(n->dirty, 0, sizeof n->dirty);
    net_screen_dirty(0, 0, 0, 0);
    assert(!n->dirty[0]);
    net_link_event_changed(n, false);
    unsigned guarded_links = link_events;
    net_link_event_flush();
    assert(link_events == guarded_links);
    n->target.mode = saved_mode;

    r->compat_guard_before = NET_RUNTIME_GUARD_MAGIC;
    clear_guard(r);

    uint32_t *guard = (uint32_t *)(n->arena.cpu + n->guard_offset);
    uint32_t saved_guard = guard[0];
    guard[0] = 0;
    net_poll(0);
    assert(r->guard_failed && r->guard_pending && !r->guard_compat);
    assert(!strncmp(r->guard_message, "interface arena", 15));
    assert(polls == before_guard_polls);
    net_poll(0);
    assert(r->guard_failed && !r->guard_pending && polls == before_guard_polls);
    guard[0] = saved_guard;
    clear_guard(r);

    /* Deferred reporting records the first failure only, bounds its text and
     * consumes the pending report once. */
    char long_reason[NET_GUARD_MESSAGE_MAX + 16];
    memset(long_reason, 'x', sizeof long_reason);
    long_reason[sizeof long_reason - 1] = '\0';
    net_guard_fail(r, long_reason, false);
    net_guard_fail(r, "later failure", true);
    assert(r->guard_failed && r->guard_pending && !r->guard_compat);
    assert(strlen(r->guard_message) == NET_GUARD_MESSAGE_MAX - 1);
    assert(!strncmp(r->guard_message, long_reason, NET_GUARD_MESSAGE_MAX - 1));
    net_poll(0);
    assert(r->guard_failed && !r->guard_pending);
    net_poll(0);
    assert(r->guard_failed && !r->guard_pending);
    clear_guard(r);

    /* A poll still in flight blocks teardown; the rollback leaves the stack
     * usable and reinit resumes the runtime even when it cannot shut down. */
    r->servicing = true;
    unsigned quiesce_stops = stops;
    assert(!net_shutdown());
    assert(stops == quiesce_stops && !n->stopping);
    assert(!net_reinit(0));
    assert(!r->suspended);
    r->servicing = false;
    r->suspended = false;

    /* Controller discovery is cached across report snapshots. */
    net_info_t info[NET_INFO_MAX];
    discover_calls = 0;
    assert(net_info(info, NET_INFO_MAX) == 1);
    assert(net_info(info, NET_INFO_MAX) == 1);
    assert(discover_calls == 1);

    /* net_info() clamps its report to NET_INFO_MAX entries. */
    discover_count = NET_INFO_MAX + 4;
    controller_cached = false;
    discover_calls = 0;
    net_info_t big_info[NET_INFO_MAX + 4];
    assert(net_info(big_info, NET_INFO_MAX + 4) == NET_INFO_MAX);
    assert(discover_calls == 1);
    discover_count = 1;
    controller_cached = false;

    free((void *)arena_cpu);
    free((void *)runtime_arena.cpu);

    /* Fresh runtime: suspend returns even if the timestamp is frozen. */
    runtime_arena = (net_arena_t){0};
    memset(ready, 0, sizeof ready);
    memset(init_skip, 0, sizeof init_skip);
    memset(prepared, 0, sizeof prepared);
    memset(resolved_valid, 0, sizeof resolved_valid);
    net_config_reset();
    const char cfg_one[] = "log,1@10.0.0.1/pci:0000:00:03.0,2@10.0.0.2";
    assert(net_config_parse(cfg_one, sizeof cfg_one - 1));
    ready[0] = true;
    prepared[0].resources.controller.driver = NET_DRIVER_NONE;
    net_init();
    net_runtime_t *r2 = runtime();
    net_interface_t *n2 = (net_interface_t *)r2->interfaces[0];
    r2->servicing = true;
    frozen_time = true;
    time_ms = 0;
    assert(!net_suspend());
    r2->suspended = false;
    assert(net_flush(10) == 0); /* Frozen clock must not spin forever. */
    frozen_time = false;
    r2->servicing = false;
    r2->suspended = false;

    /* A driver that opens but is rejected by a post-check is still stopped. */
    start_rejects = true;
    stop_fails = false;
    unsigned reject_stops = stops;
    assert(!net_reinit(0));
    assert(stops == reject_stops + 2); /* shutdown + rejected start */
    assert(n2->state == NET_FAILED && init_skip[0] == NET_SKIP_START);
    assert(init_mmio[0] == NET_MMIO_MAP);
    start_rejects = false;

    free((void *)n2->arena.cpu);
    free((void *)runtime_arena.cpu);

    /* A guard failure marks every target that was never reached. */
    runtime_arena = (net_arena_t){0};
    memset(ready, 0, sizeof ready);
    memset(init_skip, 0, sizeof init_skip);
    memset(prepared, 0, sizeof prepared);
    memset(resolved_valid, 0, sizeof resolved_valid);
    net_config_reset();
    const char cfg_a[] = "log,1@10.0.0.1/pci:0000:00:03.0,2@10.0.0.2";
    const char cfg_b[] = "log,3@10.0.0.3/pci:0000:00:04.0,4@10.0.0.4";
    assert(net_config_parse(cfg_a, sizeof cfg_a - 1));
    assert(net_config_parse(cfg_b, sizeof cfg_b - 1));
    ready[0] = ready[1] = true;
    prepared[0].resources.controller.driver = NET_DRIVER_NONE;
    prepared[1].resources.controller.driver = NET_DRIVER_NONE;
    guard_on_start = true;
    net_init();
    guard_on_start = false;
    net_interface_t *n3 = (net_interface_t *)runtime()->interfaces[0];
    assert(runtime()->guard_failed && runtime()->guard_pending);
    assert(!strncmp(runtime()->guard_message, "runtime arena", 14));
    assert(init_skip[1] == NET_SKIP_GUARD);
    free((void *)n3->arena.cpu);
    free((void *)runtime_arena.cpu);

    /* Driver-only pending work is captured before shutdown gates polling. */
    runtime_arena = (net_arena_t){0};
    memset(ready, 0, sizeof ready);
    memset(init_skip, 0, sizeof init_skip);
    memset(prepared, 0, sizeof prepared);
    memset(resolved_valid, 0, sizeof resolved_valid);
    net_config_reset();
    const char cfg_drain[] = "log,1@10.0.0.1/pci:0000:00:03.0,2@10.0.0.2";
    assert(net_config_parse(cfg_drain, sizeof cfg_drain - 1));
    ready[0] = true;
    prepared[0].resources.controller.driver = NET_DRIVER_NONE;
    poll_fails = false;
    stop_fails = false;
    net_init();
    net_interface_t *nd = (net_interface_t *)runtime()->interfaces[0];
    driver_pending = true;
    assert(net_shutdown());
    assert(nd->drain_incomplete && nd->stopping);
    driver_pending = false;
    free((void *)nd->arena.cpu);
    free((void *)runtime_arena.cpu);

    /* A static neighbour survives link flaps and reinitialisation. */
    runtime_arena = (net_arena_t){0};
    memset(ready, 0, sizeof ready);
    memset(init_skip, 0, sizeof init_skip);
    memset(prepared, 0, sizeof prepared);
    memset(resolved_valid, 0, sizeof resolved_valid);
    net_config_reset();
    const char cfg_static[] = "log,1@10.0.0.1/pci:0000:00:03.0,2@10.0.0.2@02:00:00:00:00:01";
    assert(net_config_parse(cfg_static, sizeof cfg_static - 1));
    ready[0] = true;
    prepared[0].resources.controller.driver = NET_DRIVER_NONE;
    net_init();
    net_interface_t *ns = (net_interface_t *)runtime()->interfaces[0];
    const uint8_t static_mac[MAC_ADDR_LEN] = {2, 0, 0, 0, 0, 1};
    assert(ns->neighbor_valid && !memcmp(ns->neighbor, static_mac, MAC_ADDR_LEN));
    unsigned static_announces = announces;
    net_link_event_changed(ns, false);
    assert(ns->neighbor_valid && !memcmp(ns->neighbor, static_mac, MAC_ADDR_LEN));
    net_link_event_changed(ns, true);
    assert(ns->neighbor_valid && !memcmp(ns->neighbor, static_mac, MAC_ADDR_LEN));
    assert(!ns->gratuitous_arp_pending && announces == static_announces);
    assert(net_reinit(0));
    assert(ns->neighbor_valid && !memcmp(ns->neighbor, static_mac, MAC_ADDR_LEN));
    assert(announces == static_announces);
    free((void *)ns->arena.cpu);
    free((void *)runtime_arena.cpu);
}
