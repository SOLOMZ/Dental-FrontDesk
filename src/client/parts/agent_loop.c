/* The loop: a request, its answer, the calls in it, the approval, the next request.
 *
 * A part of fd_agent.c, which includes it: not compiled by itself. */

/* ---- a page in handwriting: the model itself looks at it, in a talk of its own ---- */

typedef struct { FdAgent *a; FdTokOn on; void *ud; } Eyes;

static bool eyes_on(void *ud, FdTokKind k, const char *t) {
    const Eyes *e = (const Eyes *)ud;
    (void)k; (void)t; /* its words are for the file, not for the screen */
    return !e->on || e->on(e->ud, FD_TOK_WAIT, "");
}

/* A small model may write one line again and again until it is stopped. */
static void once_only(FdStr *s) {
    size_t to = 0, last = 0, ln = 0;
    int same = 0;
    for (size_t i = 0; i < s->n;) {
        const char *const nl = (const char *)memchr(s->p + i, '\n', s->n - i);
        const size_t n = nl ? (size_t)(nl - s->p) - i : s->n - i;
        same = to && n && n == ln && memcmp(s->p + i, s->p + last, n) == 0 ? same + 1 : 0;
        if (same < 3) { /* three lines alike can be true */
            memmove(s->p + to, s->p + i, n + (nl != NULL));
            last = to;
            ln = n;
            to += n + (nl != NULL);
        }
        i += n + (nl != NULL);
    }
    if (s->p) s->p[s->n = to] = '\0';
}

static bool see(void *ud, const char *picture, FdStr *text, char *why, size_t cap) {
    static const char ASK[] = "Write down exactly what is written on this page, line by line, in its own language. "
                              "Nothing else: no comment, no translation.";
    Eyes *const e = (Eyes *)ud;
    const FdChatLlm *const l = &e->a->cfg.llm;
    const char *const data = strstr(picture, ";base64,");
    char *const resp = (char *)malloc(FCHAT_REPLY_CAP);
    FdStr b = { 0 };
    str_add(&b, "{\"model\":");
    str_json(&b, l->model);
    str_add(&b, ",\"stream\":true");
    if (l->anthropic) str_add(&b, ",\"max_tokens\":8000");
    else str_add(&b, ",\"stream_options\":{\"include_usage\":true}");
    if (!l->anthropic && fd_chat_llm_is_local(l)) str_add(&b, ",\"temperature\":0,\"max_tokens\":3000,\"reasoning_effort\":\"none\"");
    str_add(&b, ",\"messages\":[{\"role\":\"user\",\"content\":[{\"type\":\"text\",\"text\":");
    str_json(&b, ASK);
    if (l->anthropic) {
        str_add(&b, "},{\"type\":\"image\",\"source\":{\"type\":\"base64\",\"media_type\":\"");
        str_addn(&b, picture, data ? (size_t)(data - picture) : 0);
        str_add(&b, "\",\"data\":\"");
        str_add(&b, data ? data + 8 : "");
    } else {
        str_add(&b, "},{\"type\":\"image_url\",\"image_url\":{\"url\":\"data:");
        str_add(&b, picture);
    }
    str_add(&b, "\"}}]}]}");
    bool ok = data && resp && !b.oom;
    char err[300] = "out of memory";
    ok = ok && fd_chat_llm_complete(l, b.p, eyes_on, e, resp, FCHAT_REPLY_CAP, err, sizeof(err)) == FD_OK;
    if (ok) {
        size_t pos = 0;
        JNode *const root = json_parse_at(resp, &pos);
        const JNode *c = jd_get(root, "content"), *const ch = jd_get(root, "choices");
        if (ch && ch->type == JJ_ARR && ch->n_items) c = jd_get(jd_get(ch->items[0], "message"), "content");
        if (jd_is_str(c)) str_add(text, c->s);
        else for (size_t i = 0; c && c->type == JJ_ARR && i < c->n_items; i++) {
            const char *const t = j_str(c->items[i], "text");
            if (t) str_add(text, t);
        }
        usage_of(l, root, e->a->owed);
        jnode_free(root);
        once_only(text);
        ok = text->n > 0;
        snprintf(err, sizeof(err), "the model saw nothing on it");
    }
    if (!ok) snprintf(why, cap, strcmp(err, "stopped") == 0 ? "%s" : "handwriting was not read by the model: %s", err);
    free(resp);
    free(b.p);
    return ok;
}

/* Files to read that take a while: is there one? With go, reads them. */
static bool look(FdAgent *a, const JNode *calls, bool go, FdTokOn on, void *ud) {
    bool any = false;
    for (size_t i = 0; calls && i < calls->n_items && fd_work_any(&a->work); i++) {
        Call x;
        if (call_read(a->cfg.llm.anthropic, calls->items[i], &x) && x.name && strcmp(x.name, "read") == 0) {
            const JNode *const p = jd_get(x.input, "password");
            char pass[200] = ""; /* a model writes 1234 as a number */
            if (p && p->type != JJ_NULL) snprintf(pass, sizeof(pass), "%.*s", jd_is_str(p) ? 190 : p->raw_len < 190 ? (int)p->raw_len : 190,
                                                  jd_is_str(p) ? p->s : p->raw);
            const bool slow = fd_work_slow(&a->work, j_str(x.input, "path"), pass);
            Eyes e = { a, on, ud };
            if (slow && go) fd_work_look(&a->work, j_str(x.input, "path"), pass, &(FdEyes){ see, &e }, on, ud);
            any = any || slow;
        }
        jnode_free(x.parsed);
    }
    return any;
}

static bool is_backup(const Call *x) { return x->name && strcmp(x->name, "backup") == 0; }

static bool must_ask(const FdAgent *a, const Call *x, bool risky) {
    return is_backup(x) || a->cfg.autopilot == FD_AUTO_OFF || (risky && a->cfg.autopilot != FD_AUTO_ALL);
}

/* Was this very call made before in this turn, and came the same of it? Small
 * models then ask it again until the steps run out. */
#define DONE_IT "\1done" /* in the place of a result: this very change was made in this turn */
#define SAID_NO "\1no no" /* or a person declined it twice: small models went on sending it, up to 18 times */
static bool said_before(FdAgent *a, const Call *x, const char *out, bool keep) {
    const JNode *in = is_backup(x) ? NULL : x->input, *who = x->name && strcmp(x->name, "query") == 0 ? jd_get(in, "patient") : NULL;
    if (who) in = who; /* all else beside it changes nothing: one asked for 24 dates */
    const char *const part[] = { x->name ? x->name : "", in ? in->raw : "", out };
    const size_t len[] = { strlen(part[0]), in ? in->raw_len : 0, strlen(out) };
    uint64_t h = 0;
    for (int i = 0; i < 3; i++) h = fnv(fnv(h, part[i], len[i]), "", 1); /* a zero between them */
    if (out[0] != '\1') h = fnv(h, (const char *)&a->shrunk, sizeof(a->shrunk)); /* what was left out since may be asked for again */
    const unsigned max = sizeof(a->past) / sizeof(a->past[0]);
    for (unsigned i = 0; i < a->n_past && i < max; i++)
        if (a->past[i] == h) return true;
    if (keep) a->past[a->n_past++ % max] = h;
    return false;
}

/* "Jane, Dow" where the user wrote "Jane Dow": the last name goes first. */
static bool swapped(const char *low, const char *name) {
    char w[170], *c;
    snprintf(w, sizeof(w), "%.160s", name);
    lower(w);
    if (!(c = strchr(w, ',')) || !c[1]) return false;
    memmove(c, c + 1, strlen(c)); /* "jane, dow" -> "jane dow" */
    return strstr(low, w) != NULL;
}

static bool somebody_new(const char *low) {
    return fits(low, "new|add|regist|creat|enter|enrol|sign up|جديد|أضف|اضف|سجل|تسجيل");
}

/* What of one operation is not what the user said. 0: nothing, 1: said once, 2: not to be done in this turn. */
/* The visit that a change is about, as it is now. */
static bool visit_now(FdStore *store, const char *op, const JNode *o, Appointment *is) {
    FdStr t = { 0 };
    JNode *to = NULL;
    char why[600];
    int64_t id = 0;
    const bool ok = strcmp(op, "update_appointment") == 0 && aim(store, op, o, &t, &to, why, sizeof(why)) == FD_OK &&
                    j_int(to ? to : o, "id", 1, 9e15, &id) && fd_appt_get(store, id, is) == FD_OK;
    jnode_free(to);
    free(t.p);
    return ok;
}

static int op_doubt(const FdAgent *a, const char *low, const Said *said, int n, const JNode *o, size_t ops, char *out, size_t cap) {
    const char *const op = j_str(o, "op");
    bool clock = false, plain = false, seat = false, len = false;
    double d = 0, chair = 0, minutes = 0;
    char x[40], y[40];
    if (!op) return 0;
    const bool visit = strcmp(op, "add_appointment") == 0 || strcmp(op, "update_appointment") == 0;
    const bool sits = j_num(o, "chair", &d) || j_num(o, "operatory", &d) || j_num(o, "operatory_id", &d), lasts = jd_get(o, "duration_min") != NULL;
    for (int i = 0; i < n; i++) {
        clock = clock || said[i].clock;
        plain = plain || !said[i].clock;
        if (said[i].chair) chair = said[i].v, seat = seat || (sits && d == chair);
        if (said[i].len) minutes = said[i].v, len = true;
    }
    char as[60];
    int asked = -1, other = -1; /* the line for it: "book" is no reason to move a visit, and "remind me to order aprons"
                                  * none to count them. Not for the details of a patient: many ways lead there */
    snprintf(as, sizeof(as), "\"op\":\"%.40s\"", op);
    for (int i = 0; asked < 1 && i < (int)(sizeof(ASKED) / sizeof(ASKED[0])); i++) {
        if (!strstr(ASKED[i].call, "act {") || !fits(low, ASKED[i].words)) continue;
        asked = strstr(ASKED[i].call, as) != NULL;
        bool same = !a->wrote && !a->nobody[0]; /* those two have an answer of their own below */
        for (size_t k = 0; !same && k < sizeof(ASKED) / sizeof(ASKED[0]); k++) same = ASKED[k].kind == ASKED[i].kind && strstr(ASKED[k].call, as);
        if (!asked && other < 0 && same && ASKED[i].kind != 'P') other = i;
    }
    if (question(low)) /* "what must be ordered?" set the stock, twice */
        return snprintf(out, cap, asked == 1 ? "the user asked a question and wants no change: answer it, with query if you need to. Only if "
                        "they do want %s" : "the user asked a question and wants no change, so no %s: answer it, with query if you need to",
                        op), asked == 1 ? 1 : 2;
    if (asked == 0 && other >= 0 && strcmp(op, "receive_stock") == 0 && strstr(ASKED[other].call, "use_stock") &&
        !fits(low, "in|came|come|got|arriv|bought|new|order|supplier|وصل|شحن|طلب")) /* however often it is sent */
        return snprintf(out, cap, "the user said %s: that goes out of the stock, and nothing came in. Send one operation, use_stock, "
                        "with the same item and number", ASKED[other].what), 2;
    if (asked == 0 && other >= 0 && ASKED[other].kind == 'K' && j_num(o, "qty", &d) && j_str(o, "item"))
        return snprintf(out, cap, "the user said %s: %s. Only if they do want %s", ASKED[other].what, strstr(ASKED[other].call, "use_stock")
                        ? "that goes out of the stock, so the same call with \"op\":\"use_stock\"" : strstr(ASKED[other].call, "receive_stock")
                        ? "that comes into the stock, so the same call with \"op\":\"receive_stock\""
                        : "that is what there is now, so \"op\":\"set_stock\" with that number", op), 1;
    if (asked == 0 && other >= 0)
        return snprintf(out, cap, "the user asked for %s, and that is no %s: %s. Only if they do want %s", ASKED[other].what, op,
                        ASKED[other].call, op), 1;
    if (asked != 1 && strcmp(op, "update_appointment") == 0 && jd_get(o, "date") && jd_get(o, "time") &&
        !fits(low, "instead|make|earlier|later|push|delay|bring|chang|set|switch|swap|بدل|غير|أخر|قدم"))
        return snprintf(out, cap, "the user did not say that a visit is moved. For a new one send add_appointment with the same fields. "
                        "Only if one that is there gets another time"), 1;
    /* done, and then it looks for more to do: "broke 6 syringes" was set to what is left, and then 6 more went out */
    if (a->wrote && (asked == 0 || (asked < 0 && n < 2 && strstr(op, "_stock"))))
        return snprintf(out, cap, "what the user asked for is saved, and they said nothing of %s: tell them what was done. Only if they "
                        "did ask for it", op), 1;
    const JNode *const set = jd_get(o, "set");
    if (strcmp(op, "update_patient") == 0 && (jd_get(o, "allergies") || jd_get(set, "allergies")) &&
        !fits(low, "allerg|react|intoleran|sensitiv|حساسي|تحسس"))
        return snprintf(out, cap, "the user did not call it an allergy. What else is to be remembered of a patient is a note: "
                        "{\"op\":\"add_note\",\"patient_name\":..,\"author\":who says it,\"body\":what}"), 1;
    const fd_id_t line = strcmp(op, "forget") == 0 ? known_line(a, low, NULL) : 0;
    if (line && j_num(o, "id", &d) && d != (double)line)
        return snprintf(out, cap, "that is another number: what the user wants to forget is {\"op\":\"forget\",\"id\":%lld}", (long long)line), 2;
    const char *const body = strcmp(op, "add_note") == 0 ? j_str(o, "body") : NULL;
    if (body && !a->named && fits(low, "remember&!remember to|from now on|keep in mind|تذكر أن|تذكّر أن|من الآن فصاعد"))
        return snprintf(out, cap, "that is about the clinic and no patient. Send {\"op\":\"remember\",\"title\":what the user said}. Only if "
                        "they do mean a patient"), 1;
    for (int i = 0; body && i < n; i++) { /* "sensitive to cold" is no note without its "tooth 14" */
        Said in[16];
        const int m = numbers(body, in, 16);
        bool has = said[i].clock;
        for (int k = 0; k < m; k++) has = has || in[k].v == said[i].v;
        if (!has) return snprintf(out, cap, "the user also said %g: write the note in their words, whole", said[i].v), 1;
    }
    if (body && strpbrk(low, "\xd8\xd9") && !strpbrk(body, "\xd8\xd9"))
        return snprintf(out, cap, "write the note in the user's own words, in Arabic"), 1;
    if (strcmp(op, "add_referral") == 0) {
        const bool haste = fits(low, "urgent|asap|as soon as|right away|emergency|immediately|عاجل|مستعجل|طارئ") &&
                           !fits(low, "not urgent|غير عاجل|غير مستعجل");
        if (haste != (j_num(o, "urgent", &d) && d != 0))
            return snprintf(out, cap, haste ? "the user said urgent: send \"urgent\":1"
                                            : "the user did not say that it is urgent: leave urgent out"), 1;
    }
    if (ops == 1 && n == 2 && !said[0].clock && fits(low, "payments of|instalments of|installments of|دفعات") &&
        j_num(o, "amount_dollars", &d) && d != said[0].v * said[1].v)
        return snprintf(out, cap, "%g payments of $%g are $%g: send \"amount_dollars\":%g", said[0].v, said[1].v, said[0].v * said[1].v,
                        said[0].v * said[1].v), 1;
    Appointment now = { 0 };
    const bool there = visit && visit_now(a->store, op, o, &now);
    if (there && jd_get(o, "date") && now.visit_state != VISIT_BOOKED && !strstr(s_times, fd_local_fmt(now.start_utc, "%H:%M", y, sizeof(y)))) {
        char open[400];
        (void)visits_of(a->store, now.patient_id, false, open, sizeof(open));
        const fd_id_t next = only_one(open, " BOOKED");
        if (next) return snprintf(out, cap, "the visit at %s is %s already, and another one is still to come: send \"id\":%lld for that. Only if the "
                                  "first one is meant", y, fd_visit_state_str(now.visit_state), (long long)next), 1;
    }
    if (visit && chair > 0 && !seat)
        return snprintf(out, cap, "the user said chair %g: send \"chair\":%g", chair, chair), 1;
    if (visit) { /* the day in one call and the time in the next: then one of them was forgotten */
        FdStr t = { 0 };
        char day[11];
        int clocks = 0, at = 0;
        say_days(low, &t, day);
        free(t.p);
        for (int i = 0; i < n; i++) if (said[i].clock) clocks++, at = i;
        if (there) { /* "the 11:00 visit today to chair 4": there it is already */
            if (strcmp(day, fd_local_fmt(now.start_utc, "%Y-%m-%d", x, sizeof(x))) == 0) day[0] = '\0';
            snprintf(y, sizeof(y), "%02d:%02d", clocks ? hour_of(&said[at]) : 0, clocks ? said[at].min : 0);
            if (strcmp(y, fd_local_fmt(now.start_utc, "%H:%M", x, sizeof(x))) == 0) clocks = 0;
        }
        x[0] = '\0';
        if (clocks == 1) snprintf(x, sizeof(x), "\"time\":\"%02d:%02d\"", hour_of(&said[at]), said[at].min);
        if ((clocks == 1 && !jd_get(o, "time")) || (day[0] && !jd_get(o, "date")))
            return snprintf(out, cap, "the user said a %s. Nothing is saved yet: send %s%.10s%s%s together. Only if that is when the visit is now",
                            day[0] && x[0] ? "day and a time" : x[0] ? "time" : "day", day[0] ? "\"date\":\"" : "", day,
                            day[0] ? x[0] ? "\"," : "\"" : "", x), 1;
    }
    const char *const proc = j_str(o, "procedure") ? j_str(o, "procedure") : j_str(o, "procedure_code");
    char code[8], is[24] = "", but[sizeof(a->asked)];
    bool more = false;
    snprintf(but, sizeof(but), "%s", low);
    no_name(but, j_str(o, "patient_name") ? j_str(o, "patient_name") : "");
    const char *const named = visit ? code_in(but, code, &more) : NULL;
    if (proc) meant("procedure", proc, is);
    if (named && (proc ? !code_fits(but, is[0] ? is : proc) : strcmp(op, "add_appointment") == 0))
        return snprintf(out, cap, "the user said %s: send \"procedure\":\"%s\"%s", named, code,
                        more ? ", or the code of the other thing if this visit is for that" : ""), 1;
    const bool by = fits(low, "minutes longer|minutes shorter|minutes more|minutes less|longer by|shorter by|دقيقة أطول|دقيقة أقصر|دقيقة إضافية");
    const double was = there ? (double)(now.end_utc - now.start_utc) / 60 : 0, to = fits(low, "minutes shorter|minutes less|shorter by|دقيقة أقصر")
                       ? was - minutes : was + minutes;
    if (visit && len && by && was > 0 && to > 0 && !(j_num(o, "duration_min", &d) && d == to))
        return snprintf(out, cap, "the visit takes %g minutes now, so its new length is %g: send \"duration_min\":%g", was, to, to), 1;
    if (visit && len && by && was <= 0 && (!lasts || (j_num(o, "duration_min", &d) && d == minutes)))
        return snprintf(out, cap, "%g minutes is by how much the visit changes. duration_min is its whole new length: query the patient to "
                        "see how long it is now", minutes), 1;
    if (visit && len && !lasts)
        return snprintf(out, cap, "the user said %g minutes: send \"duration_min\":%g", minutes, minutes), 1;
    for (size_t k = 0; k < o->n_keys; k++) {
        const char *const key = o->keys[k], *const v = j_str(o, key), *const dollars = strstr(key, "_dollars"), *const cents = strstr(key, "_cents");
        const bool num = j_num(o, key, &d);
        bool ok = false;
        if ((strcmp(key, "date") == 0 || strcmp(key, "due_date") == 0) && v) {
            fd_utc_t day = day_word(v), want;
            if (!day && strlen(v) == 10) day = fd_local_utc(v, "12:00");
            if (day_said(low, day, &want) != 0) continue;
            const int dom = day > 0 ? atoi(fd_local_fmt(day, "%d", x, sizeof(x))) : -1;
            for (int i = 0; i < n; i++) ok = ok || said[i].v == dom; /* "the 5th" */
            if (ok) continue;
            snprintf(out, cap, "%s %s is %s. The user said another day: %s", key, v, day > 0 ? fd_local_fmt(day, "a %A", x, sizeof(x))
                     : "no day", fd_local_fmt(want, "%A %Y-%m-%d", y, sizeof(y)));
            return 1;
        }
        if (strcmp(key, "time") == 0 && v) {
            int h = 0, m = 0;
            if (sscanf(v, "%d:%d", &h, &m) != 2) continue;
            size_t w = 0;
            x[0] = '\0';
            for (int i = 0; i < n; i++) {
                const int at = hour_of(&said[i]);
                ok = ok || (!said[i].chair && !said[i].len && m == 0 && h == at && said[i].v <= 24); /* "from 9:30 to 3" */
                if (!said[i].clock) continue;
                ok = ok || (said[i].min == m && (said[i].pm || said[i].am ? h == at : h % 12 == at % 12));
                fd_chat_sbadd(x, sizeof(x), &w, "%s%02d:%02d", w ? " or " : "", at, said[i].min);
            }
            if (ok || (!clock && strcmp(op, "update_appointment") != 0)) continue;
            if (clock) snprintf(out, cap, "time %s is wrong, the user said %s", v, x);
            else snprintf(out, cap, "the user named no time, so not %s: leave time out, and it stays as it is", v);
            return 1;
        }
        if (strcmp(key, "item") == 0 && v && atoi(v) == 0 && !strpbrk(low, "\xd8\xd9")) { /* "masks" is enough for "Face masks M" */
            for (const char *p = v; *p && !ok; p += strspn(p, " ,-/")) {
                const size_t w = strcspn(p, " ,-/");
                snprintf(x, sizeof(x), "%.*s", (int)(w < 4 ? w : w > 5 ? w - 2 : w - 1), p);
                lower(x);
                ok = w > 0 && strstr(low, x);
                p += w;
            }
            if (ok) continue;
            snprintf(out, cap, "the user did not name %.60s: item is what they call it", v);
            return 1;
        }
        if (by && strcmp(key, "duration_min") == 0) continue;
        if (!num || !plain || !(dollars || cents || strcmp(key, "qty") == 0 || strcmp(key, "duration_min") == 0)) continue;
        const double real = cents ? d / 100 : d;
        size_t w = 0;
        for (int i = 0; i < n; i++)
            ok = ok || fabs(said[i].v - real) < 0.005 || (key[0] == 'd' && !dollars && fabs(said[i].v * 60 - real) < 0.005);
        for (int i = 0; i < n; i++) /* "3 payments of $50": 150 is theirs too */
            for (int j = 0; j < i; j++)
                ok = ok || fabs(said[i].v * said[j].v - real) < 0.005 || fabs(said[i].v + said[j].v - real) < 0.005 ||
                     fabs(fabs(said[i].v - said[j].v) - real) < 0.005;
        if (ok) continue;
        if (strcmp(op, "set_stock") == 0) /* 50 - 2 = 48 is right, and "send 2" would make it wrong */
            return snprintf(out, cap, "set_stock is only for what the user counted on the shelf, and they did not say %g. Send their own "
                            "number: use_stock if that many went out, receive_stock if that many came in, set_stock if that many are left",
                            d), 1;
        int one = -1, all = 0;
        for (int i = 0; i < n; i++) if (!said[i].clock) one = i, all++;
        if (all == 1) return snprintf(out, cap, "%s %g is wrong, the user said %g: send \"%s\":%g", key, d, said[one].v, key,
                                      cents ? said[one].v * 100 : said[one].v), 1;
        fd_chat_sbadd(out, cap, &w, "%s %g is not from the user. Their numbers:", key, d);
        for (int i = 0; i < n; i++) if (!said[i].clock) fd_chat_sbadd(out, cap, &w, " %g", said[i].v);
        fd_chat_sbadd(out, cap, &w, ". Send theirs, or leave %s out if none of them is meant", key);
        return 1;
    }
    const bool add = strcmp(op, "add_patient") == 0;
    const char *const name = add ? j_str(o, "name") : strcmp(op, "update_patient") == 0 ? j_str(jd_get(o, "set"), "name") : NULL;
    const char *const old = add ? NULL : j_str(o, "patient_name");
    if (!name) return 0;
    snprintf(x, sizeof(x), "%.39s", old ? old : "");
    lower(x);
    if (old && names(x, name))
        return snprintf(out, cap, "the wrong and the right name are the same. Send {\"op\":\"rename_patient\",\"from\":the wrong name, "
                        "as the patient is called here now,\"to\":the right one}"), 1;
    if (swapped(low, name)) {
        const char *const c = strchr(name, ',');
        return snprintf(out, cap, "the last name goes first: '%s, %.*s'", c + 1 + strspn(c + 1, " "), (int)(c - name), name), 1;
    }
    if (!add || !a->nobody[0]) return 0; /* whatever the spelling: it tried others in between */
    if (somebody_new(low)) return 0;
    return snprintf(out, cap, "%.80s is no patient here, and the user did not ask for a new one. Add nobody. Answer the user now: there "
                    "is no patient of that name", name), 2;
}

/* The operations of a call, as a list or one alone, or as text, which small models send. */
static size_t ops_of(const JNode *in, const JNode **ops, JNode **parsed) {
    size_t pos = 0;
    *ops = jd_get(in, "ops");
    *parsed = NULL;
    if (!*ops) *ops = in;
    if (jd_is_str(*ops)) *ops = *parsed = json_parse_at((*ops)->s, &pos);
    return !*ops ? 0 : (*ops)->type == JJ_ARR ? (*ops)->n_items : 1;
}
static const JNode *op_at(const JNode *ops, size_t i) { return ops->type == JJ_ARR ? ops->items[i] : ops; }

static void clocks(const FdAgent *a) { /* for of_that_time() and only_one() */
    char low[sizeof(a->asked)];
    Said said[32];
    size_t w = 0;
    s_times[0] = '\0';
    snprintf(low, sizeof(low), "%s", a->asked);
    lower(low);
    for (int i = 0, n = numbers(low, said, 32); i < n; i++)
        if (said[i].clock) fd_chat_sbadd(s_times, sizeof(s_times), &w, "%02d:%02d ", hour_of(&said[i]), said[i].min);
    FdStr t = { 0 };
    say_days(low, &t, s_day);
    free(t.p);
}

/* Did the user say that this has happened? "came back" is RETURNED: who comes back has been there. */
static bool told(const FdAgent *a, const JNode *in) {
    char low[sizeof(a->asked)], as[60];
    const JNode *ops;
    JNode *parsed;
    const size_t count = ops_of(in, &ops, &parsed);
    bool all = count > 0;
    snprintf(low, sizeof(low), "%s", a->asked);
    lower(low);
    for (size_t k = 0; all && k < count; k++) {
        const char *const st = j_str(op_at(ops, k), "status");
        bool said = !st;
        snprintf(as, sizeof(as), "\"status\":\"%.40s\"", st ? st : "");
        for (size_t i = 0; !said && i < sizeof(ASKED) / sizeof(ASKED[0]); i++) said = strstr(ASKED[i].call, as) && fits(low, ASKED[i].words);
        all = said;
    }
    jnode_free(parsed);
    return all;
}

/* Something was saved: these lines of the list are done. */
static void made(FdAgent *a, const JNode *in) {
    const JNode *ops;
    JNode *parsed;
    char as[60];
    _Static_assert(sizeof(ASKED) / sizeof(ASKED[0]) <= 64, "made has 64 bits");
    for (size_t k = 0, count = ops_of(in, &ops, &parsed); k < count; k++) {
        const char *const op = j_str(op_at(ops, k), "op");
        snprintf(as, sizeof(as), "\"op\":\"%.40s\"", op ? op : "");
        for (size_t i = 0; i < sizeof(ASKED) / sizeof(ASKED[0]); i++) if (strstr(ASKED[i].call, as)) a->made |= UINT64_C(1) << i;
    }
    jnode_free(parsed);
}

/* The same for all operations of a call. */
static bool doubt(FdAgent *a, const Call *x, char *out, size_t cap) {
    Said said[32];
    char low[sizeof(a->asked)], why[500];
    const JNode *ops;
    JNode *parsed;
    if (few(a) || strcmp(x->name, "act") != 0) return false;
    size_t count = ops_of(x->input, &ops, &parsed);
    snprintf(low, sizeof(low), "%s", a->asked);
    lower(low);
    for (size_t i = 0; i < count; i++) { /* a note in a record or a file said it: it would stand in every conversation */
        const char *const op = j_str(op_at(ops, i), "op");
        if (!op || (strcmp(op, "remember") != 0 && strcmp(op, "forget") != 0) ||
            fits(low, "remember|forget|from now on|keep in mind|always|never|no longer|memor|تذكر|تذكّر|انس|ذاكر|من الآن|دائم")) continue;
        jnode_free(parsed);
        return snprintf(out, cap, "Not done: only the user says what is to be remembered or forgotten, and they said nothing of it. "
                        "Answer them in words now."), true;
    }
    if (!fd_chat_llm_is_local(&a->cfg.llm)) count = 0;
    const int nums = numbers(low, said, 32);
    int is = said_before(a, x, "\1doubt", false) && !a->unthought ? -1 : 0; /* -1: only what may not be done at all */
    for (size_t i = 0; is < 1 && i < count; i++) {
        const int d = op_doubt(a, low, said, nums, op_at(ops, i), count, why, sizeof(why));
        if (d > (is < 0)) is = d;
    }
    jnode_free(parsed);
    if (is > 0) snprintf(out, cap, "Not done: does this say what the user said? %s%s", why, is == 2 ? "." : strstr(why, "Only if") ? ": send it once more."
                         : ". Put that right and send the same operation again.");
    return is > 0;
}

/* A change to a file: worked out for the plan, and once more when it was
 * accepted. Only what the person saw is saved: the file may have changed since. */
static bool run_change(FdAgent *a, const JNode *input, bool edit, bool commit, const char *shown,
                       size_t len, char *out, size_t cap) {
    FdDraft d;
    char err[1600];
    bool ok = fd_work_draft(&a->work, input, edit, &d, err, sizeof(err));
    if (!ok) snprintf(out, cap, "%s", err);
    else if (!commit) {
        const bool fits = d.plan.n < cap;
        memcpy(out, fits ? d.plan.p : "", fits ? d.plan.n + 1 : 1); /* "" = too long to be shown */
    } else if (shown && (d.plan.n != len || memcmp(d.plan.p, shown, len) != 0)) {
        snprintf(out, cap, "The file has changed since the user approved. Nothing was saved: read it again.");
        ok = false;
    } else {
        ok = fd_work_save(&a->work, &d, out, cap);
        if (ok) (void)fd_audit_append(a->store, s_actor, "AGENT_FILE", d.path);
    }
    fd_work_drop(&d);
    return ok;
}

/* A copy of the whole clinic. Whoever types its password says yes to that: fd_agent_pass, on autopilot too. */
static bool run_backup(FdAgent *a, bool commit, char *out, size_t cap) {
    char at[1200] = "";
    if (!fd_store_file(a->store) || !fd_vault_on())
        return snprintf(out, cap, "This clinic has no password, so nobody can confirm a backup with it. Tell the user: A, \"Back up now\" "
                        "makes the copy, and A, \"Encryption\" sets a password"), false;
    if (!commit) return snprintf(out, cap, "[1] back up the clinic now, into the folder backups\n"), true;
    if (fd_store_daily_backup(a->store, true, at, sizeof(at)) != FD_OK)
        return snprintf(out, cap, "The backup could not be made: %.300s", at), false;
    const char *const name = strrchr(at, '/') ? strrchr(at, '/') + 1 : at;
    (void)fd_audit_append(a->store, s_actor, "BACKUP", name);
    a->backed = true;
    snprintf(out, cap, "The clinic is backed up: %s in the folder backups", name);
    return true;
}

static bool agent_act(FdAgent *a, const JNode *input, bool commit, const char *shown, size_t len, bool *ask,
                      char *out, size_t cap) {
    s_few = few(a);
    const bool ok = run_act(a->store, input, commit, shown, len, ask, out, cap);
    s_few = false;
    return ok;
}

/* The dry run of a call that changes something; risky = ask on autopilot too. */
static bool try_change(FdAgent *a, const char *name, const JNode *input, bool *risky, char *out, size_t cap) {
    if (strcmp(name, "act") == 0) return agent_act(a, input, false, NULL, 0, risky, out, cap);
    *risky = true;
    if (strcmp(name, "backup") == 0) return run_backup(a, false, out, cap);
    return run_change(a, input, strcmp(name, "edit") == 0, false, NULL, 0, out, cap);
}

/* ---- all tool calls of one answer: first a plan for the person, then the real thing ---- */

/* What the calls of one answer came to together. */
typedef struct {
    bool none;         /* somebody asked for is no patient here ... */
    bool insists;      /* ... and it wants to add them all the same */
    bool moved;        /* some call worked, or a person answered */
    bool again;        /* the same for the third time: as if it had not been said, and a little warmer */
    bool lost, wrong;  /* it does not get on without a password; the one it has is wrong */
    size_t plan_n;     /* how much of the plan belongs to the calls so far */
    char low[sizeof(((FdAgent *)0)->asked)]; /* the request, in small letters */
} Round;

static char s_room[sizeof(((FdAgent *)0)->plan)]; /* one result; too large for the stack of a helper */

static const JNode *held_calls(const FdAgent *a, JNode **root) {
    size_t pos = 0;
    *root = json_parse_at(a->held, &pos);
    return a->cfg.llm.anthropic ? jd_get(*root, "content")
           : jd_get(jd_get(jd_get(*root, "choices")->items[0], "message"), "tool_calls");
}

/* Is there one call and no other in the answer? Text and thoughts are none. */
static bool alone(const FdAgent *a, const JNode *calls) {
    int n = 0;
    for (size_t i = 0; i < calls->n_items; i++) {
        Call x;
        n += call_read(a->cfg.llm.anthropic, calls->items[i], &x);
        jnode_free(x.parsed);
    }
    return n == 1;
}

/* Is this call one that changes something? *file: 1 reads files, 2 changes them. */
static bool call_acts(FdAgent *a, Call *x, int *file) {
    *file = fd_work_any(&a->work) ? file_tool(x->name) : 0;
    const bool act = *file == 2 || is_backup(x) || (x->name && strcmp(x->name, "act") == 0);
    if (act) clocks(a);
    s_steps = act && (told(a, x->input) || said_before(a, x, "\1steps", false));
    return act;
}

/* Tries every change without saving it and puts into a->plan what a person has to see. True: there is
 * something. A batch that cannot apply is not shown: the model gets the error on the real pass. */
static bool plan_calls(FdAgent *a) {
    JNode *root;
    const JNode *calls = held_calls(a, &root);
    size_t n = 0;
    int file;
    a->plan[0] = '\0';
    a->shown = 0;
    a->pass = a->backed = false;
    for (size_t i = 0; calls && i < calls->n_items && i < 64; i++) {
        Call x;
        bool ask = false;
        const size_t from = n;
        if (!call_read(a->cfg.llm.anthropic, calls->items[i], &x)) continue;
        s_room[0] = '\0';
        if (call_acts(a, &x, &file) && x.input && !a->reader && !said_before(a, &x, DONE_IT, false) &&
            !said_before(a, &x, SAID_NO, false) &&
            !doubt(a, &x, s_room, sizeof(s_room)) && try_change(a, x.name, x.input, &ask, s_room, sizeof(s_room)) &&
            must_ask(a, &x, ask)) {
            /* the password is for the backup: nothing else may stand on a plan that it says yes to */
            if (is_backup(&x) && !alone(a, calls)) s_room[0] = '\0';
            a->pass = is_backup(&x) && s_room[0];
            if (s_room[0] && fd_chat_sbadd(a->plan, sizeof(a->plan), &n, "%s", s_room)) {
                a->shown |= UINT64_C(1) << i;
                a->plan_len[i] = (uint16_t)(n - from);
            } else a->plan[n = from] = '\0'; /* no half of a plan */
        }
        jnode_free(x.parsed);
    }
    s_steps = false;
    jnode_free(root);
    return a->shown != 0;
}

/* A change, for real. Approval covers only what was on screen: a call that was not (too long, or legal
 * only after an earlier call) must return. */
static bool call_change(FdAgent *a, const Call *x, size_t i, bool file, bool approved, Round *r, char *out, size_t cap) {
    const bool shown = i < 64 && ((a->shown >> i) & 1u), yes = approved && shown;
    const char *const plan = yes ? a->plan + r->plan_n : NULL;
    const size_t len = shown ? a->plan_len[i] : 0;
    bool ask = false;
    r->plan_n += len;
    /* What did not pass its trial is never run for real, not even if it would work by now: nobody has seen it. */
    if (!yes && !try_change(a, x->name, x->input, &ask, out, cap)) return false;
    if (!yes && must_ask(a, x, ask)) {
        r->moved = true;
        if (shown && said_before(a, x, "\1no", true)) (void)said_before(a, x, SAID_NO, true);
        snprintf(out, cap, "%s Nothing was applied.", shown ? "The user declined this change."
                 : "This change could not be shown for approval. Send it again on its own, in smaller batches.");
        return false;
    }
    if (is_backup(x)) return run_backup(a, true, out, cap);
    if (file) return run_change(a, x->input, strcmp(x->name, "edit") == 0, true, plan, len, out, cap);
    const bool ok = agent_act(a, x->input, true, plan, len, &ask, out, cap);
    a->wrote = a->wrote || ok;
    return ok;
}

/* One call that is no change: a look-up, a file, helpers. most: what a file may take. */
static bool call_look(FdAgent *a, const Call *x, bool file, char *out, size_t cap, size_t most) {
    const char *const name = x->name ? x->name : "?";
    const JNode *const input = x->input;
    if (strcmp(name, "query") == 0) return run_query(a, input, out, cap);
    if (file && strcmp(name, "read") == 0) {
        double from = 0, lines = 0;
        (void)j_num(input, "offset", &from);
        (void)j_num(input, "limit", &lines);
        return fd_work_read(&a->work, j_str(input, "path"), from > 0 && from < 1e9 ? (long)from : 1,
                            lines > 0 && lines < 1e9 ? (long)lines : 0, out, most);
    }
    if (file) {
        const char *in = j_str(input, "name");
        return fd_work_find(&a->work, in ? in : j_str(input, "pattern"), j_str(input, "text"), j_str(input, "path"), out, most);
    }
    if (strcmp(name, "split") == 0 && !few(a)) {
        const bool ok = a->found.p != NULL;
        snprintf(out, cap, "%s", ok ? a->found.p : a->reader ? "A helper has no helpers: use query."
                 : "tasks must be a list of 2-8 questions, and one split at a time");
        free(a->found.p);
        memset(&a->found, 0, sizeof(a->found));
        return ok;
    }
    snprintf(out, cap, "no tool named %.40s: use query, act, backup%s", name,
             few(a) ? "" : fd_work_any(&a->work) ? ", split, read, find, edit or write" : file_tool(x->name)
             ? " or split. No file is open to you: the user opens one by writing @ and its path in the chat" : " or split");
    return false;
}

static bool call_run(FdAgent *a, Call *x, size_t i, bool act, bool file, bool approved, Round *r, char *out, size_t cap,
                     size_t most) {
    if (!x->input) snprintf(out, cap, "arguments were not valid JSON. Received: %.400s", x->args ? x->args : "nothing");
    else if (!act) return call_look(a, x, file, out, cap, most);
    else if (a->reader) snprintf(out, cap, "A helper only looks things up. Say in your answer what should be changed.");
    else if (said_before(a, x, DONE_IT, false))
        snprintf(out, cap, "This is done already, by the same call before. It was not done twice. Tell the user what is true now.");
    else if (said_before(a, x, SAID_NO, false))
        snprintf(out, cap, "The user declined this twice, and is not asked again. Nothing was applied. Ask them what they want instead.");
    else if (doubt(a, x, out, cap)) {
        (void)said_before(a, x, "\1doubt", true);
        r->insists = r->insists || (a->bad >= 1 && strstr(out, "Add nobody."));
    } else return call_change(a, x, i, file, approved, r, out, cap);
    return false;
}

/* What a result says about the way things go: who is no patient here, which file needs a password, and
 * whether the model goes round in circles. It adds to the result what a small model has to be told. */
static void call_learn(FdAgent *a, Call *x, bool act, bool file, bool ok, bool alone, Round *r, char *out, size_t cap) {
    if (act) *(ok ? &a->saved : &a->tried) = true; /* a file too */
    if (act) a->doubted = strncmp(out, "Not done: does this", 19) == 0;
    if (strstr(out, "does not follow that directly")) (void)said_before(a, x, "\1steps", true);
    note_call(a, x->name, x->input, ok, out);
    const char *const nobody = strstr(out, "no patient named '");
    if (nobody) snprintf(a->nobody, sizeof(a->nobody), "%.*s", (int)strcspn(nobody + 18, "'"), nobody + 18);
    r->none = r->none || (nobody && !strstr(nobody, "there is ") && !somebody_new(r->low));
    if (r->none && !nobody && fd_chat_llm_is_local(&a->cfg.llm) && x->name && strcmp(x->name, "query") == 0 && !jd_get(x->input, "patient"))
        snprintf(out, cap, "left out: %s is no patient, and this is about others. Ask again if the user wants to know that too", a->nobody);
    if (act && few(a)) few_result(out, cap, ok);
    if (act && ok) { /* small models went on after it, and booked twice */
        size_t n = strlen(out);
        (void)said_before(a, x, DONE_IT, true);
        made(a, x->input);
        fd_chat_sbadd(out, cap, &n, "%sSaved.", n && out[n - 1] != '\n' ? "\n" : "");
    }

    a->secret = a->secret || (file && (strstr(out, "password") || (x->input && jd_get(x->input, "password"))));
    const char *const bars = ok ? NULL : strstr(out, " cannot be read: it needs a password");
    const char *const no = ok ? NULL : strstr(out, " cannot be read: the password is wrong");
    const char *const pass = j_str(x->input, "password"); /* or did the model make it up? */
    r->lost = r->lost || no || (!ok && a->locked[0] && (!bars || strncmp(a->locked, out, strlen(a->locked)) == 0));
    r->wrong = r->wrong || (no && pass && pass[0] && strstr(a->work.said, pass));
    if (bars || no) snprintf(a->locked, sizeof(a->locked), "%.*s", (int)((bars ? bars : no) - out), out);

    if (!(act && ok) && said_before(a, x, out, true)) {
        size_t n = ok ? 0 : strlen(out);
        fd_chat_sbadd(out, cap, &n, "%sThis is the same call as before, with the same result. Do it another way, or answer "
                      "the user.", ok ? "" : "\n");
        r->again = r->again || (a->bad > 0 && alone);
    } else r->moved = r->moved || ok;
}

/* Under the last result: the request once more, a small model forgets the half of it on the way. */
static void call_remind(FdAgent *a, bool did, const Round *r, char *out, size_t cap) {
    size_t n = strlen(out);
    FdStr left = { 0 };
    fd_chat_sbadd(out, cap, &n, "\n\nThe user's request was: %.400s\n", a->asked);
    if (r->none) fd_chat_sbadd(out, cap, &n, "There is no patient %s here: tell the user that, and nothing about people whom they did not "
                               "name", a->nobody);
    else if (did && still_to_do(a, r->low, &left))
        fd_chat_sbadd(out, cap, &n, "This is not done yet, if the user asked for it: %s. Do it now. If they did not: answer", left.p);
    else fd_chat_sbadd(out, cap, &n, did ? "Was that all of it? Then call nothing more and tell the user what was done. If they "
                       "asked for something else too, do that now. Answer" : "What of it is not done yet? Do that now. If nothing: answer");
    free(left.p);
    fd_chat_sbadd(out, cap, &n, "%s.", strpbrk(a->asked, "\xd8\xd9") ? " in Arabic (أجب باللغة العربية)" : "");
}

/* The turn ends with a->reply, as if the model had said it. */
static void say_instead(FdAgent *a) {
    str_none(&a->said);
    str_add(&a->said, a->reply);
    a->plain = strlen(a->reply);
    msg_open(a, "assistant");
    str_json(&a->msgs, a->reply);
    str_add(&a->msgs, "}");
    a->bad = MAX_BAD;
}

/* Executes every call of the held answer and appends the results as one turn. */
static void run_calls(FdAgent *a, bool approved) {
    const FdChatLlm *const l = &a->cfg.llm;
    const bool anthropic = l->anthropic, local = fd_chat_llm_is_local(l);
    /* a file may take more where the model has the room */
    const size_t cap = RESULT_CAP, most = !local || (fd_llm_is(l) && l->ctx >= 32768) ? sizeof(s_room) : RESULT_CAP;
    char *const out = s_room;
    const char *comma = "";
    JNode *root;
    const JNode *calls = held_calls(a, &root);
    Round r = { 0 };
    snprintf(r.low, sizeof(r.low), "%s", a->asked);
    lower(r.low);
    if (anthropic) {
        msg_open(a, "user");
        str_add(&a->msgs, "[");
    }
    for (size_t i = 0; calls && i < calls->n_items; i++) {
        Call x;
        int file;
        if (!call_read(anthropic, calls->items[i], &x)) continue;
        out[0] = '\0';
        const bool act = call_acts(a, &x, &file);
        const bool ok = call_run(a, &x, i, act, file != 0, approved, &r, out, cap, most);
        s_steps = false;
        if (ok && !few(a)) turn_call(a, x.name, x.input, out);
        call_learn(a, &x, act, file != 0, ok, calls->n_items == 1, &r, out, cap);
        if (ok && few(a)) turn_call(a, x.name, x.input, out); /* only now it holds no more than that one may see */
        if (local && i + 1 == calls->n_items) call_remind(a, act && ok, &r, out, cap);
        if (anthropic) str_add(&a->msgs, comma);
        str_add(&a->msgs, anthropic ? "{\"type\":\"tool_result\",\"tool_use_id\":" : ",{\"role\":\"tool\",\"tool_call_id\":");
        str_json(&a->msgs, x.id ? x.id : "");
        str_add(&a->msgs, anthropic && !ok ? ",\"is_error\":true,\"content\":" : ",\"content\":");
        str_json(&a->msgs, out);
        str_add(&a->msgs, "}");
        comma = ",";
        jnode_free(x.parsed);
    }
    jnode_free(root);
    if (anthropic) str_add(&a->msgs, "]}");
    a->bad = r.moved ? 0 : a->bad + 1;
    if (r.again && a->bad < MAX_BAD) a->msgs.p[a->msgs.n = a->cut] = '\0';
    if (r.insists) {
        snprintf(a->reply, sizeof(a->reply), T("There is no patient named %s here, and nobody was added."), a->nobody);
        say_instead(a);
    } else if (r.lost && !r.moved) { /* small models "ask" with a call that fails, over and over: asked for them */
        snprintf(a->reply, sizeof(a->reply), r.wrong ? T("That password does not open %s. What is it?")
                                                     : T("%s needs a password. What is it?"), a->locked);
        say_instead(a);
    } else if (a->bad >= MAX_BAD) { /* a stuck model is not worth 24 slow, paid steps */
        size_t n = 0;
        fd_chat_sbadd(a->reply, sizeof(a->reply), &n, "Stopped: the model got %d steps in a row wrong. Last error: %.300s", MAX_BAD, out);
        nothing_saved(a, &n);
        fd_scrub(a->reply);
    }
}

static void finish_calls(FdAgent *a, bool approved) {
    run_calls(a, approved);
    free(a->held);
    a->held = NULL;
    a->plan[0] = '\0';
    a->pass = false;
    split_drop(a);
    a->state = FD_AGENT_NEED_LLM;
    if (a->bad >= MAX_BAD) { /* reply says why */
        a->failed = strncmp(a->reply, "Stopped:", 8) == 0; /* or it is a question */
        a->state = FD_AGENT_IDLE;
    } else if (a->steps >= (a->reader ? HELPER_STEPS : MAX_STEPS))
        fd_agent_fail(a, a->reader ? "This question needs too many steps: ask a narrower one."
                      : "Stopped after 24 steps without finishing. Say "
                        "\"continue\" to go on, or narrow the task.");
    /* what it just read is needed now; what came before can be summed up */
    const size_t room = history_room(a) * (fd_chat_llm_is_local(&a->cfg.llm) ? 1 : 3);
    if (a->state == FD_AGENT_NEED_LLM && a->msgs.n > room && a->cut > room / 3) (void)(shrinks(a) ? shrink(a, room / 2, RESULT_CAP) : fold_begin(a));
}
