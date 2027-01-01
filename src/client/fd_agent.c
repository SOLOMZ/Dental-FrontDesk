/* fd_agent.c - tool loop, tools and cost control. See fd_agent.h. */
#define _POSIX_C_SOURCE 200809L

#include <dirent.h>
#include <math.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>

#include "fd_agent.h"
#include "fd_clinic.h"
#include "fd_domain.h"
#include "fd_json.h"
#include "fd_host.h"
#include "fd_lang.h"
#include "fd_llm.h"
#include "fd_net.h"
#include "fd_sha256.h"
#include "fd_vault.h"

#define MAX_STEPS     24            /* model calls per user turn           */
#define HELPER_STEPS  8             /* and of a helper                     */
#define MAX_TASKS     ((int)(sizeof(((FdAgent *)0)->task) / sizeof(char *)))
#define MAX_BAD       6             /* failed steps in a row, then stop    */
#define MAX_OPS       64            /* operations per act call             */
#define MAX_PARAMS    16
#define HISTORY_BYTES (120u * 1024u)/* ~30k tokens, then it is summed up   */
#define RESULT_CAP    6000          /* one tool result                     */

/* Who the audit log names. "DESK" while fd_desk_act runs; one thread only. */
static const char *s_actor = "AGENT";
static bool s_few; /* the operations of an outside model, likewise: see fd_agent_outside */

bool fd_agent_outside(const FdAgentCfg *c) { return !c->outside_all && !fd_chat_llm_is_local(&c->llm); }
static bool few(const FdAgent *a) { return fd_agent_outside(&a->cfg); }

#include "parts/agent_words.c"     /* The short words of a dental office, and their codes */
#include "parts/agent_ops.c"       /* The operations of the agent on the clinic's records */
#include "parts/agent_who.c"       /* How a name becomes a patient's number, and what one operation does */
#include "parts/agent_query.c"     /* Looking things up */
#include "parts/agent_prompt.c"    /* What the model is told */
#include "parts/agent_setup.c"     /* Ready-made tasks (/1 to /6), settings of the agent, what a service costs */
#include "parts/agent_talk.c"      /* The conversation */
#include "parts/agent_check.c"     /* Is that what the person said? A small model's wishes are compared with the words before anything is saved */
#include "parts/agent_loop.c"      /* The loop */
#include "parts/agent_helpers.c"   /* Helpers */
