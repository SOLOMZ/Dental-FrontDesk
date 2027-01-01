/* Keys: what each one does on each tab, and the help (?).
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ------------------------------- input -------------------------------- */
static void tui_set_view(TuiApp *app, TuiView v) {
    if (v == VIEW_PERIO) pc_open(app);
    if (v == VIEW_CHAT) { llm_preload(); chat_open(); } /* somebody is about to ask */
    /* the calendar opens on the month; its key once more shows the day */
    g_data.cal_rooms = v == VIEW_CALENDAR && app->active_view == v && !g_data.cal_rooms;
    app->active_view = v;
    app->scroll_offset = 0;
    app->renderer.full_redraw = true; /* clean slate: no soup across tabs */
    app->dirty = true;
    /* a filter belongs to the list it was typed for */
    const bool had = g_data.filter_on;
    g_data.filter_on = false;
    if (v == VIEW_STOCK || v == VIEW_CALENDAR || had) tui_refresh(app);
}

/* Enter on an alert: go to the visit, the referral or the stock it is about. */
static void action_open_alert(TuiApp *app) {
    if (app->scroll_offset >= g_data.exc_count) return;
    const FdExceptionItem e = g_data.excs[app->scroll_offset];
    if (e.kind == EXC_COPY) {
        act_op(app, "!settings", 0);
        form_at("copy_to");
    } else if (e.kind == EXC_STOCK) {
        g_data.stock_sel[0] = '\0'; /* the most urgent is on top */
        tui_set_view(app, VIEW_STOCK);
    } else if (e.kind == EXC_AUTO) {
        if (g_agent.state == FD_AGENT_CONFIRM) tui_set_view(app, VIEW_CHAT);
        else auto_menu(app);
    } else if (e.kind == EXC_REFERRAL_STALLED) {
        tui_set_view(app, VIEW_REFERRALS);
        for (size_t i = 0; i < g_data.ref_count; i++)
            if (g_data.refs[i].referral_id == e.entity_id) app->scroll_offset = i;
    } else {
        go_visit(app, e.entity_id);
    }
}

static const char *const HELP[] = { N_(
    "EVERYWHERE\n"
    "  F1 to F11, 1 to 0 and O, or Tab: the eleven tabs\n"
    "  A           everything you can do here\n"
    "  B           book a visit            N   new patient (Stock tab: new item)\n"
    "  F, Ctrl+K   find a patient          I   page of the patient chosen here;\n"
    "              there F shows the patient's X-rays, images and documents\n"
    "  L           lists: patients, visits, tasks, recalls, claims, balances ...\n"
    "  W  calendar   S  stock   C  agent   D  X-ray   P  perio chart   G  companion\n"
    "  O  settings: rooms, sign-ins, colours, services, copies, safety\n"
    "  Ctrl+R      speak instead of typing, here or in any text line\n"
    "  Ctrl+X      disconnect: nothing leaves this computer, until the next Ctrl+X\n"
    "  /           search the list on screen, Esc shows everything again\n"
    "  F12         English or Arabic       Ctrl+L  lock      Q   quit\n"
    "\n"), N_(
    "CALENDAR\n"
    "  Arrows      choose a day            PgUp, PgDn    month before, after\n"
    "  Enter       that day, room by room; Esc goes back to the month\n"
    "  B           book a visit on it      Home          today\n"
    "\n"), N_(
    "BOARD, AND A DAY BY ROOM\n"
    "  Up, Down    choose a visit          Left, Right   day before, day after\n"
    "  Home        today                   Enter   the visit's next step\n"
    "  X           status: no-show, cancel, one step back\n"
    "  R           move the visit          E, T    change it, its procedure\n"
    "  V           insurance check         M       text message to the patient\n"
    "\n"), N_(
    "STOCK\n"
    "  +           a delivery came in      -       used or thrown away\n"
    "  Enter       count or change it      N       new item\n"
    "  K           what one visit with a procedure code uses up; it comes off the\n"
    "              shelf by itself when the visit is completed\n"
    "  R           rename                  X       delete\n"
    "\n"), N_(
    "OTHER TABS\n"
    "  Alerts      Enter opens what the alert is about\n"
    "  Referrals   Enter records what happened next\n"
    "  Outbox      Enter sends it, or ticks off what you have done yourself\n"
    "  Perio       numbers chart pocket depths, / picks the patient\n"
    "  Agent       just write, Enter sends it; /1 to /6 are ready-made tasks. Esc stops\n"
    "              an answer, or leaves the line: then I to write, O settings, T thoughts.\n"
    "              Y accepts or N denies the changes it shows. @ and a path in a message\n"
    "              lets it read and change that file or folder, F opens one for good.\n"
    "              A, then Automated tasks: it works at a time that you set\n"
    "  Companion   E chooses her name, clothes and colours\n"
    "  Settings    Up, Down choose, Left, Right change a colour, Enter opens the rest\n"
    "\n"), N_(
    "IN A FORM\n"
    "  Up, Down, Tab   move between lines  Left, Right   change a date, time,\n"
    "                                      number or choice\n"
    "  Enter       next line, saves on the last one; Ctrl+S saves at once\n"
    "  Ctrl+U      empty the line          Esc     leave without saving\n") };

static void help_open(TuiApp *app) {
    static char all[12000];
    size_t n = 0;
    for (size_t i = 0; i < sizeof(HELP) / sizeof(HELP[0]); i++)
        fd_chat_sbadd(all, sizeof(all), &n, "%s", T(HELP[i]));
    text_open(app, T("Keys"), all);
}

/* Typing in the chat box or the image path. True when the key was used. */
static bool line_key(TuiApp *app, char *s, size_t cap, bool *on, void (*go)(TuiApp *), int k) {
    if (!*on) return false;
    if (k == K_ESC) *on = false;
    else if (k == '\r' || k == '\n') { *on = false; go(app); } /* the chat opens it again */
    else return text_key(s, cap, k);
    return true;
}

static bool diag_key(TuiApp *app, int k) {
    if (line_key(app, g_data.img_path, sizeof(g_data.img_path), &g_data.img_edit,
                 action_run_diagnosis, k)) return true;
    switch (k < 256 ? tolower(k) : k) {
        case 'i': g_data.img_edit = true; return true;
        case '\r': case '\n': case 'r': action_run_diagnosis(app); return true;
        case 's': action_schedule_draft(app); return true;
        default: return false;
    }
}

static bool chat_key(TuiApp *app, int k) {
    if (k == K_ESC && g_chat_busy) {
        atomic_store(&g_chat_stop, true);
        toast(app, "Stopping");
        return true;
    }
    char hint[240];
    if (g_data.chat_edit && k == 9 && fd_work_complete(g_data.chat_input, sizeof(g_data.chat_input),
                                                       hint, sizeof(hint))) {
        if (hint[0]) toast(app, hint);
        return true;
    }
    if (line_key(app, g_data.chat_input, sizeof(g_data.chat_input), &g_data.chat_edit,
                 chat_send, k)) return true;
    const int c = k < 256 ? tolower(k) : k;
    /* a key that was on its way when the plan came up was meant for something else */
    if (g_agent.state == FD_AGENT_CONFIRM && (c == 'y' || c == 'a') &&
        fd_now_ms() - g_plan_ms < 800) return true;
    if (g_agent.state == FD_AGENT_CONFIRM && (c == 'y' || c == 'n')) {
        chat_decide(app, c == 'y');
        return true;
    }
    if (g_agent.state == FD_AGENT_CONFIRM && c == 'a' && !g_agent.pass && g_agent.cfg.autopilot == FD_AUTO_OFF) {
        g_agent.cfg.autopilot = FD_AUTO_ROUTINE; /* until the program ends */
        toast(app, "Asks only for money, deletes and sign-offs from now on");
        chat_decide(app, true);
        return true;
    }
    if (c == 't') { g_thoughts = !g_thoughts; return true; }
    if (c == '/') { /* a ready-made task is written out: no single key starts one */
        if (!g_data.chat_input[0]) strcpy(g_data.chat_input, "/");
        g_data.chat_edit = true;
        return true;
    }
    if (c == 'o') { chat_config_open(app); return true; }
    if (c == 'f') { folders_menu(app); return true; }
    if (c == 'i' || c == '\r' || c == '\n') { g_data.chat_edit = true; return true; }
    return false;
}

static bool companion_key(TuiApp *app, int k) {
    if (k == 'e' || k == 'E' || (g_custom && k == K_ESC)) { g_custom = !g_custom; return true; }
    if (g_custom && row_key(app, 1, k)) return true;
    if (k == 'i' || k == 'I') {
        tui_set_view(app, VIEW_CHAT);
        g_data.chat_edit = true;
        return true;
    }
    if (!g_ascii) return false;
    if (k == K_UP) fd_ascii_rotate(g_ascii, 0.0f, 0.06f);
    else if (k == K_DOWN) fd_ascii_rotate(g_ascii, 0.0f, -0.06f);
    else if (k == K_RIGHT) fd_ascii_rotate(g_ascii, 0.09f, 0.0f);
    else if (k == K_LEFT) fd_ascii_rotate(g_ascii, -0.09f, 0.0f);
    else if (k > 0 && k < 256 && strchr("zxprZXPR -+=", k)) fd_ascii_key(g_ascii, k);
    else return false;
    return true;
}

static bool perio_key(TuiApp *app, int k) {
    switch (k) {
        case K_UP:    pc_move(app, 0, -1); return true;
        case K_DOWN:  pc_move(app, 0, 1); return true;
        case K_RIGHT: pc_move(app, 1, 0); return true;
        case K_LEFT:  pc_move(app, -1, 0); return true;
        case K_PGUP:  pc_patient(app, -1); return true;
        case K_PGDN:  pc_patient(app, 1); return true;
        case '/':     table_open(app, L_PATIENTS, 0); return true;
        default:      return pc_key(app, k);
    }
}

static bool stock_key(TuiApp *app, int k) {
    switch (k < 256 ? tolower(k) : k) {
        case '+': case '=': act_op(app, "receive_stock", 'i'); return true;
        case '-': case '_': act_op(app, "use_stock", 'i'); return true;
        case '\r': case '\n': act_op(app, "set_stock", 'I'); return true;
        case 'n': act_op(app, "set_stock", 0); return true;
        case 'k': act_op(app, "set_kit", 'i'); return true;
        case 'r': act_op(app, "rename_stock", 'I'); return true;
        case 'x': act_op(app, "delete_stock", 'I'); return true;
        default: return false;
    }
}

static void go_day(TuiApp *app, int off) {
    g_data.day_off = off < -36500 ? -36500 : off > 36500 ? 36500 : off;
    app->selected_appt_id = -1;
    tui_refresh(app);
}

/* The month: arrows walk over the days. */
static bool cal_key(TuiApp *app, int k) {
    int step = 0;
    switch (k) {
        case K_LEFT:  step = -1; break;
        case K_RIGHT: step = 1; break;
        case K_UP:    step = -7; break;
        case K_DOWN:  step = 7; break;
        case K_HOME:  step = -g_data.day_off; break;
        case K_PGUP: case K_PGDN: { /* the same date, or the month's last */
            char b[8];
            const fd_utc_t noon = g_data.day0 + 43200;
            const int dom = atoi(fd_local_fmt(noon, "%d", b, sizeof(b)));
            const fd_utc_t in = noon + (k == K_PGUP ? -dom : 32 - dom) * (fd_utc_t)86400;
            const int d = atoi(fd_local_fmt(in, "%d", b, sizeof(b))); /* a day of that month */
            const fd_utc_t next = in + (32 - d) * (fd_utc_t)86400;
            const int len = 32 - atoi(fd_local_fmt(next, "%d", b, sizeof(b)));
            step = (int)((in - noon) / 86400) - d + (dom < len ? dom : len);
            break;
        }
        case '\r': case '\n':
            g_data.cal_rooms = true;
            app->renderer.full_redraw = true;
            tui_refresh(app);
            return true;
        default: return false;
    }
    go_day(app, g_data.day_off + step);
    return true;
}

/* Keys about the chosen visit. */
static bool visit_key(TuiApp *app, int k) {
    const int c = k < 256 ? tolower(k) : k;
    if (k == K_LEFT || k == K_RIGHT || k == K_HOME) {
        go_day(app, k == K_HOME ? 0 : g_data.day_off + (k == K_LEFT ? -1 : 1));
        return true;
    }
    if (k == K_ESC && app->active_view == VIEW_CALENDAR) {
        g_data.cal_rooms = false;
        app->renderer.full_redraw = true;
        tui_refresh(app);
        return true;
    }
    if (!c || c > 255 || !strchr("\r\nertxvm", c)) return false;
    const Appointment *a = visit_sel(app);
    if (!a) toast(app, "No visit is chosen. B books one");
    else if (c == '\r' || c == '\n') action_advance(app);
    else if (c == 'x') status_menu(app, a);
    else if (c == 'v') ins_menu(app, a);
    else if (c == 'm') message_form(app, a);
    else visit_form(app, a, c == 't' ? "procedure" : "date");
    return true;
}

/* Keys when no dialog is open. */
static void view_key(TuiApp *app, int k) {
    const TuiView v = app->active_view;
    if (k >= K_F1 && k < K_F1 + VIEW_COUNT) { tui_set_view(app, (TuiView)(k - K_F1)); return; }
    if (k == 3) { app->running = false; return; } /* Ctrl+C: raw mode sends it as a byte */
    if (k == 11) { table_open(app, L_PATIENTS, 0); return; } /* Ctrl+K */
    if (k == 12) { lock_screen(app); return; }               /* Ctrl+L */
    if ((v == VIEW_CHAT && chat_key(app, k)) || (v == VIEW_DIAGNOSIS && diag_key(app, k)) ||
        (v == VIEW_PERIO && perio_key(app, k)) || (v == VIEW_STOCK && stock_key(app, k)) ||
        (v == VIEW_ASCII_COMPANION && companion_key(app, k)) || (v == VIEW_SETTINGS && row_key(app, 0, k)) ||
        (v == VIEW_CALENDAR && !g_data.cal_rooms && cal_key(app, k)) ||
        (on_visits(app) && visit_key(app, k))) return;
    const fd_id_t who = patient_here(app);
    switch (k < 256 ? tolower(k) : k) {
        case K_UP:   select_move(app, -1); return;
        case K_DOWN: select_move(app, 1); return;
        case K_PGUP: select_move(app, -10); return;
        case K_PGDN: select_move(app, 10); return;
        case K_HOME: select_move(app, -1000000); return;
        case K_END:  select_move(app, 1000000); return;
        case K_ESC:
            if (g_data.filter_on) { g_data.filter_on = false; tui_refresh(app); }
            return;
        case '\r': case '\n':
            if (v == VIEW_MORNING_EXCEPTIONS) action_open_alert(app);
            else if (v == VIEW_REFERRALS && app->scroll_offset < g_data.ref_count)
                ref_menu(app, g_data.refs[app->scroll_offset].referral_id);
            else if (v == VIEW_OUTBOX_WORKERS) outbox_menu(app);
            return;
        case '/': /* seeded with the active filter */
            if (v != VIEW_TODAY_BOARD && v != VIEW_STOCK) {
                table_open(app, L_PATIENTS, 0);
                return;
            }
            if (!g_data.filter_on) g_data.filter_buf[0] = '\0';
            dialog_open(app, MODAL_OMNI_SEARCH);
            return;
        case 9:      tui_set_view(app, (TuiView)((v + 1) % VIEW_COUNT)); return;
        case K_BTAB: tui_set_view(app, (TuiView)((v + VIEW_COUNT - 1) % VIEW_COUNT)); return;
        case '1': case '2': case '3': case '4': case '5': case '6': case '7': case '8':
        case '9': tui_set_view(app, (TuiView)(k - '1')); return;
        case '0': tui_set_view(app, VIEW_STOCK); return;
        case 'w': tui_set_view(app, VIEW_CALENDAR); return;
        case 'a': acts_menu(app); return;
        case 'b': act_op(app, ">book", 0); return;
        case 'c': tui_set_view(app, VIEW_CHAT); return;
        case 'd': tui_set_view(app, VIEW_DIAGNOSIS); return;
        case 'f': table_open(app, L_PATIENTS, 0); return;
        case 'g': tui_set_view(app, VIEW_ASCII_COMPANION); return;
        case 'i':
            if (who) card_open(app, who);
            else table_open(app, L_PATIENTS, 0);
            return;
        case 'l': lists_menu(app); return;
        case 'n': act_op(app, "add_patient", 0); return;
        case 'o': tui_set_view(app, VIEW_SETTINGS); return;
        case 'p': tui_set_view(app, VIEW_PERIO); return;
        case 'q': app->running = false; return;
        case 's': tui_set_view(app, VIEW_STOCK); return;
        case '?': help_open(app); return;
        case 'e': case 'm': case 'r': case 't': case 'v': case 'x':
            toast(app, "Choose a visit on the board first");
            return;
        default: return;
    }
}

static void search_key(TuiApp *app, int k) {
    if (k == K_ESC) g_data.filter_buf[0] = '\0'; /* Esc shows everything again */
    else if (k != '\r' && k != '\n' && !text_key(g_data.filter_buf, sizeof(g_data.filter_buf), k)) return;
    g_data.filter_on = g_data.filter_buf[0] != '\0';
    if (k == K_ESC || k == '\r' || k == '\n') app->active_modal = MODAL_NONE;
    if (app->active_view == VIEW_STOCK) (void)stock_load();
    if (app->scroll_offset >= view_row_count(app)) app->scroll_offset = 0;
}

static void tui_key(TuiApp *app, int k);

/* Does typing go into a line that takes speech? *search = it looks for something. */
static bool voice_line(const TuiApp *app, bool *search) {
    const TuiForm *m = &g_form;
    *search = app->active_modal != MODAL_NONE;
    switch (app->active_modal) {
        case MODAL_FORM:
            if (m->n == 0) return false;
            *search = m->f[m->cur].type == 'p';
            return *search || m->f[m->cur].type == 't';
        case MODAL_OMNI_SEARCH: return true;
        case MODAL_TABLE:       return g_tab.list >= 0;
        default:                return app->active_modal == MODAL_NONE; /* to the agent */
    }
}

/* What was said, as if it had been typed. */
static void voice_put(TuiApp *app, const char *text) {
    bool search;
    size_t n = strlen(text);
    if (n == 0) { toast(app, "No words were understood"); return; }
    const bool line = voice_line(app, &search);
    if (search && n > 1 && strchr(".?!", text[n - 1])) n--; /* a name is no sentence */
    if (line && app->active_modal != MODAL_NONE) {
        for (size_t i = 0; i < n; i++) tui_key(app, (unsigned char)text[i]); /* fd_voice sends no keys */
        return;
    }
    char *in = g_data.chat_input;
    const size_t l = strlen(in), cap = sizeof(g_data.chat_input);
    if (l + n + 2 > cap) { toast(app, "The line is full: send it first"); n = l + 2 < cap ? cap - l - 2 : 0; }
    while (n && ((unsigned char)text[n] & 0xC0) == 0x80) n--;
    snprintf(in + l, cap - l, "%s%.*s", l && in[l - 1] != ' ' ? " " : "", (int)n, text);
    if (!line) { toast(app, "Your words are in the agent's line: press C"); return; }
    if (app->active_view != VIEW_CHAT) tui_set_view(app, VIEW_CHAT);
    g_data.chat_edit = true;
}

static void voice_line_in(TuiApp *app, char *l) {
    char *v = strchr(l, ' ');
    if (v) *v++ = '\0';
    else v = l + strlen(l);
    const bool end = strcmp(l, "text") == 0 || strcmp(l, "err") == 0;
    if (strcmp(l, "using") == 0) snprintf(g_voice_using, sizeof(g_voice_using), "%s", v);
    if (strcmp(l, "room") == 0) { /* measured beside the agent's model it would say too little */
        const FdLlmState s = fd_llm_state(NULL, 0);
        if (s == FD_LLM_OFF || s == FD_LLM_FAILED || atol(v) >= 999999) {
            g_voice.room = atol(v);
            g_voice.card = strchr(v, ' ') && strchr(v, ' ')[1] == '1';
        } else if (g_voice.room >= 999999) {
            g_voice.room = 0; /* it was a service until now */
        }
    }
    if (g_voice.skip) { g_voice.skip -= end; return; }
    if (g_voice.state == V_OFF) return;
    app->dirty = true;
    if (strcmp(l, "rec") == 0 && g_voice.state == V_START) {
        g_voice.state = V_REC;
        g_voice.t0 = fd_now_ms();
    } else if (strcmp(l, "level") == 0) {
        g_voice.level = v[0] >= '0' && v[0] <= '9' ? v[0] - '0' : 0;
    } else if (strcmp(l, "part") == 0) {
        snprintf(g_voice.part, sizeof(g_voice.part), "%s", v);
    } else if (end) {
        g_voice.state = V_OFF;
        if (l[0] == 't') voice_put(app, v);
        else if (v[0]) {
            char b[256];
            text_copy(b, sizeof(b), v);
            toast(app, b);
        }
        if (g_voice.room >= 999999) g_warmed = false; /* its speech took the memory there */
        if (app->active_view == VIEW_CHAT) llm_preload();
    }
}

static void voice_pump(TuiApp *app) {
    if (g_voice.from < 0) return;
    if (g_voice.state) app->last_input_ms = fd_now_ms(); /* somebody is there */
    for (;;) {
        const size_t n = g_voice.n < sizeof(g_voice.line) ? g_voice.n : 0; /* no line is that long */
        const ssize_t r = read(g_voice.from, g_voice.line + n, sizeof(g_voice.line) - n);
        if (r < 0 && errno == EINTR) continue;
        if (r < 0) return; /* nothing yet */
        if (r == 0) {
            if (g_voice.state)
                toast(app, g_voice.state == V_START && !g_voice_using[0]
                      ? "Speech needs the program fd_voice beside this one"
                      : "The speech program stopped. Try again, or choose another in the settings");
            voice_gone(true);
            if (app->active_view == VIEW_CHAT) llm_preload(); /* its memory is free */
            return;
        }
        g_voice.n = n + (size_t)r;
        for (char *nl; (nl = memchr(g_voice.line, '\n', g_voice.n)) != NULL;) {
            const size_t used = (size_t)(nl - g_voice.line) + 1;
            *nl = '\0';
            voice_line_in(app, g_voice.line);
            memmove(g_voice.line, g_voice.line + used, g_voice.n -= used);
        }
    }
}

/* Ctrl+R begins and ends a dictation; Esc drops it. */
static bool voice_key(TuiApp *app, int k) {
    bool search;
    if (g_voice.state && k == K_ESC) { voice_cancel(); return true; }
    if (g_voice.state == V_REC && (k == 18 || k == '\r' || k == '\n')) {
        voice_say("stop", "");
        g_voice.state = V_FINISH;
        return true;
    }
    if (k != 18) return false;
    if (g_voice.state) return true;
    if (!voice_line(app, &search)) toast(app, "This line has to be typed");
    else voice_start(app);
    return true;
}

/* Do letters go into a line now, or are they shortcuts? */
static bool typing(const TuiApp *app) {
    switch (app->active_modal) {
        case MODAL_NONE:  return (app->active_view == VIEW_CHAT && g_data.chat_edit) ||
                                 (app->active_view == VIEW_DIAGNOSIS && g_data.img_edit);
        case MODAL_TABLE: return g_tab.list >= 0;
        case MODAL_FORM: case MODAL_MENU: case MODAL_OMNI_SEARCH: case MODAL_LLM_CONFIG:
        case MODAL_LOCK_SCREEN: case MODAL_LLM_OPTS:
        default:          return true;
    }
}

/* A letter that is not ASCII, whole. Arabic digits are numbers everywhere; on
 * an Arabic keyboard a shortcut is the key at the same place. */
static void tui_letter(TuiApp *app, const char *s) {
    const char *p = s;
    const uint32_t c = fd_utf8(&p);
    const int k = fd_key_latin(c);
    if ((k >= '0' && k <= '9') || (k && !typing(app))) { tui_key(app, k); return; }
    if (c == 0xFEFB) s = "\xD9\x84\xD8\xA7"; /* lam-alef from one key: two letters */
    for (; *s; s++) tui_key(app, (unsigned char)*s);
}

static void tui_key(TuiApp *app, int k) {
    app->dirty = true;
    if (k == 3) { app->running = false; return; }
    if (k == K_F1 + 11) { lang_set(app, !fd_arabic, false); return; }
    if (k == 24) { net_switch(app); return; }
    if (k == 12) { lock_screen(app); return; }
    if (app->active_modal != MODAL_LOCK_SCREEN && voice_key(app, k)) return;
    switch (app->active_modal) {
        case MODAL_NONE:        view_key(app, k); return;
        case MODAL_OMNI_SEARCH: search_key(app, k); return;
        case MODAL_FORM:        form_key(app, k); return;
        case MODAL_MENU:        menu_key(app, k); return;
        case MODAL_TABLE:       table_key(app, k); return;
        case MODAL_LLM_CONFIG:  cf_key(app, k); return;
        case MODAL_LLM_OPTS:    opt_key(app, k); return;
        case MODAL_LOCK_SCREEN: sign_key(app, k); return;
    }
}

/* ESC [ parameters final */
static void csi_key(TuiApp *app, unsigned char fin) {
    static const struct { char fin; int k; } F[] = { { 'A', K_UP }, { 'B', K_DOWN },
        { 'C', K_RIGHT }, { 'D', K_LEFT }, { 'H', K_HOME }, { 'F', K_END },
        { 'P', K_F1 }, { 'Q', K_F1 + 1 }, { 'R', K_F1 + 2 }, { 'S', K_F1 + 3 },
        { 'Z', K_BTAB } };
    static const struct { int p, k; } T[] = { { 1, K_HOME }, { 7, K_HOME }, { 4, K_END },
        { 8, K_END }, { 5, K_PGUP }, { 6, K_PGDN }, { 11, K_F1 }, { 12, K_F1 + 1 },
        { 13, K_F1 + 2 }, { 14, K_F1 + 3 }, { 15, K_F1 + 4 }, { 17, K_F1 + 5 },
        { 18, K_F1 + 6 }, { 19, K_F1 + 7 }, { 20, K_F1 + 8 }, { 21, K_F1 + 9 },
        { 23, K_F1 + 10 }, { 24, K_F1 + 11 } };
    if (fin == 'I') { /* the window has the focus again: repaint, never stale */
        app->renderer.full_redraw = true;
        tui_refresh(app);
        return;
    }
    /* an Arabic screen runs the other way; the tooth chart and the companion do not */
    if (fd_arabic && (fin == 'C' || fin == 'D') &&
        (app->active_modal != MODAL_NONE || (app->active_view != VIEW_PERIO &&
                                             app->active_view != VIEW_ASCII_COMPANION)))
        fin = fin == 'C' ? 'D' : 'C';
    const int p = atoi(g_csi);
    for (size_t i = 0; fin == '~' && i < sizeof(T) / sizeof(T[0]); i++)
        if (T[i].p == p) { tui_key(app, T[i].k); return; }
    for (size_t i = 0; i < sizeof(F) / sizeof(F[0]); i++)
        if (F[i].fin == (char)fin) { tui_key(app, F[i].k); return; }
}

/* One byte through the escape-sequence state machine. Sequences split across
 * reads survive, and no byte of an unknown one is ever taken for a key. */
static void tui_key_byte(TuiApp *app, unsigned char c) {
    const KeySeqState was = g_ks;
    g_ks = KS_NORMAL;
    switch (was) {
        case KS_NORMAL: {
            static char ch[5]; /* a letter of several bytes, as it comes in */
            static size_t n;
            if (c >= 0xC0) n = 0;
            if (c < 0x80 || (c < 0xC0 && !n) || n > 3) {
                n = 0;
                if (c == 27) g_ks = KS_ESC;
                else if (c < 0x80) tui_key(app, c);
                return;
            }
            ch[n++] = (char)c;
            if (n < (size_t)((unsigned char)ch[0] >= 0xF0 ? 4 : (unsigned char)ch[0] >= 0xE0 ? 3 : 2))
                return;
            ch[n] = '\0';
            n = 0;
            tui_letter(app, ch);
            return;
        }
        case KS_ESC:
            g_csi_n = 0;
            if (c == '[') g_ks = KS_CSI;
            else if (c == 'O') g_ks = KS_SS3;
            else { /* it was the Esc key, and c is a key of its own */
                tui_key(app, K_ESC);
                if (app->running) tui_key_byte(app, c);
            }
            return;
        case KS_SS3:   /* F1-F4, and the arrows of some terminals */
            g_csi[0] = '\0';
            csi_key(app, c);
            return;
        case KS_LINUX: /* ESC [ [ A-E: F1-F5 of the Linux and Cygwin consoles */
            if (c >= 'A' && c <= 'E') tui_key(app, K_F1 + c - 'A');
            return;
        case KS_CSI:
            if (c == '[' && g_csi_n == 0) { g_ks = KS_LINUX; return; }
            if (c == 27) g_ks = KS_ESC; /* the next one begins: its letters are no keys */
            if (c < 0x20) return; /* abort junk */
            if (c >= 0x40 && c <= 0x7E) {
                g_csi[g_csi_n] = '\0';
                csi_key(app, c);
                return;
            }
            if (g_csi_n < sizeof(g_csi) - 1) g_csi[g_csi_n++] = (char)c;
            g_ks = KS_CSI;
            return;
    }
}

/* Everything one read brought. The tests and --bench inject the exact bytes
 * the live loop would deliver. */
static void tui_feed_bytes(TuiApp *app, const char *buf, ssize_t n) {
    if (n <= 0) return;
    if (app->active_modal == MODAL_LOCK_SCREEN && app->staff == 0) {
        g_ks = KS_NORMAL;
        unlock(app); /* and the key that woke it up does nothing else */
        if (memchr(buf, 24, (size_t)n)) net_switch(app); /* but this one always works */
        return;
    }
    for (ssize_t i = 0; i < n && app->running; i++) {
        /* Windows sends lam and alef for the key B */
        if (n - i >= 4 && memcmp(buf + i, "\xD9\x84\xD8\xA7", 4) == 0 && !typing(app)) {
            tui_key(app, 'b');
            i += 3;
        } else tui_key_byte(app, (unsigned char)buf[i]);
    }
    if (g_ks == KS_ESC && app->running) { /* nothing followed: the Esc key */
        g_ks = KS_NORMAL;
        tui_key(app, K_ESC);
    }
}

/* Read from fd (stdin, or the reader thread's self-pipe) and dispatch.
 * Returns bytes consumed, 0 on no-data/EOF, -1 on error. */
static ssize_t tui_consume_input(TuiApp *app, int fd) {
    char buf[256];
    ssize_t n = read(fd, buf, sizeof(buf));
    if (n <= 0) return n;
    /* An arrow key may come in pieces; the Esc key comes alone. */
    struct pollfd p = { fd, POLLIN, 0 };
    if (buf[n - 1] == 27 && n < (ssize_t)sizeof(buf) && poll(&p, 1, 30) > 0 && (p.revents & POLLIN)) {
        const ssize_t more = read(fd, buf + n, sizeof(buf) - (size_t)n);
        if (more > 0) n += more;
    }
    int64_t now_ms = fd_now_ms();
    if (now_ms - app->last_input_ms > 5000) {
        /* Long idle gap (e.g. window was unfocused, or refocus after the
         * terminal stopped sending focus events): the painted screen may
         * be stale - force a full repaint on this key. */
        app->renderer.full_redraw = true;
    }
    app->last_input_ms = now_ms;
    tui_feed_bytes(app, buf, n);
    return n;
}

/* Apply a terminal-size change. The new renderer is allocated BEFORE the
 * old one is freed, so a failed allocation cannot leave NULL buffers
 * behind, and the escape-sequence parser is reset: a resize can interrupt
 * a sequence mid-stream, and stale parser state would swallow later keys. */
static void tui_apply_size(TuiApp *app) {
    int rows = 0, cols = 0;
    if (!term_size(&rows, &cols)) return;
    if (rows == app->renderer.rows && cols == app->renderer.cols) return;
    TuiRenderer next;
    memset(&next, 0, sizeof(next));
    if (!renderer_alloc(&next, rows, cols)) {
        renderer_free(&next); /* keep the old renderer */
        return;
    }
    renderer_free(&app->renderer);
    app->renderer = next;
    g_ks = KS_NORMAL;
    g_csi_n = 0;
    app->dirty = true;
}

static void tui_handle_signal_pipe(TuiApp *app) {
    char b;
    bool shutdown = false;
    /* Drain (pipe is O_NONBLOCK: read ends with EAGAIN, never blocks). */
    while (read(app->sig_pipe_rd, &b, 1) > 0) {
        if (b == (char)SIGTERM || b == (char)SIGINT) shutdown = true;
    }
    if (shutdown) {
        app->running = false;
        return;
    }
    tui_apply_size(app);
}
