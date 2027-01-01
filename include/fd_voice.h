/* fd_voice.h - speech to text.
 *
 * The program fd_voice records and transcribes, so that the front desk itself
 * stays small and a speech model can neither slow it down nor crash it. The
 * front desk starts it at the first dictation and talks to it over pipes, one
 * line each way:
 *
 *   to it:    engine auto|local|provider    file PATH    url URL
 *             model NAME    key KEY    lang ar|en
 *             host CODE     provider: another computer of ours, fd_host.h
 *             tls safe|any  provider: which connections will do, fd_net.h
 *             start    stop    cancel
 *             wav PATH      the next start reads this file, no microphone
 *             hold          start records, but loads no model until: go
 *   from it:  using WHAT     which engine and model it chose
 *             room MB 0|1    memory left where its model is; 1 = on a graphics card
 *             rec            it listens (perhaps while the model still loads)
 *             level 0-9      how loud
 *             part TEXT      what it has understood so far
 *             text TEXT      the final text; the dictation is over
 *             err TEXT       the dictation is over without a text
 *
 * It ends when its input closes, at once and with its model, or after three idle minutes so that a model
 * does not hold memory for nothing. */
#pragma once

#include <stdbool.h>

typedef enum { FD_VOICE_AUTO = 0, FD_VOICE_LOCAL, FD_VOICE_PROVIDER } FdVoiceEngine;

typedef struct {
    int  engine;        /* FD_VOICE_*; auto = local on a dedicated GPU      */
    char file[256];     /* speech model (.gguf); "" = look for one          */
    char url[256];      /* provider: an OpenAI-shaped .../transcriptions    */
    char model[64];
    char key[256];      /* never saved                                      */
    char host[192];     /* provider: fd_host's code instead of url, key     */
    char lang[8];       /* what is spoken: "ar", "en"                       */
} FdVoiceCfg;

#define FD_VOICE_MAX_S 180  /* the longest dictation */
#define FD_VOICE_LINE 8192  /* the longest line */

const char *fd_voice_engine_name(int engine); /* "auto", "local", "provider" */
void fd_voice_service(FdVoiceCfg *v, int i);  /* 0 OpenAI, 1 Mistral */
int  fd_voice_service_of(const FdVoiceCfg *v);          /* -1 = another one */
void fd_voice_env_key(FdVoiceCfg *v);    /* each vendor's key to its own host */
