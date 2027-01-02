/* Is that what the person said? A small model's wishes are compared with the words before anything is saved.
 *
 * A part of fd_agent.c, which includes it: not compiled by itself. */

/* ---- the user's own words ----
 * Small models change numbers and days on the way: $150 became 160, Friday a Thursday, urgent not
 * urgent. So before a local one changes anything, the call is compared with the request. What does
 * not match goes back once, with the reason; the very same call sent again is believed. */
typedef struct { double v; int min; bool clock, chair, len, am, pm; } Said; /* 150; 9:30 or "3 pm" = 9 or 3, 30 or 0, clock */

static void lower(char *s) { /* A to Z only: the rest may be half of a letter */
    for (; *s; s++) if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 'a' - 'A');
}

static bool after(const char *from, const char *p, const char *word) { /* does the word stand right before p? */
    const size_t n = strlen(word);
    return (size_t)(p - from) >= n && strncmp(p - n, word, n) == 0;
}

/* "january 4", "the 4th of january", "march 9, 1984": the day of the number at p, at noon, or 0. *end is behind it. */
static fd_utc_t dated(const char *from, const char *p, const char **end) {
    static const char *const MONTH[12][2] = { { "january", "يناير" }, { "february", "فبراير" }, { "march", "مارس" },
        { "april", "أبريل" }, { "may", "مايو" }, { "june", "يونيو" }, { "july", "يوليو" }, { "august", "أغسطس" },
        { "september", "سبتمبر" }, { "october", "أكتوبر" }, { "november", "نوفمبر" }, { "december", "ديسمبر" } };
    char *e, date[32];
    const long d = strtol(p, &e, 10);
    const char *a = e, *b = p;
    int m = 0;
    if (strncmp(a, "st", 2) == 0 || strncmp(a, "nd", 2) == 0 || strncmp(a, "rd", 2) == 0 || strncmp(a, "th", 2) == 0) a += 2;
    const char *behind = a + strspn(a, " ");
    if (strncmp(behind, "of ", 3) == 0) behind += 3;
    while (b > from && b[-1] == ' ') b--;
    while (b > from && b[-1] != ' ') b--;
    for (int i = 0; i < 24 && !m; i++) {
        const char *const name = MONTH[i / 2][i % 2];
        const size_t n = strlen(name), w = strcspn(b, " ,.?"), v = strcspn(behind, " ,.?");
        if (b < p && (w == n || (w == 3 && i % 2 == 0)) && strncmp(b, name, w) == 0) m = i / 2 + 1;
        else if ((v == n || (v == 3 && i % 2 == 0)) && strncmp(behind, name, v) == 0) m = i / 2 + 1, a = behind + v;
    }
    if (!m || d < 1 || d > 31) return 0;
    long y = strtol(a + strspn(a, " ,"), &e, 10);
    const bool year = y >= 1900 && y <= 2100;
    if (!year) y = strtol(fd_local_fmt((fd_utc_t)time(NULL), "%Y", date, sizeof(date)), NULL, 10);
    *end = year ? e : a;
    snprintf(date, sizeof(date), "%04ld-%02d-%02ld", y, m, d);
    fd_utc_t noon = fd_local_utc(date, "12:00");
    if (!year && noon > 0 && noon < fd_local_day((fd_utc_t)time(NULL), 0)) { /* gone by: the next one */
        snprintf(date, sizeof(date), "%04ld-%02d-%02ld", y + 1, m, d);
        noon = fd_local_utc(date, "12:00");
    }
    return noon == (fd_utc_t)-1 ? 0 : noon;
}

/* The numbers of a text in small letters, in Latin or Arabic digits. Those of a date are none. */
static int numbers(const char *t, Said *out, int max) {
    char d[2048]; /* the same with 0-9 */
    size_t n = 0;
    int got = 0;
    for (const unsigned char *p = (const unsigned char *)t; *p && n + 2 < sizeof(d); p++) {
        if (*p == 0xd9 && p[1] >= 0xa0 && p[1] <= 0xa9) d[n++] = (char)('0' + (*++p - 0xa0));
        else if (*p != ',' || p[1] < '0' || p[1] > '9') d[n++] = (char)*p; /* 1,200 */
    }
    d[n] = '\0';
    for (char *p = d; *p && got < max;) {
        if (*p < '0' || *p > '9') { p++; continue; }
        const char *end;
        if (dated(d, p, &end)) { p = d + (end - d); continue; }
        char *e = p, *m;
        Said s = { strtod(p, &e), 0, false, false, false, false, false };
        if (*e == ':' && e[1] >= '0' && e[1] <= '5') s.min = (int)strtol(e + 1, &m, 10), s.clock = true, e = m;
        const char *const a = e + strspn(e, " ");
        s.am = strncmp(a, "am", 2) == 0 || strncmp(a, "a.m", 3) == 0 || strncmp(a, "صباح", 8) == 0;
        s.pm = strncmp(a, "pm", 2) == 0 || strncmp(a, "p.m", 3) == 0 || strncmp(a, "مساء", 8) == 0 || strncmp(a, "in the af", 9) == 0 ||
               strncmp(a, "in the ev", 9) == 0;
        s.clock = s.clock || s.am || s.pm || strncmp(a, "o'clock", 7) == 0 || after(d, p, "at ") || after(d, p, "الساعة ");
        s.chair = after(d, p, "chair ") || after(d, p, "room ") || after(d, p, "كرسي ") || after(d, p, "الكرسي ") || after(d, p, "غرفة ");
        s.len = strncmp(a, "min", 3) == 0 || strncmp(a, "دقيقة", 10) == 0;
        out[got++] = s;
        p = e > p ? e : p + 1;
    }
    return got;
}

static int hour_of(const Said *s) { /* "at 3" in a clinic is 15:00 */
    return (int)s->v % 12 + (s->pm || (!s->am && (s->v >= 12 || s->v < 7)) ? 12 : 0);
}

static const struct { const char *w; int d; } DAY[] = { /* 0-6 = Sunday to Saturday, 10 = today */
    { "today", 10 }, { "tonight", 10 }, { "this morning", 10 }, { "this afternoon", 10 }, { "اليوم", 10 }, { "الآن", 10 },
    { "day after tomorrow", 12 }, { "بعد غد", 12 }, { "tomorrow", 11 }, { "غدا", 11 }, { "غدًا", 11 }, { "yesterday", 9 },
    { "أمس", 9 }, { "sunday", 0 }, { "الأحد", 0 }, { "الاحد", 0 }, { "monday", 1 }, { "الاثنين", 1 }, { "الإثنين", 1 },
    { "tuesday", 2 }, { "الثلاثاء", 2 }, { "wednesday", 3 }, { "الأربعاء", 3 }, { "الاربعاء", 3 }, { "thursday", 4 },
    { "الخميس", 4 }, { "friday", 5 }, { "الجمعة", 5 }, { "saturday", 6 }, { "السبت", 6 } };

/* Is this day one that the text names? 1 yes, 0 no: *want is the first that it does name, -1 it names none. */
static int day_said(const char *low, fd_utc_t day, fd_utc_t *want) {
    const fd_utc_t now = (fd_utc_t)time(NULL);
    char is[24], x[24];
    fd_local_fmt(day, "%Y-%m-%d %w", is, sizeof(is));
    *want = 0;
    for (size_t i = 0; i < sizeof(DAY) / sizeof(DAY[0]); i++) {
        if (!strstr(low, DAY[i].w)) continue;
        for (int d = DAY[i].d < 7 ? 1 : DAY[i].d - 10; d < (DAY[i].d < 7 ? 8 : DAY[i].d - 9); d++) {
            const fd_utc_t noon = fd_local_day(now, d) + 43200;
            fd_local_fmt(noon, "%Y-%m-%d %w", x, sizeof(x));
            if (DAY[i].d < 7 && x[11] - '0' != DAY[i].d) continue;
            if (strcmp(is, x) == 0 || (DAY[i].d < 7 && is[11] == x[11])) return 1; /* or a later Friday */
            if (!*want) *want = noon;
        }
    }
    for (const char *p = low, *end; *(p += strcspn(p, "0123456789")); p = end) {
        const fd_utc_t noon = dated(low, p, &end);
        if (!noon) { end = p + strspn(p, "0123456789"); continue; }
        fd_local_fmt(noon, "%Y-%m-%d %w", x, sizeof(x));
        if (strcmp(is, x) == 0) return 1;
        if (!*want) *want = noon;
    }
    return *want ? 0 : -1;
}

/* Is every word of a name in the text? */
static bool names(const char *text, const char *name) {
    char w[80];
    for (const char *p = name + strspn(name, " ,."); *p; p += strspn(p, " ,.")) {
        const size_t n = strcspn(p, " ,.");
        snprintf(w, sizeof(w), "%.*s", (int)n, p);
        lower(w);
        if (!strstr(text, w)) return false;
        p += n;
    }
    return true;
}

/* Are the words in the text? "a|b&c": a, or b and c. A Latin word counts from its beginning. */
static bool fits(const char *low, const char *words) {
    char w[60];
    for (bool all = true; *words;) {
        const size_t n = strcspn(words, "|&");
        bool here = false;
        const bool not = *words == '!'; /* "schedule&!off" */
        snprintf(w, sizeof(w), "%.*s", (int)n - not, words + not);
        for (const char *p = low; !here && (p = strstr(p, w)) != NULL; p++) here = p == low || p[-1] < 'a' || p[-1] > 'z' || w[0] == '\'';
        all = all && here != not;
        words += n;
        if (*words != '&') {
            if (all) return true;
            all = true;
        }
        words += *words != '\0';
    }
    return false;
}

/* A question, and not "can you book ...?": it wants an answer and no change. */
static bool question(const char *low) {
    const size_t n = strlen(low);
    size_t k = n;
    while (k && strchr(" \n\t\"')", low[k - 1])) k--;
    const bool mark = k && (low[k - 1] == '?' || (k > 1 && memcmp(low + k - 2, "؟", 2) == 0));
    return mark && !strstr(low, "you") && !strstr(low, "please") && !strstr(low, "يمكنك") && !strstr(low, "فضلك") && !strstr(low, "تستطيع");
}

/* What the program knows at once about a request: the dates of the days that it names (one[11]: if it is one) ... */
static void say_days(const char *low, FdStr *t, char *one) {
    char x[80], date[11];
    int days = 0;
    one[0] = '\0';
    for (size_t i = 0; i < sizeof(DAY) / sizeof(DAY[0]); i++) {
        const int d = DAY[i].d;
        if (!strstr(low, DAY[i].w) || (d == 11 && (strstr(low, "after tomorrow") || strstr(low, "بعد غد")))) continue;
        for (int k = d < 7 ? 1 : d - 10; k < (d < 7 ? 8 : d - 9); k++) {
            const fd_utc_t noon = fd_local_day((fd_utc_t)time(NULL), k) + 43200;
            if (d < 7 && atoi(fd_local_fmt(noon, "%w", x, sizeof(x))) != d) continue;
            fd_local_fmt(noon, "%Y-%m-%d", date, sizeof(date));
            days += strcmp(one, date) != 0;
            snprintf(one, 11, "%s", date);
            if (d == 10) continue; /* that stands there anyway */
            fd_local_fmt(noon, d < 7 ? ". %A is %Y-%m-%d" : d == 11 ? ". Tomorrow is %A %Y-%m-%d" : d == 12
                         ? ". The day after tomorrow is %A %Y-%m-%d" : ". Yesterday was %A %Y-%m-%d", x, sizeof(x));
            if (!t->p || !strstr(t->p, x)) str_add(t, x);
        }
    }
    for (const char *p = low, *end; *(p += strcspn(p, "0123456789")); p = end) {
        const fd_utc_t noon = dated(low, p, &end);
        if (!noon) { end = p + strspn(p, "0123456789"); continue; }
        fd_local_fmt(noon, "%Y-%m-%d", date, sizeof(date));
        days += strcmp(one, date) != 0;
        snprintf(one, 11, "%s", date);
        str_add(t, fd_local_fmt(noon, ". %B %d is %A %Y-%m-%d", x, sizeof(x)));
    }
    if (days > 1) one[0] = '\0';
}

/* ... and which lines of the list are for it: the next from i on, one of a kind; -1 = no more. */
static int line_for(const char *low, int i, char *had) {
    for (; i < (int)(sizeof(ASKED) / sizeof(ASKED[0])); i++) {
        if (ASKED[i].kind == *had || (question(low) && strstr(ASKED[i].call, "act {")) || !fits(low, ASKED[i].words)) continue;
        *had = ASKED[i].kind; /* the lines of a kind stand together */
        return i;
    }
    return -1;
}

/* What of a request the program has understood itself, to fill in the line for it. */
typedef struct {
    fd_id_t id;               /* the patient, 0 = none or several */
    bool whole;               /* by the whole name: the last name alone is enough to look, not to change */
    bool her;                 /* not by name: "she" is the patient they talk about */
    char name[160], day[11], time[24], code[8], field[24], what[201], line[24];
} Known;

/* Is the word at p one of "|a|b|", whole? Its length goes to n. In Arabic "and" is joined to it. */
static bool is_word(const char *p, const char *list, size_t *n) {
    char w[60] = "|";
    for (*n = 0; letter(p[*n]);) ++*n;
    if (*n == 0 || *n + 3 > sizeof(w)) return false;
    memcpy(w + 1, p, *n);
    memcpy(w + 1 + *n, "|", 2);
    if (strstr(list, w)) return true;
    if (strncmp(p, "و", 2) != 0 || *n == 2) return false;
    w[2] = '|';
    return strstr(list, w + 2) != NULL;
}

/* "What does she owe?": a word for the patient of before, and none before it that could be a name: in "Mary paid her
 * bill" it is Mary. Nor is there a name after it, as far as capitals show. */
static bool says_her(const char *text, const char *low) {
    static const char HER[] = "|she|her|hers|he|him|his|their|them|"
        "لها|له|عليها|عليه|لديها|لديه|موعدها|موعده|حسابها|حسابه|رصيدها|رصيده|تأمينها|تأمينه|زيارتها|زيارته|";
    static const char *const SAME[] = { "this patient", "that patient", "same patient", "نفس المريض", "هذا المريض", "هذه المريضة" };
    static const char LEAD[] = "|a|an|the|and|also|now|then|ok|okay|yes|no|please|thanks|can|could|would|will|should|you|we|i|me|us|"
        "what|when|how|much|many|why|which|where|who|does|do|did|is|are|was|has|have|had|mark|book|move|cancel|delete|remove|add|"
        "put|give|set|change|charge|bill|send|text|call|tell|show|check|look|up|make|let|get|record|post|refer|order|remind|"
        "schedule|reschedule|postpone|write|note|visit|visits|appointment|balance|insurance|phone|number|about|for|to|of|on|in|with|"
        "from|at|that|so|if|new|another|next|last|first|see|find|need|want|"
        "و|ما|ماذا|هل|كم|متى|احجز|ألغ|الغ|انقل|أضف|اضف|سجل|سجّل|غير|غيّر|اعرض|أرني|رصيد|موعد|موعدا|زيارة|على|في|من|إلى|ثم|أيضا|الآن|";
    static const char NOT[] = "|monday|tuesday|wednesday|thursday|friday|saturday|sunday|january|february|march|april|may|june|july|"
        "august|september|october|november|december|dr|doctor|medicare|medicaid|";
    size_t n;
    for (const char *p = low; ; p += n) {
        bool same = false;
        while (*p && !letter(*p)) p++;
        for (size_t i = 0; i < sizeof(SAME) / sizeof(SAME[0]); i++) same = same || strncmp(p, SAME[i], strlen(SAME[i])) == 0;
        if (!*p) return false;
        if (same || is_word(p, HER, &n)) break;
        if (!is_word(p, LEAD, &n)) return false;
    }
    for (const char *p = text + 1; *text && *p; p++) { /* "Mary", not "D1110", and not what begins a sentence or stands after "Dr." */
        if (*p < 'A' || *p > 'Z' || p[1] < 'a' || p[1] > 'z' || p[-1] != ' ' || (p > text + 1 && strchr(".!?:", p[-2]))) continue;
        if (!is_word(low + (p - text), NOT, &n) && !(p > text + 2 && strncasecmp(p - 3, "dr ", 3) == 0)) return false;
    }
    return true;
}

static void know_who(FdAgent *a, const char *text, const char *low, Known *k) {
    Patient p;
    k->id = person_in(a->store, low, false, k->name, sizeof(k->name));
    k->whole = k->id != 0;
    bool several = s_found > 1;
    if (!k->id) k->id = person_in(a->store, low, true, k->name, sizeof(k->name)), several = several || s_found > 1;
    if (k->id || several || !a->about || !says_her(text, low) || fd_patient_get(a->store, a->about, &p) != FD_OK) return;
    k->id = a->about;
    k->whole = k->her = true;
    snprintf(k->name, sizeof(k->name), "%s", p.name);
}

static void know_what(const char *text, Known *k) {
    char low[1200];
    bool more;
    snprintf(low, sizeof(low), "%s", text);
    no_name(low, k->name);
    Said said[32];
    int clocks = 0;
    for (int i = 0, n = numbers(low, said, 32); i < n; i++)
        if (said[i].clock && !said[i].chair && !clocks++)
            snprintf(k->time, sizeof(k->time), "%02d:%02d", hour_of(&said[i]) % 24, said[i].min % 60);
    if (clocks != 1) k->time[0] = '\0';
    (void)code_in(low, k->code, &more);
    if (more) k->code[0] = '\0'; /* which of them this visit is for, the model has to find */
    field_in(low, k->field);
}

/* "Remember that Dr. Kim ...": what there is to remember, in the user's words. */
static void know_kept(const char *text, const char *low, Known *k) {
    static const char *const LEAD[] = { "remember that ", "remember: ", "keep in mind that ", "keep in mind: ", "تذكر أن ", "تذكّر أن " };
    const char *from = text;
    for (size_t i = 0; from == text && i < sizeof(LEAD) / sizeof(LEAD[0]); i++) {
        const char *const at = strstr(low, LEAD[i]);
        if (at) from = text + (at - low) + strlen(LEAD[i]);
    }
    if (strlen(from) < sizeof(k->what) && !strpbrk(from, "\"\\<>\n")) snprintf(k->what, sizeof(k->what), "%s", from);
}

/* Which lines of the memory these words are about: half of a line's longer words are here, whatever their endings. The
 * number of the line if it is one, else 0; t gets all of them. */
static fd_id_t known_line(const FdAgent *a, const char *low, FdStr *t) {
    char keep[12000], is[900], w[40];
    fd_id_t one = 0;
    int lines = 0;
    if (!fd_memory_list(a->store, keep, sizeof(keep))) return 0;
    for (char *l = keep, *next; l && *l; l = next) {
        if ((next = strchr(l, '\n')) != NULL) *next++ = '\0';
        int all = 0, here = 0;
        snprintf(is, sizeof(is), "%s", l + strcspn(l, " "));
        lower(is);
        for (const char *p = is; *p;) {
            size_t n = 0;
            while (letter(p[n])) n++;
            snprintf(w, sizeof(w), "%.*s", (int)(n > 6 ? n - 2 : n), p);
            if (n > 4) all++, here += strstr(low, w) != NULL;
            p += n + (n == 0);
        }
        if (!here || here * 2 < all) continue;
        one = lines++ ? 0 : strtoll(l, NULL, 10);
        if (t) str_add(t, t->n ? ";" : ""), str_add(t, l + strcspn(l, " "));
    }
    return one;
}

static int line_of(const char *op) { /* the first line with this operation */
    int i = 0;
    while (!strstr(ASKED[i].call, op)) i++;
    return i;
}

/* "Remember that Jane Doe ..." belongs into her record. */
static int line_as(int i, const Known *k) {
    return k->id && strstr(ASKED[i].call, "\"remember\"") ? line_of("\"add_note\"") : i;
}

/* A line, ready to copy: with the day, the patient, for a new visit the time and the procedure too. */
static void say_line(int i, const Known *k, FdStr *t) {
    const bool add = strstr(ASKED[i].call, "\"add_appointment\"") != NULL;
    const bool look = strncmp(ASKED[i].call, "query ", 6) == 0, keep = strstr(ASKED[i].call, "\"remember\"") != NULL;
    str_add(t, ASKED[i].what);
    str_add(t, " -> ");
    for (const char *p = ASKED[i].call; *p;) {
        const size_t n = strcspn(p, "<"), w = p[n] ? strcspn(p + n, ">") + 1 : 0;
        const char *const at = p + n;
        const char *v = strncmp(at, "<day>", 5) == 0 ? k->day[0] || ASKED[i].kind != 'Q' ? k->day : "today"
                        : strncmp(at, "<name>", 6) == 0 && (k->whole || look) ? k->name
                        : strncmp(at, "<code>", 6) == 0 ? k->code : strncmp(at, "<which>", 7) == 0 ? k->field
                        : strncmp(at, "<what>", 6) == 0 && keep ? k->what : strncmp(at, "<its number>", 12) == 0 ? k->line
                        : strncmp(at, "<HH:MM>", 7) == 0 && add ? k->time : "";
        str_addn(t, p, n);
        if (v[0]) str_add(t, v);
        else str_addn(t, at, w);
        if (k->time[0] && strncmp(at, "<day>\"}", 7) == 0 && strstr(ASKED[i].call, "\"update_appointment\"")) /* else it is left out */
            str_add(t, "\",\"time\":\""), str_add(t, k->time);
        if (add && k->code[0] && strncmp(at, "<HH:MM>", 7) == 0) str_add(t, "\",\"procedure\":\""), str_add(t, k->code);
        p = at + w;
    }
}

/* The lines for a request go to t. A look-up that is complete in them, or the patient whom a question names,
 * goes to first instead: the program makes that call itself, and a small model has one step less to get wrong. */
static void say_lines(const char *low, const Known *k, FdStr *t, FdStr *first) {
    const bool many = fits(low, "who |who's|which patient|how many|how much do all|anybody|anyone|everybody|"
                           "من سيأتي|من يأتي|كم مريض|كم زيارة|كم موعد");
    char had = 0;
    int n = 0;
    for (int i = 0; n < 3 && (i = line_for(low, i, &had)) >= 0; i++, n++) {
        FdStr l = { 0 };
        say_line(line_as(i, k), k, &l);
        char *const q = l.p ? strstr(l.p, " -> query {") : NULL, *const end = q ? strchr(q, '}') : NULL;
        const bool look = q && end && !first->n && low[0];
        if (look && k->id && !many && ASKED[i].kind == 'Q') {
            str_add(first, "{\"patient\":\"");
            str_add(first, k->name);
            str_add(first, "\"}");
        } else if (look && !memchr(q, '<', (size_t)(end - q))) str_addn(first, q + 10, (size_t)(end - q) - 9);
        str_add(t, n ? "\n(And this: " : "\n\n(This line is for it: ");
        str_add(t, l.p ? l.p : "");
        str_add(t, ")");
        free(l.p);
    }
    if (!n && k->whole && k->time[0] && k->day[0] && k->code[0] && !question(low)) { /* "Jane Doe crown Monday 9:00" */
        str_add(t, "\n\n(This line is for it: ");
        say_line(line_of("\"add_appointment\""), k, t);
        str_add(t, ")");
    } else if (!n && k->id && !many &&
               (question(low) || fits(low, "show|tell me|look up|pull up|details|اعرض|أرني|معلومات|بيانات"))) {
        str_add(first, "{\"patient\":\"");
        str_add(first, k->name);
        str_add(first, "\"}");
    }
}

/* Whatever the model says: a change was asked for, and none was made. */
static void nothing_saved(FdAgent *a, size_t *n) {
    char low[sizeof(a->asked)];
    snprintf(low, sizeof(low), "%s", a->asked);
    lower(low);
    if (a->tried && !a->saved && !a->reader && !question(low))
        fd_chat_sbadd(a->reply, sizeof(a->reply), n, "\n\n%s", T("Nothing was saved."));
}

/* Something was saved: which of these lines are not done yet? "Was that all?" got a yes after the
 * first half of "a new patient, and book them". */
static bool still_to_do(FdAgent *a, const char *low, FdStr *t) {
    char had = 0;
    Known k = { 0 };
    FdStr days = { 0 };
    say_days(low, &days, k.day);
    free(days.p);
    know_who(a, a->asked, low, &k);
    know_what(low, &k);
    for (int i = 0; !t->p && (i = line_for(low, i, &had)) >= 0; i++)
        if (strstr(ASKED[i].call, "act {") && !((a->made >> line_as(i, &k)) & 1u)) say_line(line_as(i, &k), &k, t);
    return t->p != NULL;
}

static void finish_calls(FdAgent *a, bool approved);

/* The first call of a turn, made by the program as if the model had asked for it: the same tool, result and rules. */
static void look_first(FdAgent *a, const char *json) {
    FdStr c = { 0 }, r = { 0 };
    str_add(&c, "[{\"id\":\"first\",\"type\":\"function\",\"function\":{\"name\":\"query\",\"arguments\":");
    str_json(&c, json);
    str_add(&c, "}}]");
    str_add(&r, "{\"choices\":[{\"message\":{\"tool_calls\":");
    str_add(&r, c.p ? c.p : "");
    str_add(&r, "}}]}");
    if (!c.oom && !r.oom) {
        msg_open(a, "assistant");
        str_add(&a->msgs, "null,\"tool_calls\":");
        str_add(&a->msgs, c.p);
        str_add(&a->msgs, "}");
        free(a->held);
        a->held = r.p;
        finish_calls(a, false);
        a->bad = 0;
    } else free(r.p);
    free(c.p);
}

static bool things(const char *low) { /* is it about the stock? */
    bool is = fits(low, "order|stock|box|pack|bottle|supplies|طلب|علب|مخزون");
    for (size_t i = 0; !is && i < sizeof(ASKED) / sizeof(ASKED[0]); i++)
        is = ASKED[i].kind == 'K' && fits(low, ASKED[i].words);
    return is;
}

/* The question itself, with all that the model has to know for it. */
static void ask(FdAgent *a, const char *text) {
    FdStr t = { 0 }, own = { 0 }, full = { 0 }, first = { 0 };
    turn_end(a);
    if (shrinks(a) && a->msgs.n > history_room(a)) (void)shrink(a, history_room(a), 0);
    const bool small = fd_chat_llm_is_local(&a->cfg.llm) && !few(a) && strlen(text) < 400; /* no file and no routine */
    char low[1200] = "";
    Known k = { 0 };
    if (few(a)) text = withhold(a, text, &own);
    if (small) {
        snprintf(low, sizeof(low), "%s", text);
        lower(low);
        know_who(a, text, low, &k);
        if (!points(text) && !fits(low, ASKED[line_of("\"add_note\"")].words)) { /* a note stays in the user's words */
            spell_out(text, k.name, things(low), a->did, sizeof(a->did), &full);
            if (full.p && !full.oom) text = full.p;
            snprintf(low, sizeof(low), "%s", text);
            lower(low);
        }
        know_what(low, &k);
        know_kept(text, low, &k);
    }
    snprintf(a->asked, sizeof(a->asked), "%s", text);
    turn_begin(a, a->task_name[0] ? a->task_name : a->asked);
    a->named = k.id != 0;
    if (k.id) a->about = k.id;
    char day[48];
    /* Day, not minute: a finer stamp would stop answers being replayed. */
    str_add(&t, fd_local_fmt((fd_utc_t)time(NULL), "(Today is %A %Y-%m-%d", day, sizeof(day)));
    say_days(low, &t, k.day);
    str_add(&t, ")\n");
    if (a->msgs.n == 0) a->stock_told[0] = '\0';
    a->blunt = false;
    add_typed(a, text, &t);
    if (k.her) str_add(&t, "\n(The user means "), str_add(&t, k.name), str_add(&t, ".)");
    FdStr known = { 0 };
    const fd_id_t line = small ? known_line(a, low, &known) : 0;
    if (line) snprintf(k.line, sizeof(k.line), "%lld", (long long)line);
    const size_t before = t.n;
    say_lines(low, &k, &t, &first);
    const bool knows = t.n == before && !first.n && question(low);
    if (known.n && !fits(low, "forget|no longer|انس")) { /* right beside the question: a 2B model does not look back to the first message */
        str_add(&t, knows ? "\n\n(The answer is known:" : "\n(You were told to remember:");
        str_add(&t, known.p);
        str_add(&t, knows ? ". Call no tool, just say it.)" : ")");
    }
    free(known.p);
    a->cut = a->now = a->msgs.n;
    msg_open(a, "user");
    str_json(&a->msgs, t.p ? t.p : "");
    str_add(&a->msgs, "}");
    a->state = FD_AGENT_NEED_LLM;
    if (first.n && !first.oom && !a->cfg.llm.anthropic) look_first(a, first.p);
    if (!shrinks(a) && a->cut > history_room(a)) (void)fold_begin(a);
    free(t.p);
    free(own.p);
    free(full.p);
    free(first.p);
}

/* /history, /memory, /forget 3: for the person alone, no model hears of it. */
static bool about_talks(FdAgent *a, const char *text) {
    char got[12000], err[300];
    const bool talks = strcmp(text, "/history") == 0;
    size_t n = 0;
    a->reply[0] = '\0';
    if (talks || strcmp(text, "/memory") == 0) {
        const bool any = talks ? fd_talk_list(a->store, got, sizeof(got)) : fd_memory_list(a->store, got, sizeof(got));
        fd_scrub(got);
        if (any) fd_chat_sbadd(a->reply, sizeof(a->reply), &n, "%.*s\n\n", (int)whole(got, sizeof(a->reply) - 400), got);
        fd_chat_sbadd(a->reply, sizeof(a->reply), &n, "%s",
                      talks ? any ? T("/resume 12 goes on with number 12, /history delete 12 deletes it, /history delete all all of them.")
                                  : T("There is no earlier conversation.")
                            : any ? T("/forget 3 deletes number 3.") : T("Nothing yet. Say: remember that ..."));
    } else if (strncmp(text, "/history delete ", 16) == 0) {
        const fd_id_t id = strtoll(text + 16, NULL, 10);
        if ((id <= 0 && strcmp(text + 16, "all") != 0) || fd_talk_delete(a->store, id > 0 ? id : 0) != FD_OK)
            fd_agent_fail(a, "There is no such number.");
        else {
            if (id <= 0 || id == a->talk_id) a->talk_id = 0; /* what comes now is another one */
            fd_chat_sbadd(a->reply, sizeof(a->reply), &n, "%s", T("Deleted."));
        }
    } else if (strncmp(text, "/forget ", 8) == 0) {
        snprintf(got, sizeof(got), "{\"op\":\"forget\",\"id\":%lld}", strtoll(text + 8, NULL, 10));
        if (!fd_desk_act(a->store, got, err, sizeof(err))) fd_agent_fail(a, "There is no such number.");
        else fd_chat_sbadd(a->reply, sizeof(a->reply), &n, "%s", T("Deleted."));
    } else return false;
    return true;
}

void fd_agent_user(FdAgent *a, const char *text) {
    if (a->state == FD_AGENT_CONFIRM) fd_agent_confirm(a, false);
    a->failed = a->wrote = a->fold = false;
    a->steps = a->bad = 0;
    a->n_past = 0;
    a->nobody[0] = '\0';
    a->whose = 0;
    a->tried = a->saved = a->doubted = false;
    a->made = 0;
    a->did[0] = a->locked[0] = '\0';
    if (!a->reader && strncmp(text, "/resume", 7) == 0 && (!text[7] || text[7] == ' ')) {
        if (!talk_back(a, strtoll(text + 7, NULL, 10))) fd_agent_fail(a, "There is no earlier conversation that this AI may see.");
        return;
    }
    if (!a->reader && about_talks(a, text)) return;
    if (!a->reader && strcmp(text, "/compact") == 0) {
        a->cut = a->msgs.n;
        turn_end(a);
        if (shrinks(a) && a->cut) {
            (void)shrink(a, a->cut / 2, 0);
            snprintf(a->reply, sizeof(a->reply), "%s", T("The model keeps the newest questions and answers, and short what came before."));
            return;
        }
        if (!fold_begin(a)) fd_agent_fail(a, "There is no conversation yet.");
        return;
    }
    work_now(a);
    FdStr task = { 0 };
    FdWork w = a->work;
    for (size_t i = 0; few(a) && i < ROUTINES; i++) {
        const size_t n = strlen(k_routines[i].name);
        if (strncasecmp(text, k_routines[i].name, n) != 0 || (text[n] && text[n] != ' ')) continue;
        fd_agent_fail(a, "This task needs more than names and visit times, and this AI gets nothing else. "
                         "Choose a model on this computer for it (settings, O).");
        return;
    }
    snprintf(a->task_name, sizeof(a->task_name), "%s", "");
    if (!a->reader) {
        const char *const typed = text;
        text = task_text(a->store, text, &task);
        if (text != typed && !few(a)) snprintf(a->task_name, sizeof(a->task_name), "%.*s", (int)whole(typed, sizeof(a->task_name) - 1), typed);
    }
    if (few(a) && points(text)) {
        fd_agent_fail(a, "Files stay on this computer: this AI gets only names and visit times. "
                         "Choose a model on this computer for them (settings, O).");
        free(task.p);
        return;
    }
    free(a->typed);
    a->typed = NULL;
    /* A scan is read before the model is asked. Left to itself, a 9B one did not open
     * the picture and made up what is on it. */
    if (!a->reader && !few(a) && fd_work_point(&w, text, NULL, NULL, NULL, NULL)) a->typed = strdup(text);
    if (a->typed) a->state = FD_AGENT_SPLIT;
    else ask(a, text);
    free(task.p);
}

bool fd_agent_thinks(const FdAgentCfg *c) {
    return c->think != FD_THINK_OFF;
}

const char *fd_agent_request(FdAgent *a) {
    const FdChatLlm *l = &a->cfg.llm;
    FdStr *b = &a->body;
    b->n = 0;
    b->oom = false;
    work_now(a);
    str_add(b, "{\"model\":");
    str_json(b, l->model);
    if (l->anthropic) {
        str_add(b, ",\"max_tokens\":16000,\"output_config\":{\"effort\":\"");
        str_add(b, fd_agent_effort_name(a->cfg.effort));
        str_add(b, "\"},\"stream\":true");
        /* These models think anyway and are billed for it; this shows it. The
         * 4.5 ones refuse the field. */
        if (a->cfg.think && strstr(l->model, "claude") && !strstr(l->model, "-4-5"))
            str_add(b, ",\"thinking\":{\"type\":\"adaptive\",\"display\":\"summarized\"}");
        /* No beta features here, such as fallbacks after a refusal: Anthropic's
         * agreement for health data (BAA) covers only those that it lists. */
        /* 1 h on the frozen prefix (desk traffic is bursty), 5 min on the
         * growing tail (tool loops come back within seconds). */
        str_add(b, ",\"cache_control\":{\"type\":\"ephemeral\"},\"tools\":");
        const size_t from = b->n;
        tools_json(a, b, true);
        str_add(b, ",\"system\":[{\"type\":\"text\",\"text\":");
        system_json(a, b);
        const uint64_t front = b->oom ? a->front : fnv(0, b->p + from, b->n - from);
        if (a->front && a->front != front) thoughts_out(a); /* a folder was opened, the language changed */
        a->front = front;
        str_add(b, ",\"cache_control\":{\"type\":\"ephemeral\",\"ttl\":\"1h\"}}],\"messages\":[");
    } else {
        str_add(b, ",\"stream\":true,\"stream_options\":{\"include_usage\":true}");
        FdChatLlm loose = *l; /* at temperature 0 a model that is stuck says the same for ever */
        if (a->bad > 1 && !l->opt[FD_OPT_TEMP][0] && fd_chat_llm_is_local(l)) 
            snprintf(loose.opt[FD_OPT_TEMP], sizeof(loose.opt[0]), "%.2f", 0.2 + 0.15 * a->bad);
        fd_llm_opt_json(&loose, b);
        if (fd_chat_llm_is_local(l) && (!fd_agent_thinks(&a->cfg) || a->blunt || a->fold))
            str_add(b, ",\"reasoning_effort\":\"none\"");
        else if (a->cfg.think == FD_THINK_AUTO && fd_chat_llm_is_local(l)) { /* long enough to choose a call */
            char most[160];
            snprintf(most, sizeof(most), ",\"thinking_budget_tokens\":%d,\"reasoning_budget_message\":"
                     "\"\\nI know enough: now the call, or the answer.\\n\"", fd_llm_think(l));
            str_add(b, most);
            /* vLLM calls it otherwise and says nothing about a name that it does not know.
             * ponytail: known by its usual port; a setting of its own if somebody needs another one. */
            snprintf(most, sizeof(most), ",\"thinking_token_budget\":%d", fd_llm_think(l));
            if (strstr(l->url, ":8000/")) str_add(b, most);
        }
        str_add(b, ",\"tools\":");
        tools_json(a, b, false);
        str_add(b, ",\"messages\":[{\"role\":\"system\",\"content\":");
        system_json(a, b);
        str_add(b, "},");
        FdStr known = { 0 };
        if (remembered(a, &known)) {
            str_add(b, "{\"role\":\"user\",\"content\":");
            str_json(b, known.p ? known.p : "");
            str_add(b, "},{\"role\":\"assistant\",\"content\":\"I will.\"},");
        }
        b->oom = b->oom || known.oom;
        free(known.p);
    }
    str_addn(b, a->msgs.p ? a->msgs.p : "", a->fold ? a->cut : a->msgs.n);
    if (a->fold) { /* the same beginning, so that nothing is read twice */
        if (a->msgs.n > a->cut && !tail_is_user(a))
            str_add(b, ",{\"role\":\"assistant\",\"content\":\"One moment.\"}");
        str_add(b, ",{\"role\":\"user\",\"content\":");
        str_json(b, k_fold);
        str_add(b, "}");
    }
    str_add(b, "]}");
    if (b->oom || a->msgs.oom) {
        fd_agent_fail(a, "out of memory");
        return NULL;
    }
    FdSha256 h;
    uint8_t dig[32];
    fd_sha256_init(&h); /* the key scopes thinking blocks to their account */
    fd_sha256_update(&h, l->url, strlen(l->url) + 1);
    fd_sha256_update(&h, l->api_key, strlen(l->api_key) + 1);
    if (fd_host_is(l)) fd_sha256_update(&h, l->host, strlen(l->host) + 1);
    fd_sha256_update(&h, b->p, b->n);
    fd_sha256_final(&h, dig);
    for (int i = 0; i < 32; i++)
        snprintf(a->key + i * 2, 3, "%02x", (unsigned)dig[i]);
    a->replayed = false;
    a->steps++;
    return b->p;
}

char *fd_agent_warm(FdAgent *a) {
    if (a->state != FD_AGENT_IDLE) return NULL;
    const size_t n = a->msgs.n;
    msg_open(a, "user");
    str_add(&a->msgs, "\".\"}");
    const char *b = fd_agent_request(a);
    FdStr w = { 0 };
    if (b) {
        /* its own length counts, not the one that was set */
        const char *max = strstr(b, ",\"max_tokens\":"), *msgs = strstr(b, ",\"tools\":");
        str_add(&w, FD_WARM);
        if (max && max < msgs) {
            str_addn(&w, b + 1, (size_t)(max - b) - 1);
            b = max + 14 + strspn(max + 14, "0123456789") - 1;
        }
        str_add(&w, b + 1);
        a->steps--;
        a->msgs.p[a->msgs.n = n] = '\0';
    }
    if (!w.oom) return w.p;
    free(w.p);
    return NULL;
}

bool fd_agent_cached(FdAgent *a, char *resp, size_t cap) {
    a->replayed = a->cfg.cache && fd_llm_cache_get(a->store, a->key, resp, cap);
    if (a->replayed) a->replays++;
    return a->replayed;
}

static double j_path(const JNode *o, const char *k1, const char *k2) {
    double d = 0;
    const JNode *n = jd_get(o, k1);
    if (k2) { if (!j_num(n, k2, &d)) d = 0; }
    else if (!j_num(o, k1, &d)) d = 0;
    return d > 0 && d < 1e12 ? d : 0;
}

static void usage_of(const FdChatLlm *l, const JNode *root, double sum[5]) { /* as in owed */
    const JNode *u = jd_get(root, "usage");
    double pin, pcached, pout, in, cached, wrote = 0, out, wusd = 0;
    if (!u) return;
    fd_agent_price(l, &pin, &pcached, &pout);
    if (l->anthropic) {
        in = j_path(u, "input_tokens", NULL);
        cached = j_path(u, "cache_read_input_tokens", NULL);
        wrote = j_path(u, "cache_creation_input_tokens", NULL);
        double w1h = j_path(u, "cache_creation", "ephemeral_1h_input_tokens");
        if (w1h > wrote) w1h = wrote;
        out = j_path(u, "output_tokens", NULL);
        wusd = (w1h * 2.0 + (wrote - w1h) * 1.25) * pin;
    } else {
        cached = j_path(u, "prompt_tokens_details", "cached_tokens");
        in = j_path(u, "prompt_tokens", NULL) - cached;
        if (in < 0) in = 0;
        out = j_path(u, "completion_tokens", NULL);
    }
    sum[0] += in;
    sum[1] += cached;
    sum[2] += wrote;
    sum[3] += out;
    sum[4] += (in * pin + cached * pcached + wusd + out * pout) / 1e6;
}

static void pay(FdAgent *a) {
    a->tok_in += (long long)a->owed[0];
    a->tok_cached += (long long)a->owed[1];
    a->tok_written += (long long)a->owed[2];
    a->tok_out += (long long)a->owed[3];
    a->usd += a->owed[4];
    memset(a->owed, 0, sizeof(a->owed));
}

/* "query SELECT ... (5 rows)", "act add task, use stock (done)". */
static void note_call(FdAgent *a, const char *name, const JNode *input, bool ok, const char *out) {
    size_t n = strlen(a->did);
    const size_t from = n, room = sizeof(a->did);
    fd_chat_sbadd(a->did, room, &n, "%.40s", name ? name : "?");
    const JNode *ops = jd_get(input, "ops");
    const int file = file_tool(name);
    if (file == 2) { /* the plan showed the rest */
        const char *p = j_str(input, "path");
        fd_chat_sbadd(a->did, room, &n, " %.300s", p ? p : "?");
        input = NULL;
    }
    for (size_t i = 0; ops && ops->type == JJ_ARR && i < ops->n_items && i < 8; i++) {
        const char *op = j_str(ops->items[i], "op");
        fd_chat_sbadd(a->did, room, &n, "%s%.40s", i ? ", " : " ", op ? op : "?");
    }
    for (size_t i = 0; !ops && input && i < input->n_keys; i++)
        if (strcmp(input->keys[i], "password") != 0) /* it is on the screen, and in the log */
            fd_chat_sbadd(a->did, room, &n, " %.*s", jd_is_str(input->vals[i]) ? 160 :
                      (int)(input->vals[i]->raw_len < 60 ? input->vals[i]->raw_len : 60),
                      jd_is_str(input->vals[i]) ? input->vals[i]->s : input->vals[i]->raw);
    if (!ok) fd_chat_sbadd(a->did, room, &n, " (%.120s)", out);
    else if (file == 1 || (name && strcmp(name, "query") == 0)) {
        size_t rows = 0;
        for (const char *p = out; (p = strchr(p, '\n')) != NULL; p++) rows += p[1] != '(' && (!file || p[1]);
        fd_chat_sbadd(a->did, room, &n, file ? " (%zu line%s)" : " (%zu row%s)", rows + (file && out[0]),
                      rows + (file && out[0]) == 1 ? "" : "s");
    } else fd_chat_sbadd(a->did, room, &n, " (done)");
    for (size_t i = from; i < n; i++)
        if (a->did[i] == '\n') a->did[i] = ' ';
    fd_chat_sbadd(a->did, room, &n, "\n");
    fd_scrub(a->did + from);
}

/* A tool call, in either wire format. */
typedef struct {
    const char *name, *args, *id;
    const JNode *input;
    JNode *parsed;  /* to free */
} Call;

static bool call_read(bool anthropic, const JNode *c, Call *x) {
    memset(x, 0, sizeof(*x));
    x->id = j_str(c, "id");
    if (anthropic) {
        const char *type = j_str(c, "type");
        x->name = j_str(c, "name");
        x->input = jd_get(c, "input");
        return type && strcmp(type, "tool_use") == 0;
    }
    const JNode *fn = jd_get(c, "function");
    size_t at = 0;
    x->name = j_str(fn, "name");
    x->args = j_str(fn, "arguments");
    if (x->args && !x->args[0]) x->args = "{}";
    x->input = x->parsed = x->args ? json_parse_at(x->args, &at) : NULL;
    return true;
}

static void split_drop(FdAgent *a) {
    for (int i = 0; i < MAX_TASKS; i++) { free(a->task[i]); a->task[i] = NULL; }
    a->n_tasks = 0;
    free(a->found.p);
    memset(&a->found, 0, sizeof(a->found));
}

/* The questions of the first split in a response, if there is one. */
static void split_find(FdAgent *a, const JNode *calls) {
    split_drop(a);
    for (size_t i = 0; !a->reader && !few(a) && !a->n_tasks && i < calls->n_items; i++) {
        Call x;
        if (call_read(a->cfg.llm.anthropic, calls->items[i], &x) && x.name && strcmp(x.name, "split") == 0) {
            const JNode *t = jd_get(x.input, "tasks");
            for (size_t k = 0; t && t->type == JJ_ARR && k < t->n_items; k++)
                if (jd_is_str(t->items[k]) && t->items[k]->s[0] && a->n_tasks < MAX_TASKS &&
                    (a->task[a->n_tasks] = strdup(t->items[k]->s)) != NULL) a->n_tasks++;
        }
        jnode_free(x.parsed);
    }
}
