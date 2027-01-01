/* fd_chat.h - changes to patients and appointments as JSON operations, and the way
 * to the language models. The conversation itself is in fd_agent.h.
 *
 * An operation that changes a record names it twice, by number and by the name it
 * expects there, so a wrong number hits nobody. Everything goes the way a person's
 * own change goes: no double booking, only the allowed changes of state, the 48 h
 * pre-authorization stop, row_version, an entry in the audit log. */
#ifndef FD_CHAT_H
#define FD_CHAT_H

#include <stdbool.h>
#include <stddef.h>

#include "fd_net.h"
#include "fd_store.h"

#define FCHAT_MAX_OPS    32
#define FCHAT_REPLY_CAP  (256u * 1024u) /* LLM response cap */
#define FCHAT_MSG_CAP    4096           /* what a person types at once */
#define FCHAT_SNAP_CAP   8192           /* snapshot/system buffer */

/* Appends to out[*n..cap); false, and *n as it was, when it does not fit. */
bool fd_chat_sbadd(char *out, size_t cap, size_t *n, const char *fmt, ...);

typedef enum { /* from UPDATE_PATIENT on: changes to something that is there */
    FCHAT_OP_ADD_PATIENT, FCHAT_OP_ADD_APPT, FCHAT_OP_UPDATE_PATIENT, FCHAT_OP_DELETE_PATIENT,
    FCHAT_OP_UPDATE_APPT, FCHAT_OP_SET_STATUS, FCHAT_OP_DELETE_APPT, FCHAT_OPS
} FdChatOpKind;

#define FCHAT_F_PHONE    2u /* bits of set_fields and clear_fields */
#define FCHAT_F_DOB      4u
#define FCHAT_F_ALLERGIES 8u

typedef struct {
    FdChatOpKind kind;
    fd_id_t  id;                    /* the patient or appointment */
    fd_id_t  patient_id;            /* add_appointment: whose, */
    Patient  p;                     /* or p.name; otherwise what to store */
    unsigned set_fields, clear_fields;
    char     date[16], time_[8];    /* clinic time; "" = as it is */
    int64_t  duration_min, operatory, provider; /* 0 = as it is, or the usual */
    char     procedure[16];
    int64_t  est_dollars;           /* -1 = as it is, or 0 */
    int      status, expect_status; /* VisitState, -1 = none */
    char     expect_name[64];
} FdChatOp;

/* One operation from its JSON object; false with the reason in err. */
bool fd_chat_op(const JNode *o, FdChatOp *op, char *err, size_t cap);
/* Checks it against the records and carries it out, inside the caller's transaction:
 * roll back when this is not FD_OK. res = what was done, or why not. */
FdStatus fd_chat_apply(FdStore *store, const FdChatOp *op, const char *actor, char *res, size_t cap);

/* Names and appointments for the first prompt, so that the model need not guess a
 * number: no phone, date of birth or allergies. */
FdStatus fd_chat_build_snapshot(FdStore *store, char *out, size_t cap);

/* ---- LLM transport (needs curl; resolve is pure and unit-tested) ---- */

/* Fine tuning, by the numbers of fd_llm_opt in fd_llm.h. */
enum { FD_OPT_TEMP, FD_OPT_TOP_P, FD_OPT_TOP_K, FD_OPT_MIN_P, FD_OPT_REPEAT, FD_OPT_FREQ,
       FD_OPT_PRESENCE, FD_OPT_SEED, FD_OPT_MAX, FD_OPT_GPU, FD_OPT_THREADS, FD_OPTS };

typedef struct {
    char url[256];
    char model[64];
    char api_key[256];
    char pin[64];   /* only this key answers there, see fd_curl_pin       */
    char host[192]; /* provider "host": the code of the other computer, or
                       CODE@ADDRESS, see fd_host.h                        */
    bool anthropic; /* Anthropic Messages wire format vs OpenAI chat */
    long timeout_s; /* longest silence before giving up; <=0 = 300 */
    /* only for the built-in one, see fd_llm.h */
    char file[256]; /* the model (.gguf); "" = the largest that suits     */
    int  ctx;       /* tokens it can remember; 0 = FD_LLM_CTX             */
    bool cpu;       /* leave the graphics card alone                      */
    bool eyes;      /* it has to look at a picture: set by the one who asks */
    char opt[FD_OPTS][12]; /* numbers as they are typed; "" = the usual   */
} FdChatLlm;

/* The models by name:
 *   built-in  llama.cpp, run by FrontDesk itself: fd_llm.h     (local, default)
 *   claude    https://api.anthropic.com/v1/messages            (cloud)
 *   openai    https://api.openai.com/v1/chat/completions       (cloud)
 *   ollama    http://127.0.0.1:11434/v1/chat/completions       (local)
 *   llama.cpp http://127.0.0.1:8080/v1/chat/completions        (local)
 *   lmstudio  http://127.0.0.1:1234/v1/chat/completions        (local)
 *   vllm      http://127.0.0.1:8000/v1/chat/completions        (local)
 *   host      another computer that runs fd_host: fd_host.h    (local) */
void fd_chat_preset_list(char buf[], size_t cap);

/* Resolve a --model / /model spec: preset name, raw URL, "name:model",
 * "built-in:FILE" or "host:CODE". URL must be http(s):// with no whitespace/control/quote
 * characters (argv-safe, header-safe). Default preset: built-in. */
FdStatus fd_chat_llm_resolve(const char *spec, FdChatLlm *out);

/* True when only computers of our own see the text: a loopback http:// URL, or
 * the one we are paired with. */
bool fd_chat_llm_is_local(const FdChatLlm *llm);

/* Fill api_key from the environment: ANTHROPIC_API_KEY / OPENAI_API_KEY for
 * those vendors' own hosts, else FD_CHAT_KEY. */
void fd_chat_env_key(FdChatLlm *llm);

/* POSTs a request made with "stream":true and hands the thoughts and the answer
 * to on (may be NULL) as they are written; on returning false stops it. out gets
 * the complete response as one JSON body. FD_ERR_ARG with err explaining: no
 * curl, no connection, timeout, HTTP error, broken off, stopped. */
FdStatus fd_chat_llm_complete(const FdChatLlm *llm, const char *request_json,
                              FdTokOn on, void *ud, char *out, size_t cap,
                              char *err, size_t errcap);

#endif /* FD_CHAT_H */
