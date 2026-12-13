// SPDX-License-Identifier: GPL-2.0-only

#include "netconsole.h"
#include "udp.h"
#include "time.h"
#include "../../lib/string.h"

#define LOSS_PREFIX "MTLOG ts="
#define LOSS_EVENT " ev=net_loss records="
#define NET_QUEUE_PRODUCER_SPINS 1024u
#define NET_LOSS_LOCK_SPINS 100000u
#define LOSS_MAX_DECIMAL 10u /* UINT32_MAX has 10 decimal digits */
#define LOSS_RECORD_SIZE ((sizeof(LOSS_PREFIX) - 1) + LOSS_MAX_DECIMAL + 2 + (sizeof(LOSS_EVENT) - 1) + LOSS_MAX_DECIMAL + 2)
_Static_assert(LOSS_RECORD_SIZE <= NET_PAYLOAD_MAX, "loss record fits in one UDP payload");

static net_queue_t *queue(net_interface_t *n)
{
    if (!n || n->target.mode != NET_MODE_LOG || !n->queue_offset) {
        return NULL;
    }
    return net_arena_cpu(&n->arena, n->queue_offset, sizeof(net_queue_t));
}

static unsigned queue_slot(uint32_t position)
{
    return position % NET_QUEUE_RECORDS;
}

/* Read tail before head so a concurrent consumer cannot underflow the count. */
static uint32_t queue_depth(const net_queue_t *q)
{
    uint32_t tail = __atomic_load_n(&q->tail, __ATOMIC_ACQUIRE);
    uint32_t head = __atomic_load_n(&q->head, __ATOMIC_ACQUIRE);
    uint32_t depth = head - tail;
    return depth < NET_QUEUE_RECORDS ? depth : NET_QUEUE_RECORDS;
}

static bool queue_consistent(const net_queue_t *q)
{
    uint32_t tail = __atomic_load_n(&q->tail, __ATOMIC_ACQUIRE);
    uint32_t head = __atomic_load_n(&q->head, __ATOMIC_ACQUIRE);
    return head - tail <= NET_QUEUE_RECORDS;
}

/* Periodic progress records are the first thing to sacrifice when the
 * queue is nearly full; boundary and error records must keep their slots.
 * Match the complete " ev=tick" field within the supplied length, so records
 * are not required to be terminated but similarly named fields do not match. */
static bool is_progress_tick(const char *record, size_t length)
{
    static const char marker[] = " ev=tick";
    const size_t marker_length = sizeof marker - 1;

    if (length < marker_length) {
        return false;
    }
    for (size_t i = 0; i + marker_length <= length; i++) {
        if (memcmp(record + i, marker, marker_length)) {
            continue;
        }
        if (i + marker_length == length) {
            return true;
        }
        char next = record[i + marker_length];
        if (next == ' ' || next == '\t' || next == '\r' || next == '\n') {
            return true;
        }
    }
    return false;
}

static bool loss_lock(net_interface_t *n)
{
    for (unsigned spin = 0; spin < NET_LOSS_LOCK_SPINS; spin++) {
        bool expected = false;
        if (__atomic_compare_exchange_n(&n->loss_lock, &expected, true, false, __ATOMIC_ACQUIRE, __ATOMIC_RELAXED)) {
            return true;
        }
    }
    return false;
}

static void loss_unlock(net_interface_t *n)
{
    __atomic_store_n(&n->loss_lock, false, __ATOMIC_RELEASE);
}

static void note_lost(net_interface_t *n, const char *record, size_t length)
{
    /* Preserve the timestamp of the dropped record as the loss timestamp:
     * decode MTLOG's seconds and first decisecond digit. */
    uint32_t ts_ds = 0;
    bool have_ts = false;
    if (length >= sizeof(LOSS_PREFIX) + 1 &&
        !memcmp(record, LOSS_PREFIX, sizeof(LOSS_PREFIX) - 1)) {
        uint32_t ds = 0;
        size_t i = sizeof(LOSS_PREFIX) - 1;
        bool digits = false;
        while (i < length && record[i] >= '0' && record[i] <= '9') {
            uint32_t digit = (uint32_t)(record[i++] - '0');
            if (ds > (UINT32_MAX - digit) / 10) {
                break;
            }
            ds = ds * 10 + digit;
            digits = true;
        }
        if (digits && i + 1 < length && record[i] == '.' &&
            record[i + 1] >= '0' && record[i + 1] <= '9') {
            ts_ds = ds * 10 + (uint32_t)(record[i + 1] - '0');
            have_ts = true;
        }
    }
    bool locked = loss_lock(n);
    uint32_t lost = __atomic_load_n(&n->records_lost, __ATOMIC_RELAXED);
    while (lost != UINT32_MAX && !__atomic_compare_exchange_n(&n->records_lost, &lost, lost + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
        // Do nothing.
    }
    if (have_ts && locked) {
        __atomic_store_n(&n->loss_ts_ds, ts_ds, __ATOMIC_RELAXED);
        __atomic_store_n(&n->loss_ts_valid, true, __ATOMIC_RELAXED);
    }
    if (locked) {
        loss_unlock(n);
    }
}

void net_queue_record(net_interface_t *n, const char *record, size_t length)
{
    if (!record || !length) {
        return;
    }
    if (length > NET_PAYLOAD_MAX) {
        note_lost(n, record, length);
        return;
    }
    bool tick = is_progress_tick(record, length);
    if (net_interface_state(n) != NET_RUNNING || n->stopping) {
        /* The target will never drain; boundary and error records still
         * count, but periodic ticks would only inflate the loss count. */
        if (!tick) {
            note_lost(n, record, length);
        }
        return;
    }
    /* Progress ticks are worthless while the link is down: they would only
     * delay the boundary records queued after it comes back. */
    if (!net_interface_link_up(n) && tick) {
        return;
    }
    net_queue_t *q = queue(n);
    if (!q) {
        note_lost(n, record, length);
        return;
    }
    if (__atomic_load_n(&q->corrupt, __ATOMIC_RELAXED)) {
        if (!tick) {
            note_lost(n, record, length);
        }
        return;
    }
    if (tick && queue_depth(q) >= NET_QUEUE_RECORDS - NET_QUEUE_RESERVED) {
        return;
    }
    uint32_t position = __atomic_load_n(&q->head, __ATOMIC_RELAXED);
    for (unsigned spin = 0; spin < NET_QUEUE_PRODUCER_SPINS; spin++) {
        unsigned index = queue_slot(position);
        uint32_t sequence = __atomic_load_n(&q->sequence[index], __ATOMIC_ACQUIRE);
        int32_t difference = (int32_t)(sequence - position);
        if (difference == 0) {
            uint32_t expected = position;
            if (__atomic_compare_exchange_n(&q->head, &expected, position + 1, false, __ATOMIC_RELAXED, __ATOMIC_RELAXED)) {
                q->records[index].length = length;
                memcpy(q->records[index].bytes, record, length);
                __atomic_store_n(&q->sequence[index], position + 1, __ATOMIC_RELEASE);
                return;
            }
            position = expected;
            continue;
        }
        if (difference < 0) {
            break;
        }
        position = __atomic_load_n(&q->head, __ATOMIC_RELAXED);
    }
    note_lost(n, record, length);
}

static void consume_record(net_queue_t *q);

static bool peek_record(net_interface_t *n, net_queue_t *q, const char **data, size_t *length)
{
    uint32_t position = __atomic_load_n(&q->tail, __ATOMIC_RELAXED);
    unsigned index = queue_slot(position);
    uint32_t sequence = __atomic_load_n(&q->sequence[index], __ATOMIC_ACQUIRE);
    if ((int32_t)(sequence - (position + 1)) != 0) {
        return false;
    }
    uint16_t record_length = q->records[index].length;
    if (!record_length || record_length > NET_PAYLOAD_MAX) {
        /* A corrupt slot is consumed and counted as a lost record. */
        note_lost(n, NULL, 0);
        consume_record(q);
        return false;
    }
    *data = q->records[index].bytes;
    *length = record_length;
    return true;
}

static void consume_record(net_queue_t *q)
{
    uint32_t position = __atomic_load_n(&q->tail, __ATOMIC_RELAXED);
    unsigned index = queue_slot(position);
    /* Mark the slot free for the next generation: the producer at
     * position + NET_QUEUE_RECORDS reuses this index and expects sequence
     * to equal its position. */
    __atomic_store_n(&q->sequence[index], position + NET_QUEUE_RECORDS, __ATOMIC_RELEASE);
    __atomic_store_n(&q->tail, position + 1, __ATOMIC_RELEASE);
}

static size_t append_uint(char *out, uint32_t value)
{
    char digits[10];
    unsigned count = 0;
    do {
        digits[count++] = '0' + value % 10;
        value /= 10;
    } while (value);
    size_t length = count;
    for (unsigned i = 0; i < count; i++) {
        out[i] = digits[count - 1 - i];
    }
    return length;
}

static void loss_record(net_interface_t *n, uint32_t lost, uint64_t now)
{
    uint32_t total = lost;
    net_udp_frame_t *frame = net_interface_udp_frame(n);
    if (!frame) {
        n->loss_deadline = net_deadline(now, NET_LOSS_REPORT_MS);
        return;
    }
    bool locked = loss_lock(n);
    uint32_t ts_ds = __atomic_load_n(&n->loss_ts_ds, __ATOMIC_RELAXED);
    bool ts_valid = __atomic_load_n(&n->loss_ts_valid, __ATOMIC_RELAXED);
    if (locked) {
        loss_unlock(n);
    }
    char *record = (char *)frame->packet + NET_UDP_PAYLOAD_OFFSET;
    memcpy(record, LOSS_PREFIX, sizeof(LOSS_PREFIX) - 1);
    size_t length = sizeof(LOSS_PREFIX) - 1;
    if (ts_valid) {
        length += append_uint(record + length, ts_ds / 10);
        record[length++] = '.';
        length += append_uint(record + length, ts_ds % 10);
    } else {
        record[length++] = '?';
    }
    memcpy(record + length, LOSS_EVENT, sizeof(LOSS_EVENT) - 1);
    length += sizeof(LOSS_EVENT) - 1;
    length += append_uint(record + length, lost);
    record[length++] = '\r';
    record[length++] = '\n';
    if (net_udp_frame_begin(n, frame) && net_udp_frame_send(n, frame, length)) {
        __atomic_store_n(&n->loss_reported, total, __ATOMIC_RELAXED);
        /* The timestamp belonged to the records just reported, unless newer losses arrived while this record was being sent. */
        if (loss_lock(n)) {
            if (__atomic_load_n(&n->records_lost, __ATOMIC_RELAXED) == total) {
                __atomic_store_n(&n->loss_ts_valid, false, __ATOMIC_RELAXED);
                __atomic_store_n(&n->loss_ts_ds, 0, __ATOMIC_RELAXED);
            }
            loss_unlock(n);
        }
    }
    /* Also back off after a failed send: do not rebuild and retry the same
     * report on every service call while ARP or the transmit path is down. */
    n->loss_deadline = net_deadline(now, NET_LOSS_REPORT_MS);
}

void net_queue_service(net_interface_t *n, uint64_t now)
{
    /* A down link cannot drain; leave the queue intact instead of counting
     * a failed send attempt on every poll.  The caller supplies one service
     * timestamp per pass so all pacing decisions agree. */
    if (net_interface_tx_gated(n, now)) {
        return;
    }
    net_queue_t *q = queue(n);
    if (!q) {
        return;
    }
    bool healthy = true;
    if (!queue_consistent(q)) {
        healthy = false;
        if (!__atomic_load_n(&q->corrupt, __ATOMIC_RELAXED)) {
            __atomic_store_n(&q->corrupt, true, __ATOMIC_RELAXED);
            note_lost(n, NULL, 0);
        }
    }
    uint32_t lost = __atomic_load_n(&n->records_lost, __ATOMIC_RELAXED);
    if (lost > __atomic_load_n(&n->loss_reported, __ATOMIC_RELAXED) &&
        net_expired(now, n->loss_deadline)) {
        loss_record(n, lost, now);
        if (net_send_blocked(n, now)) {
            return;
        }
    }
    if (!healthy) {
        return;
    }
    uint32_t depth = queue_depth(q);
    if (!depth) {
        return;
    }
    /* Catch up faster once the backlog exceeds the normal per-call budget,
     * but keep the work per call bounded. */
    unsigned budget = depth > NET_QUEUE_BUDGET ? NET_QUEUE_BUDGET_CATCHUP : NET_QUEUE_BUDGET;
    for (unsigned batch = 0; batch < budget; batch++) {
        const char *record;
        size_t length;
        if (!peek_record(n, q, &record, &length) || !net_udp_send(n, record, length)) {
            break;
        }
        consume_record(q);
    }
}

uint32_t net_queue_depth(const net_interface_t *n)
{
    if (!n || n->target.mode != NET_MODE_LOG || !n->queue_offset) {
        return 0;
    }
    net_queue_t *q = net_arena_cpu(&n->arena, n->queue_offset, sizeof(net_queue_t));
    return q ? queue_depth(q) : 0;
}
