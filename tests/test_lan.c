/*
 * test_lan.c - LAN protocol round-trip against a running fd_server.
 *
 * Signs in, reads the initial snapshot, sends a valid visit transition and
 * an illegal one, and verifies ACK statuses + the broadcast snapshot. And what
 * somebody gets who does not sign in.
 *
 * Usage: test_lan --db FILE               adds the person who signs in
 *        test_lan --db FILE --port 18787
 */
#define _POSIX_C_SOURCE 200809L

#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <sys/socket.h>

#include "fd_clinic.h"
#include "fd_protocol.h"

static int g_failures = 0;
#define CHECK(cond, name)                                   \
    do {                                                    \
        if (cond) printf("  ok   %s\n", name);              \
        else { printf("  FAIL %s\n", name); g_failures++; } \
    } while (0)

static int connect_server(int port) {
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    for (int tries = 0; tries < 20; tries++) {
        if (connect(fd, (struct sockaddr *)&a, sizeof(a)) == 0) {
            return fd;
        }
        struct timespec ts = {0, 250000000L};
        nanosleep(&ts, NULL);
    }
    close(fd);
    return -1;
}

/* Read exactly one framed message; returns msg_type, fills payload. */
static bool read_frame(int fd, NetHeader *h, uint8_t *payload, size_t cap,
                       size_t *plen) {
    uint8_t hdr[FD_NET_HEADER];
    size_t got = 0;
    while (got < FD_NET_HEADER) {
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 3000) <= 0) return false;
        ssize_t n = read(fd, hdr + got, FD_NET_HEADER - got);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    if (!fd_net_decode_header(hdr, h)) return false;
    if (h->payload_len > cap) return false;
    got = 0;
    while (got < h->payload_len) {
        struct pollfd p = {fd, POLLIN, 0};
        if (poll(&p, 1, 3000) <= 0) return false;
        ssize_t n = read(fd, payload + got, h->payload_len - got);
        if (n <= 0) return false;
        got += (size_t)n;
    }
    *plen = got;
    return true;
}

static bool send_cmd(int fd, uint64_t conn_id, NetCmdType type,
                     const uint8_t *payload, size_t plen) {
    uint8_t frame[FD_NET_HEADER + 128];
    NetHeader h = {FD_NET_MAGIC, FD_NET_VERSION, NET_MSG_CMD,
                   (uint32_t)(plen + 1), conn_id};
    fd_net_encode_header(frame, &h);
    frame[FD_NET_HEADER] = (uint8_t)type;
    memcpy(frame + FD_NET_HEADER + 1, payload, plen);
    return write(fd, frame, FD_NET_HEADER + plen + 1) ==
           (ssize_t)(FD_NET_HEADER + plen + 1);
}

/* The answer to a hello; the board that follows it is read as well. */
static int32_t sign_in(int fd, const char *initials, const char *pin, char why[64]) {
    static uint8_t payload[FD_NET_MAX_PAYLOAD];
    uint8_t frame[FD_NET_HEADER + 300];
    NetHeader h;
    NetAck ack = { .status = -1 };
    size_t plen = 0;
    const size_t n = fd_net_hello_encode(frame + FD_NET_HEADER, 300, initials, pin, "");
    h = (NetHeader){ FD_NET_MAGIC, FD_NET_VERSION, NET_MSG_HELLO, (uint32_t)n, 0 };
    fd_net_encode_header(frame, &h);
    if (write(fd, frame, FD_NET_HEADER + n) != (ssize_t)(FD_NET_HEADER + n) ||
        !read_frame(fd, &h, payload, sizeof(payload), &plen) || h.msg_type != NET_MSG_ACK || !fd_net_ack_decode(payload, plen, &ack)) return -1;
    snprintf(why, 64, "%s", ack.message);
    return ack.status;
}

/* Has the server hung up? It says so within some seconds. */
static bool hung_up(int fd, int ms) {
    char c;
    struct pollfd p = { fd, POLLIN, 0 };
    return poll(&p, 1, ms) > 0 && read(fd, &c, 1) <= 0;
}

int test_lan(int argc, char **argv);
int test_lan(int argc, char **argv) {
    int port = 0;
    const char *db = "";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) db = argv[++i];
    }
    char why[160];
    FdStore *s = fd_store_sqlite_open(db); /* as fd_tui has it open beside the server */
    if (!s) return 1;
    if (!port) {
        const bool added = fd_staff_set(s, "JD", "4321", why, sizeof(why)) == FD_OK;
        fd_store_close(s);
        return added ? 0 : 1;
    }

    printf("[lan round-trip]\n");
    int fd = connect_server(port);
    CHECK(fd >= 0, "connect to fd_server");
    if (fd < 0) return 1;

    uint8_t payload[FD_NET_MAX_PAYLOAD];
    NetHeader h;
    size_t plen = 0;

    /* Strangers. */
    const int silent = connect_server(port), rude = connect_server(port), guess = connect_server(port);
    struct pollfd quiet = { silent, POLLIN, 0 };
    CHECK(poll(&quiet, 1, 300) == 0, "who does not sign in is shown nothing");
    uint8_t any[13] = { 1 };
    send_cmd(rude, 0, NET_CMD_TRANSITION, any, sizeof(any));
    NetAck no;
    CHECK(read_frame(rude, &h, payload, sizeof(payload), &plen) && fd_net_ack_decode(payload, plen, &no) &&
              no.status == (int32_t)FD_ERR_DENIED && hung_up(rude, 3000), "and can do nothing: the line is closed");
    CHECK(sign_in(guess, "JD", "1234", why) == (int32_t)FD_ERR_DENIED && hung_up(guess, 3000), "nor with a wrong PIN");
    CHECK(sign_in(fd, "jd", "4321", why) == (int32_t)FD_OK, "signed in");

    /* Initial snapshot. */
    CHECK(read_frame(fd, &h, payload, sizeof(payload), &plen) &&
              h.msg_type == NET_MSG_SNAPSHOT,
          "initial snapshot received");
    NetSnapshotHead head;
    Appointment rows[512];
    size_t nrows = 0;
    fd_net_snapshot_decode(payload, plen, &head, rows, 512, &nrows);
    CHECK(nrows > 0, "snapshot has appointments");

    /* Find a BOOKED appointment to transition. */
    int64_t target = -1;
    uint32_t tver = 0;
    for (size_t i = 0; i < nrows; i++) {
        if (rows[i].visit_state == VISIT_BOOKED) {
            target = rows[i].appt_id;
            tver = rows[i].row_version;
            break;
        }
    }
    CHECK(target > 0, "found a BOOKED appointment");

    /* Valid transition BOOKED -> ARRIVED. */
    uint8_t cmd[16];
    cmd[0] = 0; /* placeholder; fd_net_cmd_encode writes type separately */
    NetCmdTransition tr = {target, tver, (uint8_t)VISIT_ARRIVED};
    size_t clen = fd_net_cmd_encode(cmd + 1, sizeof(cmd) - 1,
                                    NET_CMD_TRANSITION, &tr);
    CHECK(clen == 13, "transition cmd encodes");
    CHECK(send_cmd(fd, h.conn_id, NET_CMD_TRANSITION, cmd + 1, clen),
          "transition sent");

    /* Expect ACK (and possibly a broadcast snapshot first). */
    NetAck ack;
    bool got_ack = false;
    for (int i = 0; i < 4 && !got_ack; i++) {
        if (!read_frame(fd, &h, payload, sizeof(payload), &plen)) break;
        if (h.msg_type == NET_MSG_ACK) {
            got_ack = fd_net_ack_decode(payload, plen, &ack);
        }
    }
    CHECK(got_ack, "ACK received");
    CHECK(ack.status == (int32_t)FD_OK, "transition ACK = OK");
    CHECK(ack.new_ver == tver + 1, "version bumped");

    /* Illegal transition on the stale version -> STALE_VERSION or
     * INVALID_TRANSITION (ARRIVED->ARRIVED is illegal anyway). */
    NetCmdTransition bad = {target, tver, (uint8_t)VISIT_ARRIVED};
    clen = fd_net_cmd_encode(cmd + 1, sizeof(cmd) - 1, NET_CMD_TRANSITION,
                             &bad);
    send_cmd(fd, h.conn_id, NET_CMD_TRANSITION, cmd + 1, clen);
    got_ack = false;
    for (int i = 0; i < 4 && !got_ack; i++) {
        if (!read_frame(fd, &h, payload, sizeof(payload), &plen)) break;
        if (h.msg_type == NET_MSG_ACK) {
            got_ack = fd_net_ack_decode(payload, plen, &ack);
            if (got_ack) {
                CHECK(ack.status == (int32_t)FD_ERR_STALE_VERSION ||
                          ack.status == (int32_t)FD_ERR_INVALID_TRANSITION,
                      "stale/illegal transition rejected");
            }
        }
    }

    /* Booking: what the client claims about approval is not believed. */
    int fd2 = connect_server(port);
    CHECK(fd2 >= 0 && sign_in(fd2, "JD", "4321", why) == (int32_t)FD_OK && read_frame(fd2, &h, payload, sizeof(payload), &plen) &&
              h.msg_type == NET_MSG_SNAPSHOT, "a second client gets the board");
    Appointment b = rows[0];
    b.operatory_id = 4;
    b.provider_id = 99;
    b.start_utc = (time(NULL) / 900 + 2) * 900;
    b.end_utc = b.start_utc + 900;
    b.preauth_approved = b.financial_waiver_signed = true;
    snprintf(b.procedure_code, sizeof(b.procedure_code), "D6010");
    int32_t want[] = { (int32_t)FD_ERR_NOT_FOUND, (int32_t)FD_ERR_ARG, (int32_t)FD_OK };
    static const char *const NAME[] = { "unknown patient refused", "a year-long visit refused",
                                        "a real one booked" };
    fd_id_t booked = 0;
    for (int k = 0; k < 3; k++) {
        Appointment x = b;
        uint8_t wire[FD_NET_APPT_WIRE];
        if (k == 0) x.patient_id = 987654;
        if (k == 1) x.end_utc += 365 * 86400;
        fd_net_appt_encode(wire, &x);
        send_cmd(fd, 0, NET_CMD_BOOK, wire, sizeof(wire));
        for (got_ack = false; !got_ack && read_frame(fd, &h, payload, sizeof(payload), &plen);)
            got_ack = h.msg_type == NET_MSG_ACK && fd_net_ack_decode(payload, plen, &ack);
        CHECK(got_ack && ack.status == want[k], NAME[k]);
        booked = ack.appt_id;
    }
    bool seen = false, clean = false;
    if (read_frame(fd2, &h, payload, sizeof(payload), &plen) &&
        h.msg_type == NET_MSG_SNAPSHOT) {
        fd_net_snapshot_decode(payload, plen, &head, rows, 512, &nrows);
        for (size_t i = 0; i < nrows; i++)
            if (rows[i].appt_id == booked) {
                seen = true;
                clean = rows[i].preauth_required && !rows[i].preauth_approved &&
                        !rows[i].financial_waiver_signed;
            }
    }
    CHECK(seen, "the other client sees it at once");
    CHECK(clean, "and it still needs its approval");
    char out[400];
    CHECK(fd_store_query(s, "SELECT DISTINCT actor FROM audit_log WHERE action<>'STAFF_PIN_SET' ORDER BY 1", true, out, sizeof(out)) == FD_OK &&
              strstr(out, "LAN/JD") && strstr(out, "LAN\n"), "the log says who it was, and that somebody tried");

    /* A new PIN, and guessing. */
    CHECK(fd_staff_set(s, "JD", "8765", why, sizeof(why)) == FD_OK && send_cmd(fd2, 0, NET_CMD_TRANSITION, any, sizeof(any)) &&
              read_frame(fd2, &h, payload, sizeof(payload), &plen) && fd_net_ack_decode(payload, plen, &no) &&
              no.status == (int32_t)FD_ERR_DENIED, "after a new PIN the old connections are out");
    int32_t last = 0;
    for (int i = 0; i < 4; i++) {
        const int f = connect_server(port);
        last = sign_in(f, "JD", i < 3 ? "0000" : "8765", why);
        close(f);
    }
    CHECK(last == (int32_t)FD_ERR_DENIED && strstr(why, "wait"), "after three wrong PINs even the right one waits");
    CHECK(fd_staff_wait(s) == 0 && fd_staff_sign(s, "JD", "8765", "") == FD_PIN_OK, "but not whoever sits at the screen");
    CHECK(hung_up(silent, 8000), "who never signs in does not keep a place");
    close(silent);
    close(rude);
    close(guess);
    close(fd2);
    close(fd);
    fd_store_close(s);
    printf("[lan] %s\n", g_failures == 0 ? "ALL PASS" : "FAILURES");
    return g_failures == 0 ? 0 : 1;
}