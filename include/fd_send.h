/* fd_send.h - what the front desk sends to somebody outside: a text message to a
 * patient, and the question to an insurer whether a policy is good.
 *
 * Only a person sends. The agent can put a message on the list (queue_message), but
 * nothing here can be reached from it. Everything goes through fd_curl, so the kill
 * switch and the quantum-safe connection hold for it too, and nothing is ever sent a
 * second time by itself: FD_MAYBE says that nobody knows whether it went out. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "fd_store.h"

typedef enum { FD_SENT, FD_NOT_SENT, FD_MAYBE } FdSent;

/* "+14155550101" from what people write; cc is the clinic's own country code, for
 * numbers without one. False: that is no phone number. */
bool fd_phone(const char *typed, const char *cc, char out[20]);

/* ---- text messages: Twilio, or a service that speaks its language ---- */
typedef struct { char url[256], sid[64], key[128], from[40], cc[8]; } FdSms;

bool   fd_sms_load(FdStore *store, FdSms *s); /* false: not set up */
/* res: the service's own number for it, or what went wrong. */
FdSent fd_sms_send(const FdSms *s, const char *to, const char *text, char *res, size_t cap);
/* The patient has answered STOP to this service, says res. */
bool   fd_sms_stopped(const char *res);

/* ---- insurance ----
 * USA: the X12 270/271 that every dental insurer there answers, by way of Stedi.
 * Elsewhere: CoverageEligibilityRequest of HL7 FHIR R4, at the address that the
 * insurer or the country's gateway gives the clinic. */
typedef struct { char url[256], key[256], npi[24]; bool fhir; } FdIns;
typedef struct { char payer[64], member[64], dob[12], first[80], last[80]; } FdAsk;
typedef struct {
    int        active;             /* 1, 0, or -1: not said */
    fd_cents_t left_max, left_ded; /* -1: not said */
} FdCover;

bool   fd_npi_ok(const char *npi); /* ten digits, the last one checks the others */
bool   fd_ins_load(FdStore *store, FdIns *i); /* false: not set up */
void   fd_ask_name(const char *name, FdAsk *a); /* "Doe, Jane" and "Jane Doe" */
FdSent fd_ins_ask(const FdIns *i, const FdAsk *a, FdCover *c, char *res, size_t cap);

/* For the tests: the two kinds of answer. False: it says nothing about dental cover. */
bool   fd_x12_read(const char *x, FdCover *c);
bool   fd_fhir_read(const char *json, FdCover *c, char *res, size_t cap);
