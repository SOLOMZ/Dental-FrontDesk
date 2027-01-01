/*
 * fd_protocol.h - Length-prefixed wire protocol for LAN sync between
 * fd_server (single-writer daemon) and front-desk clients (fd_tui).
 *
 * Explicit 16-byte
 * little-endian header, fixed-layout pointer-free payloads, hard payload
 * cap, byte-serialized integers (no raw struct casts -> no padding leaks).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fd_entities.h"
#include "fd_types.h"

#define FD_NET_MAGIC       0xFD02u
#define FD_NET_VERSION     2u /* 2: nothing before NET_MSG_HELLO */
#define FD_NET_HEADER      16u
#define FD_NET_MAX_PAYLOAD 65536u
#define FD_NET_MAX_CLIENTS 16

/* Wire record size for one serialized Appointment (see protocol.c). */
#define FD_NET_APPT_WIRE 72u

typedef enum {
    NET_MSG_HELLO = 1,     /* client -> server, first of all: initials, PIN
                            * and the phone's digits ("" = has none). The
                            * answer is an ACK, and a snapshot if it is OK;
                            * else the connection is closed.              */
    NET_MSG_SNAPSHOT = 2,  /* server -> clients: full board snapshot      */
    NET_MSG_CMD = 3,       /* client -> server: typed command             */
    NET_MSG_ACK = 4        /* server -> client: command result            */
} NetMsgType;

typedef enum {
    NET_CMD_TRANSITION = 1, /* advance visit state (with expected version) */
    NET_CMD_BOOK = 2,       /* book appointment (full wire record)         */
    NET_CMD_WAIVER = 3,     /* sign financial waiver on appointment        */
    NET_CMD_INS_SET = 4     /* set insurance state (EDI result write-back)  */
} NetCmdType;

typedef struct {
    uint16_t magic;
    uint8_t  version;
    uint8_t  msg_type;
    uint32_t payload_len;
    uint64_t conn_id;
} NetHeader;

/* Command payloads (fixed layout, little-endian on the wire). */
typedef struct {
    int64_t  appt_id;
    uint32_t expected_ver;
    uint8_t  next_visit;
} NetCmdTransition;

typedef struct {
    int64_t  appt_id;
    uint32_t expected_ver;
    uint8_t  ins_state;
} NetCmdInsSet;

typedef struct {
    int32_t  status;      /* FdStatus */
    int64_t  appt_id;
    uint32_t new_ver;
    char     message[64];
} NetAck;

/* Snapshot payload layout:
 *   u32 row_count
 *   u32 now_utc (low 32) -- sent as u64
 *   then row_count * FD_NET_APPT_WIRE bytes
 */
typedef struct {
    uint32_t row_count;
    uint64_t now_utc;
    /* followed by row_count wire records */
} NetSnapshotHead;

/* Codec: encode/decode with explicit byte order. Return false on any
 * malformed input (length mismatch, bad magic, oversize payload). */
void fd_net_encode_header(uint8_t out[FD_NET_HEADER], const NetHeader *h);
bool fd_net_decode_header(const uint8_t in[FD_NET_HEADER], NetHeader *h);

size_t fd_net_appt_encode(uint8_t out[FD_NET_APPT_WIRE], const Appointment *a);
bool fd_net_appt_decode(const uint8_t in[FD_NET_APPT_WIRE], Appointment *a);

/* Three texts, each with its \0. 0 = does not fit. */
size_t fd_net_hello_encode(uint8_t *out, size_t cap, const char *initials, const char *pin, const char *digits);
bool   fd_net_hello_decode(const uint8_t *in, size_t len, char initials[8], char pin[256], char digits[8]);

size_t fd_net_snapshot_encode(uint8_t *out, size_t cap,
                              const Appointment *rows, size_t row_count,
                              uint64_t now_utc);
size_t fd_net_snapshot_decode(const uint8_t *in, size_t len,
                              NetSnapshotHead *head, Appointment *rows,
                              size_t cap, size_t *row_count);

size_t fd_net_cmd_encode(uint8_t *out, size_t cap, NetCmdType type,
                         const void *payload);
bool fd_net_cmd_decode(uint8_t msg_type, const uint8_t *in, size_t len,
                       NetCmdType *type, NetCmdTransition *tr,
                       NetCmdInsSet *ins, const uint8_t **appt_wire);

size_t fd_net_ack_encode(uint8_t out[84], const NetAck *ack);
bool fd_net_ack_decode(const uint8_t *in, size_t len, NetAck *ack);