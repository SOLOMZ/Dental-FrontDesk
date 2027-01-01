/* fd_send.c - see fd_send.h. */
#define _POSIX_C_SOURCE 200809L

#include "fd_send.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "fd_clinic.h"
#include "fd_json.h"
#include "fd_net.h"

/* ---- phone numbers ---- */
bool fd_phone(const char *t, const char *cc, char out[20]) {
    char d[24];
    size_t n = 0;
    bool plus = false;
    out[0] = '\0';
    for (; *t; t++) {
        int digit = *t >= '0' && *t <= '9' ? *t - '0' : -1;
        const unsigned char b = (unsigned char)t[1];
        if ((unsigned char)*t == 0xD9 && b >= 0xA0 && b <= 0xA9) digit = b - 0xA0, t++; /* ٠ to ٩ */
        if (digit >= 0) {
            if (n >= 17) return false;
            d[n++] = (char)('0' + digit);
        } else if (*t == '+' && n == 0 && !plus) plus = true;
        else if (!strchr(" -().\t/", *t)) return false; /* "ext. 12" is no mobile phone */
    }
    d[n] = '\0';
    const char *p = d;
    const size_t l = strlen(cc);
    if (!plus && strncmp(p, "00", 2) == 0) plus = true, p += 2;
    if (!plus) {
        if (!l || l > 3 || strspn(cc, "0123456789") != l) return false;
        /* ponytail: one 0 in front is the trunk prefix, as nearly everywhere; Italy
         * keeps it, there the number has to be written with +39. */
        if (*p == '0') p++;
        else if (strncmp(p, cc, l) == 0 && strlen(p) >= l + 8) plus = true;
        if (strcmp(cc, "1") == 0 && strlen(p) != (plus ? 11u : 10u)) return false;
    }
    if (*p == '0' || strlen(p) + (plus ? 0 : l) < 8 || strlen(p) + (plus ? 0 : l) > 15) return false;
    snprintf(out, 20, "+%s%s", plus ? "" : cc, p);
    return true;
}

/* ---- one request ---- */
typedef struct { FdStr s; bool full; } Body;

static bool body_on(void *ud, const char *p, size_t n) {
    Body *b = (Body *)ud;
    if (b->s.n + n > 1u << 20) b->full = true; /* no answer is that long */
    else if (n) str_addn(&b->s, p, n);
    return true;
}

/* Takes cfg along. *http is 0 when there was no whole answer; res then says why. */
static FdSent post(const char *url, FdStr *cfg, int wait_s, char **body, int *http, char *res, size_t cap) {
    static const char MARK[] = "\n--FDHTTP:";
    char wait[16], detail[400] = "";
    Body b = { { 0 }, false };
    *body = NULL;
    *http = 0;
    snprintf(wait, sizeof(wait), "%d", wait_s);
    if (strncmp(url, "https://", 8) != 0 && !fd_url_here(url)) {
        snprintf(res, cap, "nothing was sent: this address is not encrypted (http)");
        fd_wipe(cfg->p, cfg->cap);
        free(cfg->p);
        return FD_NOT_SENT;
    }
    fd_curl_direct(cfg, url);
    const char *const av[] = { "-s", "-S", "-X", "POST", "--connect-timeout", "10", "--max-time", wait,
                               "-w", FD_NET_STATUS, "--config", "-", url, NULL };
    const bool was_off = fd_offline() && !fd_url_here(url);
    const int rc = fd_curl(av, cfg, body_on, &b, detail, sizeof(detail));
    char *m = b.s.p ? strstr(b.s.p, MARK) : NULL;
    for (char *next = m; next; next = strstr(next + 1, MARK)) m = next;
    if (rc == 0 && m && !b.full && !b.s.oom) {
        *m = '\0';
        *http = atoi(m + sizeof(MARK) - 1);
        *body = b.s.p;
        /* 5xx: it may have done it and stumbled afterwards */
        return *http >= 200 && *http < 300 ? FD_SENT : *http >= 500 ? FD_MAYBE : FD_NOT_SENT;
    }
    free(b.s.p);
    if (rc == 0) snprintf(res, cap, "its answer cannot be read");
    else if (rc == 28) snprintf(res, cap, "no answer after %d s", wait_s);
    else if (rc == 7) snprintf(res, cap, "cannot connect to it");
    else fd_curl_why(rc, url, wait_s, detail, res, cap);
    /* It never got as far as the request: no curl, no address, no connection, no trust. */
    static const int BEFORE[] = { 127, 5, 6, 7, 35, 59, 60, 77, 90 };
    for (size_t i = 0; i < sizeof(BEFORE) / sizeof(BEFORE[0]); i++) if (rc == BEFORE[i]) return FD_NOT_SENT;
    return was_off || strncmp(detail, "nothing was sent", 16) == 0 ? FD_NOT_SENT : FD_MAYBE;
}

/* A header or a user name of its own: a line break or blank in it would be another one. */
static bool clean(const char *s) {
    for (; *s; s++) if (*s <= ' ' || *s > '~') return false;
    return true;
}

static bool set(FdStore *store, const char *k, char *out, size_t cap) {
    if (!fd_setting_get(store, k, out, cap)) out[0] = '\0';
    return out[0] != '\0';
}

/* ---- text messages ---- */
bool fd_sms_load(FdStore *store, FdSms *s) {
    memset(s, 0, sizeof(*s));
    if (!set(store, "sms_url", s->url, sizeof(s->url)))
        snprintf(s->url, sizeof(s->url), "https://api.twilio.com/2010-04-01");
    set(store, "sms_cc", s->cc, sizeof(s->cc));
    const bool sid = set(store, "sms_sid", s->sid, sizeof(s->sid)), key = set(store, "sms_key", s->key, sizeof(s->key));
    return set(store, "sms_from", s->from, sizeof(s->from)) && sid && key;
}

bool fd_sms_stopped(const char *res) { return strstr(res, "(21610)") != NULL; }

FdSent fd_sms_send(const FdSms *s, const char *to, const char *text, char *res, size_t cap) {
    char url[400], b[1400], *body;
    FdStr cfg = { 0 };
    int http;
    res[0] = '\0';
    if (!clean(s->sid) || !clean(s->key) || strpbrk(s->sid, "/?#%")) {
        snprintf(res, cap, "the account or its key contains a character that cannot be in it");
        return FD_NOT_SENT;
    }
    snprintf(url, sizeof(url), "%s/Accounts/%s/Messages.json", s->url, s->sid);
    /* an API key (SK...:secret) stands for itself, the token goes with the account */
    snprintf(b, sizeof(b), "%s%s%s", strchr(s->key, ':') ? "" : s->sid, strchr(s->key, ':') ? "" : ":", s->key);
    fd_curl_opt(&cfg, "user", b);
    memset(b, 0, sizeof(b));
    snprintf(b, sizeof(b), "To=%s", to);
    fd_curl_opt(&cfg, "data-urlencode", b);
    snprintf(b, sizeof(b), strncmp(s->from, "MG", 2) == 0 ? "MessagingServiceSid=%s" : "From=%s", s->from);
    fd_curl_opt(&cfg, "data-urlencode", b);
    snprintf(b, sizeof(b), "Body=%s", text);
    fd_curl_opt(&cfg, "data-urlencode", b);
    FdSent how = post(url, &cfg, 30, &body, &http, res, cap);
    if (!body) return how;
    size_t pos = 0;
    JNode *j = json_parse_at(body, &pos);
    const JNode *sid = jd_get(j, "sid"), *code = jd_get(j, "code"), *say = jd_get(j, "message");
    double no = 0;
    if (how == FD_SENT && jd_is_str(sid)) snprintf(res, cap, "%.60s", sid->s);
    else if (how == FD_SENT) { /* whatever answered there, it was no message service */
        snprintf(res, cap, "its answer cannot be read");
        how = FD_MAYBE;
    } else {
        (void)jd_as_num(code, &no);
        snprintf(res, cap, "%.200s (%.0f)", jd_is_str(say) ? say->s : "HTTP", no > 0 ? no : (double)http);
    }
    fd_scrub(res);
    jnode_free(j);
    free(body);
    return how;
}

/* ---- insurance: what is asked ---- */
bool fd_npi_ok(const char *npi) {
    char d[17];
    int sum = 0;
    if (strlen(npi) != 10 || strspn(npi, "0123456789") != 10 || (npi[0] != '1' && npi[0] != '2')) return false;
    snprintf(d, sizeof(d), "80840%s", npi);
    for (int i = 0; i < 15; i++) { /* Luhn */
        const int v = (d[14 - i] - '0') * (i % 2 ? 2 : 1);
        sum += v > 9 ? v - 9 : v;
    }
    return sum % 10 == 0;
}

bool fd_ins_load(FdStore *store, FdIns *i) {
    char kind[24];
    memset(i, 0, sizeof(*i));
    if (!set(store, "ins_kind", kind, sizeof(kind)) || strcmp(kind, "off") == 0) return false;
    i->fhir = strcmp(kind, "FHIR") == 0;
    if (!set(store, "ins_url", i->url, sizeof(i->url)) && !i->fhir)
        snprintf(i->url, sizeof(i->url), "https://healthcare.us.stedi.com/2026-06-01/eligibility-check");
    set(store, "npi", i->npi, sizeof(i->npi));
    set(store, "ins_key", i->key, sizeof(i->key));
    return i->url[0] && i->npi[0] && (i->key[0] || i->fhir);
}

void fd_ask_name(const char *name, FdAsk *a) {
    const char *comma = strchr(name, ','), *space = strrchr(name, ' ');
    a->first[0] = '\0';
    if (comma) {
        snprintf(a->last, sizeof(a->last), "%.*s", (int)(comma - name), name);
        snprintf(a->first, sizeof(a->first), "%s", comma + 1 + strspn(comma + 1, " "));
    } else {
        snprintf(a->last, sizeof(a->last), "%s", space ? space + 1 : name);
        if (space) snprintf(a->first, sizeof(a->first), "%.*s", (int)(space - name), name);
    }
}

static void ask_x12(FdStr *s, const FdIns *i, const FdAsk *a) {
    str_add(s, "{\"payerId\":"); str_json(s, a->payer);
    str_add(s, ",\"provider\":{\"npi\":"); str_json(s, i->npi);
    str_add(s, "},\"encounter\":{\"services\":[{\"system\":\"STC\",\"value\":\"35\"}]},\"subscriber\":{\"memberId\":");
    str_json(s, a->member);
    if (a->dob[0]) { str_add(s, ",\"dateOfBirth\":"); str_json(s, a->dob); }
    str_add(s, ",\"name\":{\"person\":{\"firstName\":"); str_json(s, a->first);
    str_add(s, ",\"lastName\":"); str_json(s, a->last);
    str_add(s, "}}}}");
}

static void ask_fhir(FdStr *s, const FdIns *i, const FdAsk *a) {
    char day[16];
    const time_t now = time(NULL);
    struct tm tm;
    strftime(day, sizeof(day), "%Y-%m-%d", localtime_r(&now, &tm));
    str_add(s, "{\"resourceType\":\"CoverageEligibilityRequest\",\"status\":\"active\",\"purpose\":[\"validation\",\"benefits\"],"
               "\"contained\":[{\"resourceType\":\"Patient\",\"id\":\"p\",\"identifier\":[{\"value\":");
    str_json(s, a->member);
    str_add(s, "}],\"name\":[{\"family\":"); str_json(s, a->last);
    str_add(s, ",\"given\":["); str_json(s, a->first);
    str_add(s, "]}]");
    if (a->dob[0]) { str_add(s, ",\"birthDate\":"); str_json(s, a->dob); }
    str_add(s, "},{\"resourceType\":\"Coverage\",\"id\":\"c\",\"status\":\"active\",\"subscriberId\":"); str_json(s, a->member);
    str_add(s, ",\"beneficiary\":{\"reference\":\"#p\"},\"payor\":[{\"identifier\":{\"value\":"); str_json(s, a->payer);
    str_add(s, "}}]}],\"patient\":{\"reference\":\"#p\"},\"created\":"); str_json(s, day);
    str_add(s, ",\"provider\":{\"identifier\":{\"value\":"); str_json(s, i->npi);
    str_add(s, "}},\"insurer\":{\"identifier\":{\"value\":"); str_json(s, a->payer);
    str_add(s, "}},\"insurance\":[{\"focal\":true,\"coverage\":{\"reference\":\"#c\"}}],\"item\":[{\"category\":{\"coding\":"
               "[{\"system\":\"http://terminology.hl7.org/CodeSystem/ex-benefitcategory\",\"code\":\"35\"}]}}]}");
}

/* ---- insurance: what is answered ---- */
static fd_cents_t cents(double d) { return d >= 0 && d < 1e9 ? (fd_cents_t)llround(d * 100) : -1; }

/* An X12 271 is a row of segments; those that count are
 *   EB*what*for whom*services*kind*plan*period*amount*percent*..*..*..*in network
 * what: 1 to 5 active, 6 to 8 not, I not covered, C deductible, F limit. Service 35 is
 * dental care, 30 the plan as a whole. Period 29: what is left of it. */
bool fd_x12_read(const char *x, FdCover *c) {
    int best_active = 0, best_max = 0, best_ded = 0;
    c->active = -1;
    c->left_max = c->left_ded = -1;
    if (strlen(x) < 106 || strncmp(x, "ISA", 3) != 0) return false;
    const char sep = x[3], rep = x[82], end = x[105];
    for (const char *p = x + 106; *p; ) {
        const size_t len = strcspn(p, (char[2]){ end, '\0' });
        char seg[400], none[1] = "", *f[14];
        int n = 0;
        snprintf(seg, sizeof(seg), "%.*s", (int)len, p);
        p += len + (p[len] != '\0');
        while (*p == '\r' || *p == '\n') p++;
        for (char *q = seg; q && n < 14; n++) {
            f[n] = q;
            if ((q = strchr(q, sep)) != NULL) *q++ = '\0';
        }
        if (n < 2 || strcmp(f[0], "EB") != 0) continue;
        while (n < 14) f[n++] = none;
        int service = f[3][0] ? 0 : 1; /* nothing said: it is about the plan */
        for (const char *q = f[3]; *q; q += strcspn(q, (char[2]){ rep, '\0' }), q += *q != '\0') {
            const size_t l = strcspn(q, (char[2]){ rep, '\0' });
            if (l == 2 && strncmp(q, "35", 2) == 0) service = 3;
            else if (l == 2 && strncmp(q, "30", 2) == 0 && service < 2) service = 2;
        }
        if (!service || strcmp(f[2], "FAM") == 0) continue;
        /* dental before the whole plan, in the network before outside it */
        const int rank = service * 4 + (f[12][0] == 'Y' ? 2 : f[12][0] == 'N' ? 0 : 1);
        const bool left = strcmp(f[6], "29") == 0 && f[7][0];
        if (strlen(f[1]) == 1 && strchr("12345678I", f[1][0]) && rank > best_active) {
            best_active = rank;
            c->active = f[1][0] <= '5';
        } else if (f[1][0] == 'F' && left && rank > best_max) best_max = rank, c->left_max = cents(strtod(f[7], NULL));
        else if (f[1][0] == 'C' && left && rank > best_ded) best_ded = rank, c->left_ded = cents(strtod(f[7], NULL));
    }
    return best_active || best_max || best_ded;
}

static const JNode *at(const JNode *a, size_t i) { return a && a->type == JJ_ARR && i < a->n_items ? a->items[i] : NULL; }

/* The code of a CodeableConcept, "" without one. */
static const char *code_of(const JNode *concept) {
    const JNode *k = jd_get(at(jd_get(concept, "coding"), 0), "code");
    return jd_is_str(k) ? k->s : "";
}

static bool is_one_of(const JNode *v, const char *a, const char *b) { /* or nothing is said */
    return !v || (jd_is_str(v) && (strcmp(v->s, a) == 0 || strcmp(v->s, b) == 0));
}

bool fd_fhir_read(const char *json, FdCover *c, char *res, size_t cap) {
    size_t pos = 0;
    int best_max = 0, best_ded = 0;
    JNode *root = json_parse_at(json, &pos);
    const JNode *r = root, *t = jd_get(r, "resourceType"), *in;
    c->active = -1;
    c->left_max = c->left_ded = -1;
    if (jd_is_str(t) && strcmp(t->s, "Bundle") == 0) { /* a gateway puts it into an envelope */
        const JNode *e = jd_get(r, "entry");
        for (size_t i = 0; (r = jd_get(at(e, i), "resource")) != NULL; i++)
            if (jd_is_str(t = jd_get(r, "resourceType")) && strcmp(t->s, "CoverageEligibilityResponse") == 0) break;
    }
    const char *why = code_of(jd_get(at(jd_get(r, "error"), 0), "code"));
    const JNode *issue = at(jd_get(r, "issue"), 0), *dis = jd_get(r, "disposition"), *say = jd_get(issue, "diagnostics");
    if (jd_is_str(say)) why = say->s;
    else if (*why && jd_is_str(dis)) why = dis->s;
    snprintf(res, cap, "%.200s", why);
    fd_scrub(res);
    const JNode *ins = at(jd_get(r, "insurance"), 0), *items = jd_get(ins, "item");
    /* one that was withdrawn, is still waiting or failed says nothing about the patient */
    const bool holds = is_one_of(jd_get(r, "status"), "active", "active") && is_one_of(jd_get(r, "outcome"), "complete", "partial");
    if (holds && (in = jd_get(ins, "inforce")) != NULL && in->type == JJ_BOOL) c->active = in->b;
    for (size_t i = 0; holds && at(items, i); i++) {
        const JNode *it = at(items, i), *ben = jd_get(it, "benefit");
        if (strcmp(code_of(jd_get(it, "unit")), "family") == 0) continue;
        const char *net = code_of(jd_get(it, "network")), *kind = code_of(jd_get(it, "category"));
        /* as in fd_x12_read: 35 is dental care, 30 the plan as a whole, all else (glasses, braces) not asked for */
        const int service = strcmp(kind, "35") == 0 ? 3 : strcmp(kind, "30") == 0 ? 2 : !*kind ? 1 : 0;
        const int rank = service * 4 + (strcmp(net, "in") == 0 ? 2 : strcmp(net, "out") == 0 ? 0 : 1);
        if (!service) continue;
        if (service == 3 && (in = jd_get(it, "excluded")) != NULL && in->type == JJ_BOOL && in->b) { c->active = 0; continue; }
        for (size_t k = 0; at(ben, k); k++) {
            const char *what = code_of(jd_get(at(ben, k), "type"));
            double all, used = 0;
            if (!jd_as_num(jd_get(jd_get(at(ben, k), "allowedMoney"), "value"), &all)) continue;
            (void)jd_as_num(jd_get(jd_get(at(ben, k), "usedMoney"), "value"), &used);
            const fd_cents_t left = cents(all > used ? all - used : 0);
            if (strcmp(what, "benefit") == 0 && rank > best_max) best_max = rank, c->left_max = left;
            if (strcmp(what, "deductible") == 0 && rank > best_ded) best_ded = rank, c->left_ded = left;
        }
    }
    jnode_free(root);
    return c->active >= 0;
}

FdSent fd_ins_ask(const FdIns *i, const FdAsk *a, FdCover *c, char *res, size_t cap) {
    char url[320], b[300], *body = NULL;
    FdSent how = FD_NOT_SENT;
    int http = 0;
    res[0] = '\0';
    c->active = -1;
    c->left_max = c->left_ded = -1;
    if (!clean(i->key)) {
        snprintf(res, cap, "the account or its key contains a character that cannot be in it");
        return FD_NOT_SENT;
    }
    snprintf(url, sizeof(url), i->fhir ? "%s/CoverageEligibilityRequest/$submit" : "%s", i->url);
    /* Stedi's own pages show its key with "Key " and without: a 401 has asked nobody. */
    for (int bare = 0; bare < (i->fhir ? 1 : 2) && (bare == 0 || http == 401); bare++) {
        FdStr cfg = { 0 }, js = { 0 };
        free(body);
        snprintf(b, sizeof(b), "Authorization: %s%s", i->fhir ? "Bearer " : bare ? "" : "Key ", i->key);
        if (i->key[0]) fd_curl_opt(&cfg, "header", b);
        memset(b, 0, sizeof(b));
        fd_curl_opt(&cfg, "header", i->fhir ? "Content-Type: application/fhir+json" : "Content-Type: application/json");
        fd_curl_opt(&cfg, "header", i->fhir ? "Accept: application/fhir+json" : "Accept: application/json");
        if (i->fhir) ask_fhir(&js, i, a); else ask_x12(&js, i, a);
        if (js.p) fd_curl_opt(&cfg, "data-raw", js.p);
        free(js.p);
        how = post(url, &cfg, 125, &body, &http, res, cap); /* insurers may take two minutes */
        if (!body) return how;
    }
    size_t pos = 0;
    JNode *j = json_parse_at(body, &pos);
    bool ok = false;
    if (i->fhir) ok = fd_fhir_read(body, c, res, cap);
    else {
        const JNode *x = jd_get(j, "x12"), *e = at(jd_get(j, "errors"), 0);
        const JNode *say = e ? jd_get(e, "description") : jd_get(j, "message");
        ok = jd_is_str(x) && fd_x12_read(x->s, c);
        if (jd_is_str(say)) snprintf(res, cap, "%.200s", say->s);
    }
    fd_scrub(res);
    if (how == FD_SENT && !ok) how = FD_NOT_SENT; /* asking again does no harm */
    if (how != FD_SENT && !res[0]) {
        if (http >= 200 && http < 300) snprintf(res, cap, "the insurer says nothing about dental cover");
        else snprintf(res, cap, "HTTP %d", http);
    }
    jnode_free(j);
    free(body);
    return how;
}
