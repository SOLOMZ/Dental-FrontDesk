/*
 * fd_server.c - Single-writer local reception daemon.
 *
 * Owns the SQLite store (WAL), accepts LAN client connections (fd_tui and
 * waiting-room tablets), applies typed commands through the libfrontdesk
 * domain core inside BEGIN IMMEDIATE transactions, and broadcasts compact
 * snapshot deltas over the fd_protocol wire format after every commit.
 *
 * Whoever connects signs in first, with initials, PIN and phone as at the screen
 * (NET_MSG_HELLO); until then they see nothing and can do nothing.
 *
 * Usage: fd_server [--db frontdesk.db] [--port 8787]
 *
 * Never block the event loop on disk backups or external HTTP: eligibility
 * and SMS jobs are appended to the outbox; a person sends them from fd_tui.
 */
#define _POSIX_C_SOURCE 200809L

#include <ctype.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include <arpa/inet.h>
#include <fcntl.h>
#include <sys/socket.h>

#include "fd_clinic.h"
#include "fd_domain.h"
#include "fd_net.h"
#include "fd_protocol.h"

#define MAX_CLIENTS FD_NET_MAX_CLIENTS
#define SNAP_ROWS 512
#define TX_MAX (1u << 20) /* unread bytes before a client is dropped */
#define HELLO_S 5         /* seconds to sign in: strangers do not take up the places */

typedef struct {
    int fd;
    uint64_t conn_id;
    int64_t since;  /* connected, in seconds() */
    char user[8];   /* "" = has not signed in yet */
    char mark[65];  /* fd_staff_mark then: removed or with a new PIN, they are out */
    /* RX framing state (explicit header, hard payload cap). */
    uint8_t hdr[FD_NET_HEADER];
    size_t hdr_pos;
    NetHeader header;
    uint8_t payload[FD_NET_MAX_PAYLOAD];
    size_t payload_pos;
    /* TX: whole frames in order; what the socket does not take yet. */
    uint8_t *tx_buf;
    size_t tx_len;
    size_t tx_sent;
} Client;

static FdStore *g_store;
static Client g_clients[MAX_CLIENTS];
static int g_listen_fd = -1;
static uint64_t g_next_conn = 1;
static volatile sig_atomic_t g_stop = 0;

static void on_term(int sig) { (void)sig; g_stop = 1; }

static int64_t seconds(void) {
    struct timespec t = { 0 };
    clock_gettime(CLOCK_MONOTONIC, &t);
    return t.tv_sec;
}

/* ------------------------------- TX ----------------------------------- */
static void client_close(Client *c) {
    if (c->fd >= 0) close(c->fd);
    free(c->tx_buf);
    memset(c, 0, sizeof(*c));
    c->fd = -1;
}

/* Queues one frame behind those not sent yet, so frames never mix. A client
 * that has stopped reading is dropped, not waited for. */
static void client_send(Client *c, NetMsgType type, const uint8_t *payload, size_t n) {
    const size_t left = c->tx_len - c->tx_sent;
    uint8_t *buf = left + n > TX_MAX ? NULL : (uint8_t *)malloc(left + FD_NET_HEADER + n);
    if (!buf) {
        client_close(c);
        return;
    }
    if (left) memcpy(buf, c->tx_buf + c->tx_sent, left);
    NetHeader h = {FD_NET_MAGIC, FD_NET_VERSION, (uint8_t)type, (uint32_t)n, c->conn_id};
    fd_net_encode_header(buf + left, &h);
    memcpy(buf + left + FD_NET_HEADER, payload, n);
    free(c->tx_buf);
    c->tx_buf = buf;
    c->tx_len = left + FD_NET_HEADER + n;
    c->tx_sent = 0;
}

static bool signed_in(const Client *c) {
    char now[65];
    return c->user[0] && fd_staff_mark(g_store, c->user, now) && strcmp(now, c->mark) == 0;
}

/* The board around now, to one client or (NULL) to all of them who have signed in. */
static void send_snapshot(Client *to) {
    static Appointment rows[SNAP_ROWS];
    static uint8_t buf[FD_NET_MAX_PAYLOAD];
    size_t n = 0;
    fd_utc_t now = (fd_utc_t)time(NULL);
    if (fd_appt_list_window(g_store, now - 12 * 3600, now + 36 * 3600, rows, SNAP_ROWS, &n) != FD_OK) return;
    const size_t len = fd_net_snapshot_encode(buf, sizeof(buf), rows, n, (uint64_t)now);
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *const c = &g_clients[i];
        if (c->fd < 0 || (to && to != c) || !c->user[0]) continue;
        if (signed_in(c)) client_send(c, NET_MSG_SNAPSHOT, buf, len);
        else client_close(c);
    }
}

/* --------------------------- command apply ---------------------------- */
static NetAck apply_command(const uint8_t *payload, size_t len) {
    NetAck ack = { .status = (int32_t)FD_ERR_ARG, .message = "malformed" };
    NetCmdType type;
    NetCmdTransition tr = {0};
    NetCmdInsSet ins;
    const uint8_t *wire = NULL;
    Appointment a;
    Patient p;
    if (!fd_net_cmd_decode(0, payload, len, &type, &tr, &ins, &wire)) return ack;

    FdStatus st = FD_ERR_ARG;
    ack.appt_id = tr.appt_id;
    ack.new_ver = tr.expected_ver + 1u;
    if (type == NET_CMD_TRANSITION) {
        st = fd_visit_transition(g_store, tr.appt_id, tr.expected_ver, (VisitState)tr.next_visit, "LAN");
    } else if (type == NET_CMD_BOOK) {
        fd_net_appt_decode(wire, &a);
        /* a new visit starts without approval, whatever the client sent */
        a.preauth_approved = a.financial_waiver_signed = false;
        if (a.start_utc > 0 && a.start_utc < 4102444800 && a.end_utc >= a.start_utc + 300 &&
            a.end_utc <= a.start_utc + 8 * 3600 && a.operatory_id >= 1 &&
            a.operatory_id <= (uint32_t)fd_room_count(g_store) &&
            a.est_patient_cents >= 0 && a.est_patient_cents <= 100000000)
            st = fd_patient_get(g_store, a.patient_id, &p);
        if (st == FD_OK) st = fd_schedule_book(g_store, &a, &ack.appt_id);
        ack.new_ver = 0;
    } else if ((st = fd_appt_get(g_store, tr.appt_id, &a)) == FD_OK && type == NET_CMD_INS_SET) {
        st = fd_ins_transition(g_store, tr.appt_id, a.row_version, (InsuranceState)ins.ins_state, "LAN-EDI");
        ack.new_ver = a.row_version + 1u;
    } else if (st == FD_OK && (st = a.row_version == tr.expected_ver ? fd_txn_begin(g_store) : FD_ERR_STALE_VERSION) == FD_OK) {
        a.financial_waiver_signed = true; /* the entry and the waiver, or neither */
        st = fd_txn_end(g_store, fd_appt_update(g_store, &a, tr.expected_ver), "LAN", "WAIVER",
                        "appt=%lld financial responsibility waiver signed", (long long)tr.appt_id);
    }
    if (st != FD_OK) ack.new_ver = 0;
    ack.status = (int32_t)st;
    snprintf(ack.message, sizeof(ack.message), "%s",
             st == FD_OK && type == NET_CMD_WAIVER ? "WAIVER_SIGNED" : fd_status_str(st));
    return ack;
}

static void send_ack(Client *c, const NetAck *ack) {
    uint8_t buf[84];
    client_send(c, NET_MSG_ACK, buf, fd_net_ack_encode(buf, ack));
}

static void client_tx(Client *c);

/* Says why, as far as the socket takes it now, and hangs up. */
static void refuse(Client *c, const char *why) {
    NetAck ack = { .status = (int32_t)FD_ERR_DENIED };
    snprintf(ack.message, sizeof(ack.message), "%s", why);
    send_ack(c, &ack);
    if (c->fd >= 0) client_tx(c);
    client_close(c);
}

/* ------------------------------ sign-in -------------------------------- */
static void hello(Client *c) {
    char who[8], pin[256], digits[8];
    const bool read = !c->user[0] && fd_net_hello_decode(c->payload, c->header.payload_len, who, pin, digits);
    fd_wipe(c->payload, c->header.payload_len);
    if (!read) { refuse(c, "malformed"); return; }
    for (char *p = who; *p; p++) *p = (char)toupper((unsigned char)*p);
    const FdPin r = fd_staff_sign(g_store, who, pin, digits);
    fd_wipe(pin, sizeof(pin));
    if (r != FD_PIN_OK || !fd_staff_mark(g_store, who, c->mark)) {
        refuse(c, r == FD_PIN_WAIT ? "too many wrong tries: wait" : r == FD_PIN_DIGITS ? "the phone's six digits are missing or wrong"
                                                                                       : "those initials and that PIN do not match");
        return;
    }
    memcpy(c->user, who, sizeof(c->user));
    memcpy(g_store->user, who, sizeof(g_store->user));
    (void)fd_audit_append(g_store, "LAN", "SIGN_IN", "");
    g_store->user[0] = '\0';
    send_ack(c, &(NetAck){ .status = (int32_t)FD_OK, .message = "signed in" });
    if (c->fd >= 0) send_snapshot(c);
}

/* ------------------------------ RX pump ------------------------------- */
/* Reads on until n bytes are in buf. false: later, or the client is gone. */
static bool fill(Client *c, uint8_t *buf, size_t *pos, size_t n) {
    while (*pos < n) {
        const ssize_t got = read(c->fd, buf + *pos, n - *pos);
        if (got > 0) *pos += (size_t)got;
        else if (got == 0 || (errno != EINTR && errno != EAGAIN)) { client_close(c); return false; }
        else if (errno == EAGAIN) return false;
    }
    return true;
}

static void client_rx(Client *c) {
    for (;;) {
        if (c->hdr_pos < FD_NET_HEADER) {
            if (!fill(c, c->hdr, &c->hdr_pos, FD_NET_HEADER)) return;
            if (!fd_net_decode_header(c->hdr, &c->header)) { client_close(c); return; }
        }
        if (!fill(c, c->payload, &c->payload_pos, c->header.payload_len)) return;
        /* Full frame received. */
        if (c->header.msg_type == NET_MSG_HELLO) {
            hello(c);
            if (c->fd < 0) return;
        } else if (!signed_in(c)) {
            refuse(c, "sign in first");
            return;
        } else if (c->header.msg_type == NET_MSG_CMD) {
            memcpy(g_store->user, c->user, sizeof(g_store->user)); /* for the audit log */
            NetAck ack = apply_command(c->payload, c->header.payload_len);
            g_store->user[0] = '\0';
            send_ack(c, &ack);
            if (ack.status == (int32_t)FD_OK) send_snapshot(NULL);
            if (c->fd < 0) return; /* it reads nothing: dropped */
        }
        c->hdr_pos = 0;
        c->payload_pos = 0;
    }
}

static void client_tx(Client *c) {
    while (c->tx_sent < c->tx_len) {
        ssize_t n = write(c->fd, c->tx_buf + c->tx_sent, c->tx_len - c->tx_sent);
        if (n > 0) {
            c->tx_sent += (size_t)n;
        } else if (n < 0 && errno == EINTR) {
            continue;
        } else if (n < 0 && errno == EAGAIN) {
            return;
        } else {
            client_close(c);
            return;
        }
    }
}

/* -------------------------------- main -------------------------------- */
/* PINs are not encrypted on their way: only for this computer, elsewhere behind TLS. */
static int listen_here(int port) {
    const struct sockaddr_in at = { .sin_family = AF_INET, .sin_addr.s_addr = htonl(INADDR_LOOPBACK),
                                    .sin_port = htons((uint16_t)port) };
    const int fd = socket(AF_INET, SOCK_STREAM, 0), yes = 1;
    if (fd >= 0) setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof(yes));
    if (fd >= 0 && bind(fd, (const struct sockaddr *)&at, sizeof(at)) == 0 && listen(fd, 8) == 0) return fd;
    perror("fd_server");
    if (fd >= 0) close(fd);
    return -1;
}

static void let_in(void) {
    const int fd = accept(g_listen_fd, NULL, NULL), yes = 1;
    if (fd < 0) return;
    Client *c = g_clients;
    while (c < g_clients + MAX_CLIENTS && c->fd >= 0) c++;
    if (c == g_clients + MAX_CLIENTS) { close(fd); return; }
    *c = (Client){ .fd = fd, .conn_id = g_next_conn++, .since = seconds() };
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &yes, sizeof(yes));
    (void)fcntl(fd, F_SETFL, O_NONBLOCK); /* nobody may hold up the others */
    printf("[fd_server] client %llu connected\n", (unsigned long long)c->conn_id);
}

/* Waits for something to happen, and does it. False: poll() itself failed. */
static bool turn(void) {
    struct pollfd p[MAX_CLIENTS + 1] = { { g_listen_fd, POLLIN, 0 } };
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *const c = &g_clients[i];
        if (c->fd >= 0 && !c->user[0] && seconds() - c->since >= HELLO_S) client_close(c); /* has not said who it is */
        p[i + 1] = (struct pollfd){ c->fd, (short)(POLLIN | (c->tx_sent < c->tx_len ? POLLOUT : 0)), 0 }; /* -1 is left out */
    }
    if (poll(p, MAX_CLIENTS + 1, 500) < 0) return errno == EINTR;
    if (p[0].revents & POLLIN) { let_in(); return true; } /* the places have changed: look again */
    for (int i = 0; i < MAX_CLIENTS; i++) {
        Client *const c = &g_clients[i]; /* what one sends can have another dropped on the way */
        const short now = p[i + 1].revents;
        if (c->fd >= 0 && now & (POLLERR | POLLHUP | POLLNVAL)) client_close(c);
        if (c->fd >= 0 && now & POLLOUT) client_tx(c);
        if (c->fd >= 0 && now & POLLIN) client_rx(c);
    }
    return true;
}

int main(int argc, char **argv) {
    const char *db = "frontdesk.db";
    int port = 8787;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--db") == 0 && i + 1 < argc) db = argv[++i];
        else if (strcmp(argv[i], "--port") == 0 && i + 1 < argc) port = atoi(argv[++i]);
        else port = 0;
    }
    if (port < 1 || port > 65535) {
        fprintf(stderr, "fd_server [--db FILE] [--port 1-65535]\n");
        return 2;
    }
    g_store = fd_store_sqlite_open(db);
    if (!g_store) {
        fprintf(stderr, "[ERR] cannot open %s\n", db);
        return 1;
    }
    g_store->net = true;
    const bool anybody = fd_staff_count(g_store) > 0;
    if (!anybody) fprintf(stderr, "[ERR] nobody can sign in yet: add a person in fd_tui first (A, Sign-in)\n");
    if (!anybody || (g_listen_fd = listen_here(port)) < 0) {
        fd_store_close(g_store);
        return 1;
    }
    signal(SIGPIPE, SIG_IGN);
    signal(SIGTERM, on_term);
    signal(SIGINT, on_term);
    for (int i = 0; i < MAX_CLIENTS; i++) g_clients[i].fd = -1;
    printf("[fd_server] listening on 127.0.0.1:%d db=%s\n", port, db);
    fflush(stdout);

    fd_utc_t backed_up = 0; /* now, and at every midnight */
    while (!g_stop) {
        const fd_utc_t today = fd_local_day((fd_utc_t)time(NULL), 0);
        char err[1200];
        if (today != backed_up && fd_store_daily_backup(g_store, false, err, sizeof(err)) != FD_OK)
            fprintf(stderr, "[ERR] no backup today: %s\n", err);
        backed_up = today;
        if (!turn()) break;
    }
    for (int i = 0; i < MAX_CLIENTS; i++) client_close(&g_clients[i]);
    close(g_listen_fd);
    fd_store_close(g_store);
    printf("[fd_server] stopped\n");
    return 0;
}
