/* fd_json.h - the small bounded-depth JSON DOM shared by chat and agent. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>
#include <string.h>

typedef enum { JJ_NULL, JJ_BOOL, JJ_NUM, JJ_STR, JJ_ARR, JJ_OBJ } JType;

typedef struct JNode {
    JType type;
    char *s;                       /* JJ_STR: unescaped, NUL-terminated */
    double num;
    bool b;
    struct JNode **items;          /* JJ_ARR */
    size_t n_items;
    char **keys;                   /* JJ_OBJ: parallel arrays */
    struct JNode **vals;
    size_t n_keys;
    const char *raw;               /* exact source span, in the parsed text */
    size_t raw_len;
} JNode;

/* Parse one value at text + *pos and advance *pos past it. NULL = invalid. */
JNode *json_parse_at(const char *text, size_t *pos);
void jnode_free(JNode *n);
const JNode *jd_get(const JNode *o, const char *key);
bool jd_is_str(const JNode *n);
bool jd_is_num(const JNode *n);
bool jd_as_num(const JNode *n, double *out); /* 42 or "42" */

/* Escape for a JSON string body; invalid UTF-8 becomes U+FFFD. */
bool chat_json_escape(const char *src, char *dst, size_t cap);

/* Growing string. Out of memory sets oom and later calls do nothing. */
typedef struct {
    char  *p;
    size_t n, cap;
    bool   oom;
} FdStr;

static inline bool str_room(FdStr *s, size_t extra) {
    if (extra > ((size_t)-1) / 8) s->oom = true;
    if (s->oom) return false;
    if (s->n + extra + 1 <= s->cap) return true;
    size_t cap = (s->n + extra + 1) * 2;
    char *p = (char *)realloc(s->p, cap);
    if (!p) {
        s->oom = true;
        return false;
    }
    s->p = p;
    s->cap = cap;
    return true;
}

static inline void str_addn(FdStr *s, const char *t, size_t n) {
    if (!str_room(s, n)) return;
    if (n) memcpy(s->p + s->n, t, n); /* t may be NULL then */
    s->n += n;
    s->p[s->n] = '\0';
}

static inline void str_add(FdStr *s, const char *t) { str_addn(s, t, strlen(t)); }

static inline void str_json(FdStr *s, const char *t) { /* quoted + escaped */
    size_t need = strlen(t) * 6 + 3;
    if (!str_room(s, need)) return;
    s->p[s->n++] = '"';
    if (!chat_json_escape(t, s->p + s->n, need - 2)) s->p[s->n] = '\0';
    s->n += strlen(s->p + s->n);
    s->p[s->n++] = '"';
    s->p[s->n] = '\0';
}

/* Text from a model or a service holds no terminal codes: control characters,
 * the two-byte ones too, become blanks. Line breaks stay. Blanks too: the marks that
 * turn the reading direction round: they could make a plan look like another. */
static inline void fd_scrub(char *t) {
    for (; *t; t++) {
        const unsigned char c = (unsigned char)t[0], d = (unsigned char)t[1];
        if ((c < 0x20u && c != '\n') || c == 0x7Fu) t[0] = ' ';
        else if (c == 0xC2u && d >= 0x80u && d <= 0x9Fu) t[0] = t[1] = ' ';
        else if (c == 0xE2u && ((d == 0x80u && (unsigned char)t[2] >= 0xA8u &&
                                 (unsigned char)t[2] <= 0xAEu) ||
                                (d == 0x81u && (unsigned char)t[2] >= 0xA6u &&
                                 (unsigned char)t[2] <= 0xA9u))) t[0] = t[1] = t[2] = ' ';
    }
}

size_t fd_utf8_put(unsigned cp, char *dst); /* 1 to 4 bytes, no end mark */
