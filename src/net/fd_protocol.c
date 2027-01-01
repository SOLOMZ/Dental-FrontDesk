/* fd_protocol.c - Explicit little-endian wire codec (zero padding leaks). */
#include "fd_protocol.h"

#include <string.h>

/* The n bytes of v at *b, low one first; moves on. */
static void put(uint8_t **b, uint64_t v, size_t n) {
    for (size_t i = 0; i < n; i++) *(*b)++ = (uint8_t)(v >> (i * 8u) & 0xFFu);
}
static uint64_t get(const uint8_t **b, size_t n) {
    uint64_t v = 0;
    for (size_t i = 0; i < n; i++) v |= (uint64_t)*(*b)++ << (i * 8u);
    return v;
}
#define GET(type, n) ((type)get(&b, n))

void fd_net_encode_header(uint8_t out[FD_NET_HEADER], const NetHeader *h) {
    put(&out, h->magic, 2);
    put(&out, h->version, 1);
    put(&out, h->msg_type, 1);
    put(&out, h->payload_len, 4);
    put(&out, h->conn_id, 8);
}

bool fd_net_decode_header(const uint8_t b[FD_NET_HEADER], NetHeader *h) {
    h->magic = GET(uint16_t, 2);
    h->version = GET(uint8_t, 1);
    h->msg_type = GET(uint8_t, 1);
    h->payload_len = GET(uint32_t, 4);
    h->conn_id = GET(uint64_t, 8);
    return h->magic == FD_NET_MAGIC && h->version == FD_NET_VERSION && h->payload_len <= FD_NET_MAX_PAYLOAD;
}

size_t fd_net_hello_encode(uint8_t *out, size_t cap, const char *initials, const char *pin, const char *digits) {
    const char *const in[3] = { initials, pin, digits };
    size_t n = 0;
    for (int i = 0; i < 3; i++) {
        const size_t l = strlen(in[i]) + 1;
        if (l > cap - n) return 0;
        memcpy(out + n, in[i], l);
        n += l;
    }
    return n;
}

bool fd_net_hello_decode(const uint8_t *b, size_t len, char initials[8], char pin[256], char digits[8]) {
    char *const out[3] = { initials, pin, digits };
    static const size_t CAP[3] = { 8, 256, 8 };
    for (int i = 0; i < 3; i++) {
        const uint8_t *end = len ? (const uint8_t *)memchr(b, 0, len) : NULL;
        const size_t l = end ? (size_t)(end - b) + 1 : 0;
        if (!l || l > CAP[i]) return false;
        memcpy(out[i], b, l);
        b += l;
        len -= l;
    }
    return len == 0;
}

size_t fd_net_appt_encode(uint8_t out[FD_NET_APPT_WIRE], const Appointment *a) {
    put(&out, (uint64_t)a->appt_id, 8);
    put(&out, (uint64_t)a->patient_id, 8);
    put(&out, a->operatory_id, 4);
    put(&out, a->provider_id, 4);
    put(&out, (uint64_t)a->start_utc, 8);
    put(&out, (uint64_t)a->end_utc, 8);
    put(&out, (uint64_t)a->est_patient_cents, 8);
    put(&out, (uint64_t)a->visit_state, 1);
    put(&out, (uint64_t)a->ins_state, 1);
    put(&out, (a->preauth_required ? 1u : 0u) | (a->preauth_approved ? 2u : 0u) |
              (a->financial_waiver_signed ? 4u : 0u), 2); /* and one byte of padding */
    memcpy(out, a->procedure_code, 15);
    out[15] = 0;
    out += 16;
    put(&out, a->row_version, 4);
    return FD_NET_APPT_WIRE;
}

bool fd_net_appt_decode(const uint8_t b[FD_NET_APPT_WIRE], Appointment *a) {
    memset(a, 0, sizeof(*a));
    a->appt_id = GET(int64_t, 8);
    a->patient_id = GET(int64_t, 8);
    a->operatory_id = GET(uint32_t, 4);
    a->provider_id = GET(uint32_t, 4);
    a->start_utc = GET(int64_t, 8);
    a->end_utc = GET(int64_t, 8);
    a->est_patient_cents = GET(int64_t, 8);
    a->visit_state = GET(VisitState, 1);
    a->ins_state = GET(InsuranceState, 1);
    const unsigned flags = GET(unsigned, 2);
    a->preauth_required = (flags & 1u) != 0;
    a->preauth_approved = (flags & 2u) != 0;
    a->financial_waiver_signed = (flags & 4u) != 0;
    memcpy(a->procedure_code, b, 15);
    b += 16;
    a->row_version = GET(uint32_t, 4);
    return true;
}

size_t fd_net_snapshot_encode(uint8_t *out, size_t cap, const Appointment *rows, size_t row_count, uint64_t now_utc) {
    const size_t need = 12 + row_count * FD_NET_APPT_WIRE;
    if (cap < need || row_count * FD_NET_APPT_WIRE > FD_NET_MAX_PAYLOAD) return 0;
    put(&out, row_count, 4);
    put(&out, now_utc, 8);
    for (size_t i = 0; i < row_count; i++) out += fd_net_appt_encode(out, &rows[i]);
    return need;
}

size_t fd_net_snapshot_decode(const uint8_t *b, size_t len, NetSnapshotHead *head, Appointment *rows, size_t cap,
                              size_t *row_count) {
    if (len < 12) return 0;
    head->row_count = GET(uint32_t, 4);
    head->now_utc = GET(uint64_t, 8);
    const size_t need = 12 + (size_t)head->row_count * FD_NET_APPT_WIRE;
    if (head->row_count > cap || len < need) return 0;
    for (size_t i = 0; i < head->row_count; i++, b += FD_NET_APPT_WIRE) fd_net_appt_decode(b, &rows[i]);
    *row_count = head->row_count;
    return need;
}

/* A visit's number, its version, and but for the waiver one byte more. */
size_t fd_net_cmd_encode(uint8_t *out, size_t cap, NetCmdType type, const void *payload) {
    if (type == NET_CMD_BOOK) {
        if (cap < FD_NET_APPT_WIRE) return 0;
        memcpy(out, payload, FD_NET_APPT_WIRE);
        return FD_NET_APPT_WIRE;
    }
    const size_t n = type == NET_CMD_WAIVER ? 12 : 13;
    if (cap < n) return 0;
    NetCmdTransition t = {0};
    if (type == NET_CMD_INS_SET) {
        const NetCmdInsSet *i = (const NetCmdInsSet *)payload;
        t = (NetCmdTransition){ i->appt_id, i->expected_ver, i->ins_state };
    } else {
        t = *(const NetCmdTransition *)payload;
    }
    put(&out, (uint64_t)t.appt_id, 8);
    put(&out, t.expected_ver, 4);
    if (n == 13) put(&out, t.next_visit, 1);
    return n;
}

bool fd_net_cmd_decode(uint8_t msg_type, const uint8_t *b, size_t len, NetCmdType *type, NetCmdTransition *tr,
                       NetCmdInsSet *ins, const uint8_t **appt_wire) {
    (void)msg_type;
    if (len < 1) return false;
    *type = GET(NetCmdType, 1); /* the first byte is the kind of command */
    len--;
    if (*type == NET_CMD_BOOK) {
        *appt_wire = b;
        return len >= FD_NET_APPT_WIRE;
    }
    if (*type < NET_CMD_TRANSITION || *type > NET_CMD_INS_SET || len < (*type == NET_CMD_WAIVER ? 12u : 13u)) return false;
    tr->appt_id = GET(int64_t, 8);
    tr->expected_ver = GET(uint32_t, 4);
    if (*type != NET_CMD_WAIVER) tr->next_visit = GET(uint8_t, 1);
    if (*type == NET_CMD_INS_SET) *ins = (NetCmdInsSet){ tr->appt_id, tr->expected_ver, tr->next_visit };
    return true;
}

size_t fd_net_ack_encode(uint8_t out[84], const NetAck *ack) {
    put(&out, (uint64_t)(int64_t)ack->status, 8);
    put(&out, (uint64_t)ack->appt_id, 8);
    put(&out, ack->new_ver, 4);
    memcpy(out, ack->message, 63);
    out[63] = 0;
    return 84;
}

bool fd_net_ack_decode(const uint8_t *b, size_t len, NetAck *ack) {
    if (len < 84) return false;
    ack->status = (int32_t)GET(int64_t, 8);
    ack->appt_id = GET(int64_t, 8);
    ack->new_ver = GET(uint32_t, 4);
    memcpy(ack->message, b, 63);
    ack->message[63] = '\0';
    return true;
}
