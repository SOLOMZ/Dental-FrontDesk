/* The Settings tab (F11) and what the companion wears.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ---- the Settings tab (F11), and what the companion wears (E on F8) ---- */
/* h heading, a an entry of ACT, f one field of its form, p presets, c one colour, y yes or no,
 * n her name, b her tab, x everything deleted. i: palette * 16 + colour, or which yes or no. */
typedef struct { char kind; const char *label, *op; int i; } Row;
static const Row SET_ROW[] = {
    { 'h', N_("The clinic"), "", 0 },
    { 'f', "rooms", "!settings", 0 }, { 'f', "lock_min", "!settings", 0 },
    { 'f', "copy_to", "!settings", 0 }, { 'f', "code_all", "!settings", 0 },
    { 'h', N_("Who may sign in"), "", 0 },
    { 'a', NULL, "!staff", 0 }, { 'a', NULL, "!unstaff", 0 }, { 'a', NULL, ">phone", 0 },
    { 'h', N_("Colours and language"), "", 0 },
    { 'p', N_("Colours of the screen"), "", 0 },
    { 'c', N_("Background"), "", C_BG }, { 'c', N_("Raised areas"), "", C_RAISED }, { 'c', N_("Chosen line"), "", C_SEL },
    { 'c', N_("Text"), "", C_TEXT }, { 'c', N_("Quiet text"), "", C_DIM }, { 'c', N_("Accent"), "", C_ACCENT },
    { 'c', N_("Warning"), "", C_WARN }, { 'c', N_("Danger"), "", C_DANGER }, { 'c', N_("Good news"), "", C_OK },
    { 'c', N_("Frames"), "", C_LINE },
    { 'a', NULL, ">lang", 0 }, { 'b', N_("Companion: how she looks"), "", 0 },
    { 'h', N_("The agent"), "", 0 },
    { 'a', NULL, ">agent", 0 }, { 'a', NULL, ">folders", 0 }, { 'a', NULL, ">auto", 0 },
    { 'h', N_("Services outside"), "", 0 },
    { 'a', NULL, "!sms", 0 }, { 'a', NULL, "!ins", 0 }, { 'a', NULL, ">net", 0 },
    { 'h', N_("Safety and copies"), "", 0 },
    { 'a', NULL, ">vault", 0 }, { 'a', NULL, ">backup", 0 }, { 'a', NULL, "!pack", 0 }, { 'a', NULL, "!unpack", 0 },
    { 'a', NULL, ">audit", 0 },
    { 'h', N_("Danger"), "", 0 },
    { 'x', N_("NUKE DATABASE: delete all records of the clinic"), "", 0 },
};
static const Row BUDDY_ROW[] = {
    { 'n', N_("Name"), "", 0 }, { 'p', N_("Clothes"), "", 16 },
    { 'c', N_("Hair"), "", 16 + B_HAIR }, { 'c', N_("Top"), "", 16 + B_TOP }, { 'c', N_("Trousers"), "", 16 + B_TROUSERS },
    { 'c', N_("Skin"), "", 16 + B_SKIN }, { 'c', N_("Belt, sandals"), "", 16 + B_BAND },
    { 'y', N_("Beside the agent"), "buddy_chat", 0 }, { 'y', N_("She moves"), "buddy_moves", 1 },
};
static const struct { const Row *r; int n; } PAGE[2] = {
    { SET_ROW, sizeof(SET_ROW) / sizeof(SET_ROW[0]) }, { BUDDY_ROW, sizeof(BUDDY_ROW) / sizeof(BUDDY_ROW[0]) } };
static bool *const FLAG[2] = { &g_buddy_chat, &g_buddy_moves };
static int g_row[2] = { 1, 0 };

static const char *row_label(const Row *o) {
    for (int i = 0; o->kind == 'a' && i < ACT_COUNT; i++) if (strcmp(ACT[i].op, o->op) == 0) return ACT[i].label;
    for (size_t i = 0; o->kind == 'f' && i < sizeof(FIELD) / sizeof(FIELD[0]); i++)
        if (strcmp(FIELD[i].key, o->label) == 0) return FIELD[i].label;
    return o->label;
}

static const char *row_value(const Row *o, char *v, size_t cap) {
    FdStore *s = g_data.store;
    v[0] = '\0';
    if (o->kind == 'c') snprintf(v, cap, "%06X", (unsigned)g_pal[o->i / 16].now[o->i % 16]);
    if (o->kind == 'y') return T(*FLAG[o->i] ? "yes" : "no");
    if (o->kind == 'n') return g_buddy_name[0] ? g_buddy_name : "-";
    if (o->kind == 'p') {
        const int b = o->i / 16, k = pal_which(b);
        return T(k < PRESETS ? g_pal[b].name[k] : "My own");
    }
    if (o->kind == 'f') {
        if (strcmp(o->label, "rooms") == 0) snprintf(v, cap, "%d", fd_room_count(s));
        else if (strcmp(o->label, "lock_min") == 0) snprintf(v, cap, "%lld", (long long)(g_data.lock_ms / 60000));
        else if (!fd_setting_get(s, o->label, v, cap) || !v[0]) return strcmp(o->label, "code_all") == 0 ? T("no") : "-";
        return T(v);
    }
    if (o->kind != 'a') return v;
    if (strcmp(o->op, "!staff") == 0) { fd_staff_list(s, v, cap); return v; }
    if (strcmp(o->op, ">lang") == 0) return fd_arabic ? "العربية" : "English";
    if (strcmp(o->op, ">agent") == 0) return g_agent.cfg.llm.model;
    if (strcmp(o->op, ">auto") == 0) return auto_value(v, cap);
    if (strcmp(o->op, ">net") == 0) return fd_offline() ? T("disconnected") : T("connected");
    const bool on = strcmp(o->op, ">phone") == 0 ? s->user[0] && fd_staff_second(s, s->user)
                    : strcmp(o->op, "!sms") == 0 ? sms_ready() : strcmp(o->op, "!ins") == 0 ? ins_ready()
                    : strcmp(o->op, ">vault") == 0 && fd_vault_on();
    return on ? T("on") : strchr("!>", o->op[0]) && strstr(">phone !sms !ins >vault", o->op) ? T("off") : v;
}

static void draw_rows(TuiRenderer *r, int b, int x0, int w, int y0, int h) {
    const size_t n = (size_t)PAGE[b].n, vis = rows_left(h > 4 ? h - 2 : h);
    const int lw = w >= 70 ? 59 : 20;
    size_t row = 0;
    char v[300];
    for (size_t i = list_start(n, (size_t)g_row[b], vis); i < n && row < vis; i++, row++) {
        const Row *o = &PAGE[b].r[i];
        const int y = y0 + (int)row;
        const bool sel = i == (size_t)g_row[b];
        if (o->kind == 'h') { draw_text(r, y, x0 + 1, o->label, COL_ACCENT, BG_DEFAULT, ATTR_BOLD, w - 2); continue; }
        const uint32_t bg = draw_row_bg(r, y, x0, w, sel);
        draw_text(r, y, x0 + 3, row_label(o), o->kind == 'x' ? COL_DANGER_FG : COL_TEXT_FG, bg,
                  sel || o->kind == 'x' ? ATTR_BOLD : 0, lw - 1);
        int vx = lw + 3;
        if (o->kind == 'c') {
            draw_raw(r, y, x0 + vx, "████", 0xFF000000u | g_pal[o->i / 16].now[o->i % 16], bg, 0, 4);
            vx += 5;
        }
        draw_raw(r, y, x0 + vx, row_value(o, v, sizeof(v)), sel ? COL_TEXT_FG : COL_DIM_FG, bg, 0, w - vx - 1);
    }
    const char kind = PAGE[b].r[g_row[b]].kind;
    if (vis < rows_left(h))
        draw_text(r, y0 + h - 1, x0 + 1, kind == 'c' ? "← → darker, lighter   Enter type it"
                  : kind == 'p' || kind == 'y' ? "← → changes it" : kind == 'x' ? "Enter: nothing is deleted before you have confirmed it"
                  : "Enter opens it", COL_DIM_FG, BG_DEFAULT, 0, w - 2);
}

static void row_step(TuiApp *app, const Row *o, int d) {
    const int b = o->i / 16;
    if (o->kind == 'p') {
        const int n = PRESETS + g_pal[b].own;
        memcpy(g_pal[b].now, g_pal[b].set[(pal_which(b) + d + n) % n], sizeof(g_pal[b].now));
        pal_save(app, b);
    } else if (o->kind == 'c') {
        uint32_t c = 0;
        for (int i = 0; i < 24; i += 8) {
            const int v = (int)(g_pal[b].now[o->i % 16] >> i & 255) + d * 8;
            c |= (uint32_t)(v < 0 ? 0 : v > 255 ? 255 : v) << i;
        }
        if (!pal_set(app, o->i, c)) toast(app, "Too little contrast: text could not be read any more");
    } else if (o->kind == 'y') {
        *FLAG[o->i] = !*FLAG[o->i];
        fd_setting_set(g_data.store, o->op, *FLAG[o->i] ? "yes" : "no");
    }
}

/* b: which page. False: the key means something else. */
static bool row_key(TuiApp *app, int b, int k) {
    const Row *const R = PAGE[b].r, *const o = &R[g_row[b]];
    const int n = PAGE[b].n;
    const int by = k == K_UP ? -1 : k == K_DOWN ? 1 : k == K_PGUP ? -10 : k == K_PGDN ? 10 : k == K_HOME ? -n : k == K_END ? n : 0;
    if (by) {
        int to = g_row[b] + by;
        to = to < 0 ? 0 : to >= n ? n - 1 : to;
        while (to > 0 && R[to].kind == 'h') to += by < 0 ? -1 : 1; /* the last is none */
        g_row[b] = R[to].kind == 'h' ? to + 1 : to;
        return true;
    }
    if ((k == K_LEFT || k == K_RIGHT) && strchr("pcy", o->kind)) { row_step(app, o, k == K_LEFT ? -1 : 1); return true; }
    if (k == K_LEFT || k == K_RIGHT) return true;
    if (k != '\r' && k != '\n') return false;
    switch (o->kind) {
        case 'a': case 'f':
            act_op(app, o->op, 0);
            if (o->kind == 'f') form_at(o->label);
            break;
        case 'c':
            form_open(app, "!color", row_label(o), "color");
            form_set("color", "%06X", (unsigned)g_pal[o->i / 16].now[o->i % 16]);
            g_form.id = o->i;
            break;
        case 'n':
            form_open(app, "!name", "What is she called?", "buddy_name?");
            form_set("buddy_name", "%s", g_buddy_name);
            break;
        case 'b':
            tui_set_view(app, VIEW_ASCII_COMPANION);
            g_custom = true;
            break;
        case 'x': nuke_form(app); break;
        default:  row_step(app, o, 1); break;
    }
    return true;
}
