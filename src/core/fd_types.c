/* fd_types.c - Status/enum strings and procedure-class rules. */
#include "fd_types.h"
#include "fd_lang.h"

#include <stdio.h>

#include <ctype.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

fd_utc_t fd_local_utc(const char *ymd, const char *hm) {
    static const char FORM[] = "dddd-dd-dddd:dd"; /* ymd and hm end to end */
    char s[16];
    if (strlen(ymd) != 10 || strlen(hm) != 5) return -1;
    memcpy(s, ymd, 10);
    memcpy(s + 10, hm, 6);
    for (int i = 0; i < 15; i++) {
        if (FORM[i] == 'd' ? !isdigit((unsigned char)s[i]) : s[i] != FORM[i])
            return -1;
    }
    struct tm t, want;
    memset(&t, 0, sizeof(t));
    t.tm_year = atoi(ymd) - 1900;
    t.tm_mon = atoi(ymd + 5) - 1;
    t.tm_mday = atoi(ymd + 8);
    t.tm_hour = atoi(hm);
    t.tm_min = atoi(hm + 3);
    t.tm_isdst = -1;
    want = t;
    time_t r = mktime(&t); /* turns 31 February into 3 March: compare back */
    return t.tm_mon == want.tm_mon && t.tm_mday == want.tm_mday &&
           t.tm_hour == want.tm_hour && t.tm_min == want.tm_min ? (fd_utc_t)r : -1;
}

fd_utc_t fd_local_day(fd_utc_t t, int days) {
    time_t s = (time_t)t;
    struct tm tm;
    if (!localtime_r(&s, &tm)) return t; /* a year that no calendar has */
    tm.tm_hour = tm.tm_min = tm.tm_sec = 0;
    tm.tm_mday += days;
    tm.tm_isdst = -1; /* a day is 23 or 25 hours when the clocks change */
    return (fd_utc_t)mktime(&tm);
}

const char *fd_local_fmt(fd_utc_t t, const char *fmt, char *out, size_t cap) {
    static const char *const DAY[] = { "الأحد", "الاثنين", "الثلاثاء", "الأربعاء", "الخميس",
        "الجمعة", "السبت" };
    static const char *const MONTH[] = { "يناير", "فبراير", "مارس", "أبريل", "مايو", "يونيو",
        "يوليو", "أغسطس", "سبتمبر", "أكتوبر", "نوفمبر", "ديسمبر" };
    time_t s = (time_t)t;
    struct tm tm;
    char ar[160];
    if (cap) out[0] = '\0';
    if (!localtime_r(&s, &tm)) return out;
    if (fd_arabic) { /* strftime has no Arabic names everywhere */
        size_t n = 0;
        for (; *fmt && n + 24 < sizeof(ar); fmt++) {
            const char next = *fmt == '%' ? fmt[1] : '\0';
            if (next == 'a' || next == 'A' || next == 'b' || next == 'B')
                n += (size_t)snprintf(ar + n, sizeof(ar) - n, "%s", (next | 32) == 'a'
                                      ? DAY[tm.tm_wday % 7] : MONTH[tm.tm_mon % 12]), fmt++;
            else ar[n++] = *fmt;
        }
        ar[n] = '\0';
        fmt = ar;
    }
    if (strftime(out, cap, fmt, &tm) == 0 && cap) out[0] = '\0';
    return out;
}

const char *fd_status_str(FdStatus s) {
    switch (s) {
        case FD_OK:                   return "OK";
        case FD_ERR_CHAIR_CONFLICT:   return "CHAIR_CONFLICT";
        case FD_ERR_PROVIDER_OVERLAP: return "PROVIDER_OVERLAP";
        case FD_ERR_INVALID_TRANSITION: return "INVALID_TRANSITION";
        case FD_ERR_PREAUTH_REQUIRED: return "PREAUTH_REQUIRED";
        case FD_ERR_STALE_VERSION:    return "STALE_VERSION";
        case FD_ERR_STORAGE:          return "STORAGE";
        case FD_ERR_NOT_FOUND:        return "NOT_FOUND";
        case FD_ERR_ARG:              return "ARG";
        case FD_ERR_OOM:              return "OOM";
        case FD_ERR_DENIED:           return "DENIED";
    }
    return "UNKNOWN";
}

const char *fd_visit_state_str(VisitState s) {
    static const char *NAMES[VISIT_STATE_COUNT] = {
        "BOOKED", "ARRIVED", "INTAKE_READY", "IN_CHAIR",
        "CHECKOUT", "COMPLETED", "NO_SHOW", "CANCELED"
    };
    return (s >= 0 && s < VISIT_STATE_COUNT) ? NAMES[s] : "?";
}

const char *fd_ins_state_str(InsuranceState s) {
    static const char *NAMES[INS_STATE_COUNT] = {
        "UNVERIFIED", "TENTATIVE_PENDING_CARD", "VERIFIED", "INACTIVE_OR_MAXED"
    };
    return (s >= 0 && s < INS_STATE_COUNT) ? NAMES[s] : "?";
}

const char *fd_referral_state_str(ReferralState s) {
    static const char *NAMES[REF_STATE_COUNT] = {
        "DRAFT", "SENT", "PATIENT_CONTACTED", "BOOKED",
        "OUTCOME_RETURNED", "AT_RISK"
    };
    return (s >= 0 && s < REF_STATE_COUNT) ? NAMES[s] : "?";
}

/*
 * Major procedure classes requiring mandatory pre-authorization (SOP §2):
 * crowns, bridges, implants, periodontal surgery, orthodontics, plus
 * sedation/anesthesia and bone grafting. CDT code families:
 *   D42xx  periodontal surgery
 *   D5xxx  fixed/complete dentures & overlays (bridge family D62xx)
 *   D60xx  implants (D6010 fixture, D6050 crown-on-implant, D6060...)
 *   D62xx  fixed bridges
 *   D7xxx  surgical extractions (impacted)
 *   D80xx-D89xx orthodontics
 */
bool fd_is_major_procedure(const char *procedure_code) {
    if (!procedure_code || procedure_code[0] == '\0') return false;
    char c0 = procedure_code[0];
    if (c0 != 'D' && c0 != 'd') return false;
    /* CDT family = first two digits after 'D' (e.g. D6050 -> 60). */
    if (!(procedure_code[1] >= '0' && procedure_code[1] <= '9') ||
        !(procedure_code[2] >= '0' && procedure_code[2] <= '9')) {
        return false;
    }
    int fam = (procedure_code[1] - '0') * 10 + (procedure_code[2] - '0');

    switch (fam) {
        case 42:  /* periodontal surgery */
        case 60:  /* implants */
        case 62:  /* fixed bridges */
        case 72:  /* surgical extractions (D72xx) */
            return true;
        default:
            return (fam >= 80 && fam <= 89); /* orthodontics */
    }
}

bool fd_has(const char *text, const char *part) {
    #define LOW(c) ((c) >= 'A' && (c) <= 'Z' ? (c) + 32 : (c))
    for (;; text++) {
        size_t i = 0;
        while (part[i] && LOW(text[i]) == LOW(part[i])) i++;
        if (!part[i]) return true;
        if (!*text) return false;
    }
    #undef LOW
}
