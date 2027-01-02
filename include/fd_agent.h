/* fd_agent.h - the LLM harness that runs the clinic.
 *
 * Two tools cover the clinic: `query` (one read-only SELECT, or a built-in
 * report) and `act` (an atomic batch of clinic operations). `backup` copies all of
 * it, once a person has typed the clinic's password. `read`, `find`,
 * `write` and `edit` join them once a person has opened a folder or a file of
 * this computer, see fd_work.h. The agent never talks to the model itself; the
 * host drives it:
 *
 *   fd_agent_user(a, text);
 *   while (a->state == FD_AGENT_NEED_LLM) {
 *       body = fd_agent_request(a);
 *       if (!fd_agent_cached(a, resp, cap)) fd_chat_llm_complete(...);
 *       fd_agent_feed(a, resp);        // runs tools, or asks to confirm
 *       if (a->state == FD_AGENT_SPLIT) { fd_agent_split(a); fd_agent_joined(a); }
 *       if (a->state == FD_AGENT_CONFIRM) fd_agent_confirm(a, yes);   // a->pass: fd_agent_pass before a yes
 *   }
 *
 * Another tool, `split`, gives up to 8 questions to helpers: agents of their
 * own that think side by side, as many at once as the memory allows. They have
 * a connection to the database that cannot write, so whatever they read or are
 * told, only the agent itself proposes changes, and only a person's yes to the
 * text on the screen makes them (tests/test_safety.c tries to get round it).
 *
 * Cost design: tools + system prompt are byte-identical on every request and
 * history is append-only, so provider prefix caches (and local KV caches)
 * hit; the date goes in the user turn. Whole answers are also replayed from
 * the clinic db for a day: a request body contains every tool result it
 * depends on, so an identical body means unchanged data.
 *
 * A conversation that outgrows the model's window is made shorter. For a model of the clinic
 * the program does it, at once and without asking it (`shrink`): small ones lost the thread
 * over their own summaries. A service sums it up itself (`fold`): one more request, which hosts
 * send like any other.
 *
 * Beside the messages in the model's own form, each question is kept in nobody's form (`talk`):
 * what was asked, done and answered, and who may hear of it. From that fd_agent_switch tells
 * another model the conversation so far, and /resume and the list of earlier ones live on it.
 *
 * A model that is not on this computer, nor on another one of the clinic, is an
 * outside one. Unless a person allows more, it has an agent of its own kind: no SQL,
 * no reports, no files, no helpers, only a look-up of names and visit times and the
 * operations of the appointment book, whose answers are cleared of all else; and
 * long numbers, birth dates and e-mail addresses are taken out of what is typed.
 *
 * The folder agent/ beside the database belongs to the clinic's people:
 * instructions.md is told to the agent every time, NAME.md is a task /NAME.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "fd_voice.h"
#include "fd_chat.h"
#include "fd_json.h"
#include "fd_store.h"
#include "fd_work.h"

typedef enum {
    FD_AGENT_IDLE = 0,  /* reply holds the final answer (or the error)   */
    FD_AGENT_NEED_LLM,  /* send fd_agent_request() to the model          */
    FD_AGENT_CONFIRM,   /* plan holds changes a person must approve      */
    FD_AGENT_SPLIT      /* helpers have questions to look up, or a scan is to be read:
                           fd_agent_split, then fd_agent_joined          */
} FdAgentState;

/* Which changes the agent may make without a person's yes. */
enum { FD_AUTO_OFF = 0,  /* none: every change is shown first               */
       FD_AUTO_ROUTINE,  /* all but money, deletes and attestations         */
       FD_AUTO_ALL };    /* all; the audit log still names each one         */

/* May it think, and are the thoughts shown? */
enum { FD_THINK_OFF = 0,
       FD_THINK_AUTO,    /* a local model only so long: fd_llm_think */
       FD_THINK_ON };

typedef struct {
    FdChatLlm llm;
    int  effort;        /* index into fd_agent_effort_name; 0 = low      */
    int  autopilot;     /* FD_AUTO_*                                      */
    int  think;         /* FD_THINK_*                                     */
    bool contact;       /* let the model read phone/dob/allergies/ids    */
    bool outside_all;   /* an outside model gets more than names and times; this
                           holds for the one provider it was said for    */
    bool any_tls;       /* ordinary connections will do as well: fd_net.h */
    bool cache;         /* replay identical requests from the clinic db  */
    int  share;         /* provider "host" is this computer: 1 = its models
                           serve this network too, 2 = the internet as well */
    FdVoiceCfg voice;   /* speech to text                                */
    FdPlace place[FD_PLACES]; /* folders and files it may use, always    */
} FdAgentCfg;

typedef struct FdAgent {
    FdStore     *store;
    FdAgentCfg   cfg;
    FdAgentState state;
    bool   failed;           /* last turn ended in an error              */
    bool   wrote;            /* this turn changed the database           */
    uint64_t made;           /* the lines of ASKED that were carried out in this turn */
    bool   unthought;        /* the last answer came without thinking   */
    bool   blunt;            /* it only thought: ask again without that  */
    char   reply[65536];     /* assistant text for the user              */
    char   plan[16384];      /* CONFIRM: each op, and under it what changes */
    bool   pass;             /* CONFIRM: a backup, and nothing else: a yes needs fd_agent_pass */
    bool   backed;           /* and that backup was made                  */
    FdStr  msgs;             /* append-only JSON messages, no brackets   */
    FdStr  body;             /* last request                             */
    char  *held;             /* response whose tool calls await confirm  */
    uint64_t shown;          /* bit i: tool call i is on the plan        */
    uint16_t plan_len[64];   /* and how much of its text                 */
    bool   reader;           /* a helper: looks things up, changes nothing */
    char  *task[8];          /* SPLIT: the helpers' questions            */
    int    n_tasks;
    bool   look;             /* SPLIT: a file in held takes a while to read */
    char  *typed;            /* SPLIT: or one that the person points to in this */
    FdStr  found;            /* and what they answered                   */
    double owed[5];          /* their tokens in, cached, written, out; $ */
    char   key[65];          /* answer-cache key of the last request     */
    bool   replayed;         /* last response came from the cache        */
    char   did[2048];        /* tool calls since the host last cleared it, one a line:
                                what was asked and what came of it       */
    int    steps;            /* model calls this user turn               */
    int    bad;              /* steps in a row in which nothing worked   */
    char   locked[200];      /* a file met in this turn that needs a password */
    bool   secret;           /* a password is in msgs: nothing of it goes to the disk */
    uint64_t front;          /* the tools and instructions that msgs follow */
    uint64_t past[32];       /* the last calls of this turn with their results */
    unsigned n_past;
    /* session totals */
    long long tok_in, tok_cached, tok_written, tok_out;
    int    replays;
    double usd;
    char   stock_told[256];  /* stock alert last put under an answer         */
    FdWork   work;           /* what is open to it now                      */
    uint64_t work_told;      /* and what of that the model knows            */
    size_t cut;              /* the newest message begins here in msgs      */
    size_t now;              /* and here the present question               */
    size_t room;             /* bytes that the model turned out to take; 0 = as its settings say */
    unsigned shrunk;         /* how often something of msgs was left out    */
    FdStr  talk;             /* the conversation, a line of JSON for each question: agent_talk.c */
    size_t kept;             /* so much of it is in the database ...        */
    fd_id_t talk_id;         /* ... under this number, 0 = nothing yet      */
    FdStr  q, calls, said;   /* the present question, for talk: its words, what was done, the answer */
    char   head[80];         /* and how its line begins                     */
    size_t plain;            /* so much of reply is the model's: the rest it must not see */
    fd_id_t about;           /* the patient they talk about, 0 = none or several */
    bool   named;            /* and the present question says so            */
    bool   fold;             /* the next request sums up all before cut     */
    bool   tried, saved;     /* in this turn a change was not made; one was  */
    bool   doubted;          /* the last one was sent back to the model      */
    fd_id_t whose;           /* the patient last looked up in this turn      */
    char   nobody[80];       /* a name that was looked for in this turn and is no patient's */
    char   asked[2048];      /* what the person wrote, for after that       */
    char   task_name[200];   /* or "/recall only children", when that stands for a longer text */
} FdAgent;

const char *fd_agent_effort_name(int i);          /* wraps; low medium high */

/* Model price in $/MTok; false when unknown. Local models are free. */
bool fd_agent_price(const FdChatLlm *llm, double *in, double *cached,
                    double *out);

bool fd_agent_thinks(const FdAgentCfg *cfg);

/* Is this an outside model that gets names and visit times only? */
bool fd_agent_outside(const FdAgentCfg *cfg);

/* Settings live in the clinic db; the API key is never written there. */
void fd_agent_cfg_load(FdStore *store, const char *spec, FdAgentCfg *out);
void fd_agent_cfg_save(FdStore *store, const FdAgentCfg *cfg);
void fd_agent_places_save(FdStore *store, const FdAgentCfg *cfg); /* the folders alone */

/* Another model for when first does not answer and nobody is there to choose: the one that people here
 * asked most, on this computer or another one of the clinic, never an outside one. False: there is none. */
bool fd_agent_second(FdStore *store, const FdChatLlm *first, FdChatLlm *out);

void fd_agent_init(FdAgent *a, FdStore *store, const FdAgentCfg *cfg);
void fd_agent_free(FdAgent *a);
void fd_agent_reset(FdAgent *a);                  /* forget the conversation */

/* Another model, or other settings of what it may see, in the middle of a conversation: it is told what there was
 * so far, as much as it may see and has room for. A plan that waits is declined. Returns how many questions it does
 * not hear of, because they are not for it: they stay, for the next one that may. */
int  fd_agent_switch(FdAgent *a, const FdAgentCfg *cfg);
/* The conversation so far: on(who, text) for each side of it, who = \1 the person, \2 the agent. */
void fd_agent_tell(const FdAgent *a, void (*on)(char who, const char *text));

/* Start a user turn. "/morning" style routine names expand to their task, and
 * @path opens a file or folder. /compact makes the conversation shorter, /resume goes
 * back to the last one fd_agent_keep kept, /resume 12 to that one of fd_talk_list: the state is IDLE at once.
 * A plan still awaiting confirmation is declined first. */
void fd_agent_user(FdAgent *a, const char *text);
/* What a person writes while the agent works goes along with the next request.
 * False: not now, keep it until the turn is over. */
bool fd_agent_add(FdAgent *a, const char *text);
void fd_agent_keep(FdAgent *a);                   /* for /resume and the list: when IDLE */
const char *fd_agent_request(FdAgent *a);         /* NULL on OOM */
/* What the next request will begin with, for a model to read ahead; asks for one
 * word. From malloc; NULL while the agent is at work. */
char *fd_agent_warm(FdAgent *a);
bool fd_agent_cached(FdAgent *a, char *resp, size_t cap);
void fd_agent_feed(FdAgent *a, const char *resp);
/* The password of the clinic, typed by a person: is it right? Until it was, a yes to a backup is a no. */
bool fd_agent_pass(FdAgent *a, const char *password);
void fd_agent_confirm(FdAgent *a, bool yes);
void fd_agent_fail(FdAgent *a, const char *why);  /* transport error */

/* Runs the helpers and waits for them, on any thread; the agent is not to be
 * touched meanwhile. on (may be NULL) hears that there are some, and stops them
 * by returning false. Then fd_agent_joined, on the agent's own thread. */
void fd_agent_split(FdAgent *a, FdTokOn on, void *ud);
void fd_agent_joined(FdAgent *a);
int  fd_agent_lanes(const FdAgent *a);            /* helpers at the same time */

/* One operation, as in the act tool, typed in by a person: the same checks and
 * the same audit, under "DESK". res says what happened, or why not. */
bool fd_desk_act(FdStore *store, const char *json, char *res, size_t cap);

/* A whole list of them, all or nothing. Without commit nothing is kept and res
 * is the plan, one operation a line (empty when it is too long for res). */
bool fd_desk_ops(FdStore *store, const char *json, bool commit, char *res,
                 size_t cap);

/* Built-in routines, then the clinic's own: name + one-line description, NULL
 * past the end. Good until the next call. */
const char *fd_agent_routine(FdStore *store, size_t i, const char **desc);

/* The folder agent/, made with a how-to in it if need be. */
bool fd_agent_own(FdStore *store, char *dir, size_t cap);
