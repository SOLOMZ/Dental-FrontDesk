/* fd_llm.h - a language model on this computer without another program's help.
 *
 * llama.cpp's llama-server lies in the folder llm/ beside the programs. It is
 * started as a child for one GGUF file, on a port and with a key that only we
 * know, and it ends with us, even when we are killed. It fits the model to the
 * graphics card by itself, puts the rest on the processor, and lets go of the
 * memory after half an hour without a question.
 *
 * Loading takes seconds, so everything here returns at once and a thread does
 * the work; fd_llm_state() tells how far it is. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "fd_chat.h"
#include "fd_json.h"

/* The address of the provider "built-in". No server can have port 0. */
#define FD_LLM_URL "http://127.0.0.1:0/v1/chat/completions"
#define FD_LLM_CTX 16384 /* tokens, unless the settings say otherwise */

typedef enum { FD_LLM_OFF = 0, FD_LLM_LOADING, FD_LLM_READY,
               FD_LLM_STOPPING, /* its memory is not free yet */
               FD_LLM_FAILED } FdLlmState;

bool fd_llm_is(const FdChatLlm *l);   /* is it the built-in one? */
void fd_llm_name(FdChatLlm *l);       /* l->model from l->file */

/* The numbers that may be set for a model, in the order of FD_OPT_*. */
typedef struct {
    const char *name;     /* in a request, or of llama-server's option */
    const char *label, *usual, *hint;
    double lo, hi, step;  /* a whole step takes whole numbers only */
    double first;         /* what the first press of an arrow gives */
    char   where;         /* 'a' every service with this wire format, 'l' only
                             local servers, 's' when the built-in one starts */
} FdLlmOpt;
extern const FdLlmOpt fd_llm_opt[FD_OPTS];
bool fd_llm_opt_ok(int i, const char *v);          /* "" or a number in its range */
void fd_llm_opt_json(const FdChatLlm *l, FdStr *b); /* ,"top_p":0.9 ... */

/* What a model we know gets where the settings say nothing; "" = not sent. And
 * how many tokens it may think before each step, so that it does not go round in circles. */
const char *fd_llm_usual(const FdChatLlm *l, int i);
int fd_llm_think(const FdChatLlm *l);

/* The chat models (.gguf) in the usual folders. Reads the start of each file. */
size_t fd_llm_models(char (*out)[256], size_t max);

/* How a request begins that only makes a model read what it will need again. */
#define FD_WARM "{\"max_tokens\":1,"

/* Loads l->file ("" = the largest model that suits this computer), in place of
 * another one; nothing happens when it is loaded or loading. warm, if any, is a
 * request (from malloc, ours from now on) that is sent as soon as it is ready:
 * the model has then read its instructions before the first question. */
void fd_llm_start(const FdChatLlm *l, char *warm);

/* After an answer: reads the conversation again, as the next question will show it to
 * the model (the template of some leaves out in older turns what it wrote in the last),
 * while the person reads. warm as above. Nothing happens when no model is loaded. */
void fd_llm_ahead(char *warm);

/* The folder where it keeps what the model has made of its instructions, so that it
 * reads them only once: one file of 50 to 300 MB, without a word of a patient.
 * Before the first start; without it nothing is kept. */
void fd_llm_keep(const char *dir);
void fd_llm_stop(void);               /* OFF once the memory is free */
FdLlmState fd_llm_state(char *why, size_t cap); /* why = the reason for FAILED */

/* The name of the model file that was last loaded, "" = none yet. */
void fd_llm_file(char *out, size_t cap);

/* Megabytes that must be free for the model last loaded to fit whole; 0 = none
 * was loaded yet. */
long fd_llm_need(void);

/* Questions it answers at the same time: 1 where memory is short. */
int fd_llm_lanes(void);

/* Megabytes other programs could still take on this computer. */
long fd_mem_free_mb(void);

/* Starts it if need be and waits. run = l with its address and key. false with
 * err when it cannot be loaded, or when on returns false. */
bool fd_llm_ready(const FdChatLlm *l, FdChatLlm *run, FdTokOn on, void *ud,
                  char *err, size_t errcap);

extern void (*fd_llm_changed)(void);  /* called from the thread at every change */
