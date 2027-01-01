/* fd_host.h - the models of one computer for the others of the clinic.
 *
 * The program fd_host serves them over HTTPS in OpenAI's shape. Nobody signs
 * its certificate: the pairing code that it shows carries the start of its
 * key's hash (75 bits) and the access key (50 bits), 25 letters that are typed
 * once. The other computer finds it by itself on the same network, asks for the
 * whole hash, compares it with the code, and sends nothing to any other key. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "fd_chat.h"

#define FD_HOST_PORT 8788
#define FD_HOST_CHAT "/v1/chat/completions"
#define FD_HOST_SPEECH "/v1/audio/transcriptions"
/* The address of the provider "host"; the true one is found by the code. */
#define FD_HOST_URL "https://0.0.0.0:8788" FD_HOST_CHAT
static inline bool fd_host_is(const FdChatLlm *l) { return strcmp(l->url, FD_HOST_URL) == 0; }

/* A question and its answer by UDP; the question is as long as the answer may
 * be, so that nobody gains by asking in another's name. */
#define FD_HOST_ASK "FDHOST?1"
#define FD_HOST_HERE "FDHOST!1 " /* port, hash in hex */
#define FD_HOST_ASK_LEN 192

enum { FD_CODE_PIN = 15, FD_CODE_KEY = 10, FD_CODE = FD_CODE_PIN + FD_CODE_KEY };

typedef struct {
    char code[FD_CODE + 1]; /* letters only                                */
    char key[FD_CODE_KEY + 1]; /* its end, the access key                  */
    char base[160];         /* "https://192.168.1.5:8788"                  */
    char pin[64];           /* for fd_curl_pin                             */
    char name[64];          /* of the computer                             */
    char model[64];         /* the language model it runs                  */
} FdHost;

/* n letters (5 bits each) of data. */
void fd_host_letters(const uint8_t *data, size_t n, char *out);
/* "ABCDE-FGHJK-..." */
void fd_host_pretty(const char *code, char out[FD_CODE + 5]);
void fd_host_pin(const uint8_t hash[32], char out[64]);

/* Takes what a person typed, CODE or CODE@ADDRESS[:PORT], and finds, checks and
 * asks that computer; without an address on this network only. Blocks for some
 * seconds. err says what to do. */
bool fd_host_join(const char *typed, FdHost *h, char *err, size_t errcap);

/* The same, but the computer once found is remembered; again = it does not
 * answer any more, so look anew. */
bool fd_host_ready(const char *typed, bool again, FdHost *h, char *err, size_t errcap);

/* What came of the last search, at once. h and why may be NULL. */
typedef enum { FD_HOST_OFF = 0, FD_HOST_LOOKING, FD_HOST_FOUND, FD_HOST_LOST } FdHostState;
FdHostState fd_host_state(FdHost *h, char *why, size_t cap);

/* False if this cannot be a code: wrong letters, or not 25 of them. */
bool fd_host_code_ok(const char *typed);
