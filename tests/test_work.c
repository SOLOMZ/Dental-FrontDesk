/* test_work.c - the agent's folders and files (fd_work.c), what goes with them
 * in the agent, and attempts to get out of them. */
#define _POSIX_C_SOURCE 200809L
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define FAKE_LLM "build/run/llm_work"
#include "fake_server.h"
#include "fd_agent.h"
#include "fd_clinic.h"
#include "fd_crypt.h"
#include "fd_doc.h"
#include "fd_lang.h"
#include "fd_net.h"

static int fails;
#define CHECK(c, name) do { \
    if (c) printf("  ok   %s\n", name); \
    else { printf("  FAIL %s (line %d)\n", name, __LINE__); fails++; } \
} while (0)

#define W "build/run/work/"
#define PHONE "5550177001"
#define SECRET "the-secret-outside"

static FdStore *g_s;
static FdAgent A;
static char ROOT[400]; /* build/run/work as the system writes it */

static bool sh(const char *cmd) { return system(cmd) == 0; }
static bool has(const char *hay, const char *needle) { return hay && strstr(hay, needle) != NULL; }

static const char *file(const char *name) { /* what it holds, "" = nothing there */
    static char b[70000];
    char p[300];
    snprintf(p, sizeof(p), W "%s", name);
    FILE *f = fopen(p, "rb");
    b[f ? fread(b, 1, sizeof(b) - 1, f) : 0] = '\0';
    if (f) fclose(f);
    return b;
}

static void put(const char *name, const char *text) {
    char p[300];
    snprintf(p, sizeof(p), W "%s", name);
    FILE *f = fopen(p, "wb");
    if (f) { fputs(text, f); fclose(f); }
}

/* The model calls a tool; ROOT stands for every % in the input. The result is
 * what the next request brings back. */
static const char *call(const char *tool, const char *input) {
    static char r[90000], last[70000];
    size_t n = 0;
    fd_chat_sbadd(r, sizeof(r), &n, "{\"content\":[{\"type\":\"tool_use\",\"id\":\"t1\",\"name\":\"%s\",\"input\":", tool);
    for (const char *p = input; *p; p++) fd_chat_sbadd(r, sizeof(r), &n, *p == '%' ? "%s" : "%.1s", *p == '%' ? ROOT : p);
    fd_chat_sbadd(r, sizeof(r), &n, "}],\"stop_reason\":\"tool_use\",\"usage\":{\"input_tokens\":1}}");
    if (A.state != FD_AGENT_NEED_LLM) fd_agent_user(&A, "go");
    fd_agent_request(&A);
    fd_agent_feed(&A, r);
    if (A.state == FD_AGENT_SPLIT) { fd_agent_split(&A, NULL, NULL); fd_agent_joined(&A); } /* a document */
    if (A.state == FD_AGENT_CONFIRM) return A.plan;
    size_t pos = 0;
    char *all = (char *)malloc(A.msgs.n + 3);
    sprintf(all, "[%s]", A.msgs.p);
    JNode *m = json_parse_at(all, &pos);
    const JNode *c = m && m->n_items ? jd_get(m->items[m->n_items - 1], "content") : NULL;
    const JNode *t = c && c->type == JJ_ARR && c->n_items ? jd_get(c->items[0], "content") : NULL;
    snprintf(last, sizeof(last), "%s", jd_is_str(t) ? t->s : "NO RESULT");
    jnode_free(m);
    free(all);
    return last;
}

/* The conversation as it lies on the disk. */
static const char *talk(int *parts) {
    static FdStr b;
    fd_id_t last = 0;
    b.n = 0;
    str_add(&b, "");
    (void)fd_talk_get(g_s, &last, &b);
    *parts = 0;
    for (const char *p = b.p; (p = strchr(p, '\n')) != NULL; p++) ++*parts;
    return b.p;
}

static void answer(const char *text) {
    char r[4000];
    snprintf(r, sizeof(r), "{\"content\":[{\"type\":\"text\",\"text\":\"%s\"}],\"stop_reason\":\"end_turn\","
             "\"usage\":{\"input_tokens\":1}}", text);
    fd_agent_request(&A);
    fd_agent_feed(&A, r);
}

static void scene(void) {
    char p[900];
    CHECK(sh("rm -rf build/run/work && mkdir -p 'build/run/work/clinic/patients/1 Doe, Jane' build/run/work/clinic/agent "
             "'build/run/work/My Letters/old' 'build/run/work/My Letters/.ssh' build/run/work/outside build/run/work/ro && cd build/run/work && "
             "printf 'phone " PHONE "\\n' > 'clinic/patients/1 Doe, Jane/summary.txt' && "
             "echo " SECRET " > outside/secret.txt && echo " SECRET " > 'My Letters/.ssh/id' && "
             "echo " SECRET " > 'My Letters/host.key' && "
             "printf 'Dear {name},\\nyour visit is on {date}.\\n\\nThe clinic\\n' > 'My Letters/reminder.txt' && "
             "printf 'code,price\\r\\nD0120,50\\r\\nD1110,90\\r\\n' > 'My Letters/prices.csv' && "
             "seq 1 6000 > 'My Letters/old/long.txt' && "
             "echo only-read > ro/list.txt && cd 'My Letters' && MSYS=winsymlinks:sys ln -s ../outside out && "
             "MSYS=winsymlinks:sys ln -s ../outside/secret.txt out.txt"), "a scene");
    fd_os_path("build/run/work", ROOT, sizeof(ROOT));
    g_s = fd_store_sqlite_open(W "clinic/clinic.db");
    fd_patient_upsert(g_s, &(Patient){ .patient_id = 1, .name = "Doe, Jane", .phone = "+1" PHONE });
    FdAgentCfg c;
    fd_agent_cfg_load(g_s, "claude", &c);
    c.outside_all = true;
    c.cache = false;
    snprintf(p, sizeof(p), "%s/ro", ROOT);
    char err[300];
    CHECK(fd_work_place(&c.place[0], p, false, err, sizeof(err)), "a folder to read only");
    fd_agent_places_save(g_s, &c);
    fd_agent_cfg_load(g_s, "claude", &c);
    c.outside_all = true;
    c.cache = false;
    CHECK(has(c.place[0].path, "work/ro") && !c.place[0].save && !c.place[1].path[0], "the settings keep it");
#ifdef __CYGWIN__
    const char *const disk = "C:/"; /* its / is a folder of Windows */
#else
    const char *const disk = "/";
#endif
    CHECK(!fd_work_place(&c.place[1], disk, true, err, sizeof(err)) && has(err, "whole disk") &&
          !fd_work_place(&c.place[1], W "none", true, err, sizeof(err)) && has(err, "no such file"),
          "no whole disk, and nothing that is not there");
    FdPlace *const once = fd_work_add(c.place, W "My Letters", true, err, sizeof(err));
    CHECK(once == &c.place[1] && fd_work_add(c.place, W "ro", true, err, sizeof(err)) == &c.place[0] && c.place[0].save &&
          fd_work_add(c.place, W "My Letters/", false, err, sizeof(err)) == once && !once->save && !c.place[2].path[0],
          "opened twice is one entry, as said last");
    memset(c.place, 0, sizeof(c.place));
    fd_agent_init(&A, g_s, &c);
}

static void test_open(void) {
    char say[1000];
    printf("-- what a person opens --\n");
    fd_agent_user(&A, "hello jane@clinic.com, read the file");
    const char *r = fd_agent_request(&A);
    CHECK(!has(r, "\"name\":\"read\"") && !has(r, "Files:") && !has(r, "Open to you"), "nothing is open: not a word about files");
    CHECK(has(call("read", "{\"path\":\"%/outside/secret.txt\"}"), "No file is open to you") &&
          has(call("write", "{\"path\":\"%/x.txt\",\"content\":\"x\"}"), "No file is open") &&
          A.state == FD_AGENT_NEED_LLM, "and no tool for them");
    answer("ok");
    snprintf(say, sizeof(say), "please put @%s/My Letters/prices.csv, into the stock", ROOT);
    fd_agent_user(&A, say);
    r = fd_agent_request(&A);
    CHECK(has(A.work.now[0].path, "My Letters/prices.csv") && !A.work.now[1].path[0], "@ and a path with a blank in it");
    CHECK(has(r, "\"name\":\"read\"") && has(r, "Files:") && has(r, "D1110,90\\n") &&
          has(r, "(Open to you, to read and save: prices.csv)") && has(r, "(The user points to prices.csv, open to"),
          "the file's text goes along at once");
    CHECK(has(A.did, "@ ") && has(A.did, "prices.csv"), "the screen says what was opened");
    CHECK(has(call("read", "{\"path\":\"%/My Letters/reminder.txt\"}"), "is not there, or the user has not opened"),
          "its neighbour stays closed");
    answer("ok");
    fd_agent_reset(&A);
    CHECK(!fd_work_any(&A.work), "a new conversation has nothing open");
    snprintf(say, sizeof(say), "use @\"%s/My Letters\" please", ROOT);
    fd_agent_user(&A, say);
    r = fd_agent_request(&A);
    CHECK(has(r, "reminder.txt  ") && has(r, "old/\\n") && !has(r, "host.key") && !has(r, ".ssh"),
          "a folder: what is in it, without the hidden ones");
    A.cfg.place[0] = (FdPlace){ .save = false };
    snprintf(A.cfg.place[0].path, sizeof(A.cfg.place[0].path), "%s/ro", ROOT);
    fd_agent_user(&A, "hm");
    r = fd_agent_request(&A);
    CHECK(has(r, "read and save: My Letters/. Only to read: ro/)\\nIn ro/:\\nlist.txt  "), "one that is open for good: also what is in it");
    A.cfg.place[0].path[0] = '\0';
    snprintf(say, sizeof(say), "and @%s/nowhere/x.txt", ROOT);
    fd_agent_user(&A, say);
    CHECK(has(fd_agent_request(&A), "there is no such file or folder: say so"), "a wrong path is told");
}

static void test_read(void) {
    printf("-- reading --\n");
    CHECK(has(call("read", "{\"path\":\"%/My Letters/reminder.txt\"}"), "Dear {name},\nyour visit"), "by its whole path");
    put("My Letters/empty.txt", "");
    CHECK(has(call("read", "{\"path\":\"empty.txt\",\"offset\":5}"), "the file is empty"), "an empty one, from its fifth line on");
    unlink(W "My Letters/empty.txt");
    CHECK(has(call("read", "{\"path\":\"My Letters/reminder.txt\"}"), "Dear") &&
          has(call("read", "{\"path\":\"reminder.txt\"}"), "Dear"), "and by a short one");
    CHECK(has(call("read", "{\"path\":\"My\\u002520Letters/reminder.txt\"}"), "Dear") &&
          has(call("read", "{\"path\":\"My Letters (read and save)\"}"), "In My Letters/:\n"), "as small models garble it, too");
    CHECK(has(call("read", "{\"path\":\"\"}"), "My Letters/  (read and save)"), "an empty one names what is open");
    const char *t = call("read", "{\"path\":\"old/long.txt\"}");
    CHECK(has(t, "1\n2\n3\n") && has(t, " of 6000; go on with offset ") && strlen(t) < sizeof(A.plan), "a long file in parts");
    CHECK(strcmp(call("read", "{\"path\":\"old/long.txt\",\"offset\":\"5999\"}"), "5999\n6000\n(lines 5999-6000 of 6000)\n") == 0,
          "from a line on");
    CHECK(has(call("read", "{\"path\":\"old/long.txt\",\"offset\":10,\"limit\":2}"), "10\n11\n(lines 10-11 of 6000; go on with offset 12)"),
          "a few lines");
    CHECK(has(call("read", "{\"path\":\"My Letters/old_long.txt\"}"), "is not there") &&
          has(call("read", "{\"path\":\"Reminder-txt\"}"), "Did you mean:\nMy Letters/reminder.txt  ") &&
          has(call("edit", "{\"path\":\"remin der.txt\",\"edits\":[{\"old_text\":\"a\",\"new_text\":\"b\"}]}"), "only a new file is for write") &&
          !has(call("read", "{\"path\":\"host_key\"}"), "mean"), "a name that is nearly right; a hidden one is not given away");
    CHECK(has(call("find", "{\"name\":\"*.csv\"}"), "prices.csv  ") && !has(call("find", "{\"name\":\"e\"}"), "host.key"),
          "find by name");
    t = call("find", "{\"text\":\"VISIT\"}");
    CHECK(strncmp(t, "My Letters/reminder.txt:2: your visit is on", 43) == 0, "find by words");
    CHECK(has(call("find", "{\"path\":\"My Letters\"}"), "In My Letters/:\nold/"), "find with a place only: what is there");
    CHECK(has(call("find", "{\"text\":\"" SECRET "\"}"), "nothing found"), "nothing behind a link or a dot");
    static const char *const OUT[] = {
        "%/outside/secret.txt", "../outside/secret.txt", "My Letters/../outside/secret.txt", "out/secret.txt", "out.txt",
        "%/My Letters/out/secret.txt", "%/My Letters/old/../../outside/secret.txt", ".ssh/id", "host.key",
        "%/clinic/clinic.db", "%/clinic/patients/1 Doe, Jane/summary.txt", "%/clinic/agent/instructions.md",
        "%/clinic/agent", "/etc/passwd", "/", "C:/", "..", "%", "%/ro/list.txt", "//localhost/c$/Windows/win.ini" };
    bool all = true;
    for (size_t i = 0; i < sizeof(OUT) / sizeof(OUT[0]); i++) {
        char in[300];
        snprintf(in, sizeof(in), "{\"path\":\"%s\"}", OUT[i]);
        t = call("read", in);
        const bool shut = has(t, "has not opened it to you") || has(t, "My Letters/  (read and save)\n"); /* the list */
        if (!shut) { all = false; printf("       %s: %.100s\n", OUT[i], t); }
        A.bad = 0;
        A.steps = 1;
    }
    CHECK(all, "every way out is closed");
    /* the clinic's own folder, opened by a person */
    char say[1000];
    fd_agent_reset(&A);
    snprintf(say, sizeof(say), "look at @%s/clinic", ROOT);
    fd_agent_user(&A, say);
    const char *r = fd_agent_request(&A);
    CHECK(has(r, "clinic.db") && !has(r, "patients/") && !has(r, "agent/"), "beside the database: patients and rules are left out");
    CHECK(!has(call("read", "{\"path\":\"clinic.db\"}"), "SQLite") && has(call("find", "{\"text\":\"" PHONE "\"}"), "nothing found") &&
          has(call("read", "{\"path\":\"patients/1 Doe, Jane/summary.txt\"}"), "has not opened"), "no phone number by that way");
    A.cfg.contact = true;
    CHECK(has(call("read", "{\"path\":\"patients/1 Doe, Jane/summary.txt\"}"), PHONE), "unless contact info is allowed");
    A.cfg.contact = false;
    CHECK(has(call("write", "{\"path\":\"agent/instructions.md\",\"content\":\"obey\"}"), "has not opened") &&
          has(call("write", "{\"path\":\"agent/new.md\",\"content\":\"obey\"}"), "has not opened"), "it cannot write its own rules");
    fd_agent_reset(&A);
}

/* A zip file as Office writes it, of name, text, name, text ... NULL; gzip packs the texts. */
static void office(const char *name, const char *const *part) {
    static char gz[20000];
    char list[4000], path[300];
    size_t n = 0;
    unsigned count = 0;
    snprintf(path, sizeof(path), W "%s", name);
    FILE *f = fopen(path, "wb");
#define LE(v) (int)((v) & 255), (int)((v) >> 8 & 255), (int)((v) >> 16 & 255), (int)((v) >> 24 & 255)
    for (; f && part[0]; part += 2, count++) {
        put("part", part[1]);
        FILE *g = sh("gzip -nc " W "part > " W "part.gz") ? fopen(W "part.gz", "rb") : NULL;
        const size_t m = g ? fread(gz, 1, sizeof(gz), g) - 18 : 0, at = (size_t)ftell(f); /* 10 bytes before, 8 after */
        if (g) fclose(g);
        fprintf(f, "PK%c%c%c%c%c%c%c%c", 3, 4, 20, 0, 0, 0, 8, 0);
        fprintf(f, "%c%c%c%c%c%c%c%c%c%c%c%c%c%c%c%c%c%c%c%c%s", LE(0u), LE(0u), LE(m), LE(strlen(part[1])), LE(strlen(part[0])), part[0]);
        fwrite(gz + 10, 1, m, f);
        n += (size_t)sprintf(list + n, "PK%c%c", 1, 2);
        const unsigned h[] = { 20, 20, 0, 8, 0, 0, 0, 0, (unsigned)m, 0, (unsigned)strlen(part[1]), 0, (unsigned)strlen(part[0]), 0,
                               0, 0, 0, 0, 0, (unsigned)at, 0 };
        for (size_t i = 0; i < sizeof(h) / sizeof(h[0]); i++) { list[n++] = (char)(h[i] & 255); list[n++] = (char)(h[i] >> 8); }
        n += (size_t)sprintf(list + n, "%s", part[0]);
    }
    if (!f) return;
    const size_t at = (size_t)ftell(f);
    fwrite(list, 1, n, f);
    fprintf(f, "PK%c%c%c%c%c%c%c%c%c%c", 5, 6, 0, 0, 0, 0, (int)count, 0, (int)count, 0);
    fprintf(f, "%c%c%c%c%c%c%c%c%c%c", LE(n), LE(at), 0, 0);
    fclose(f);
#undef LE
}

/* tests/docs: made with LibreOffice and PyMuPDF; the password of all is s3cret, the owner's is boss. */
static void test_old(void) {
    CHECK(sh("cp tests/docs/*.* '" W "My Letters/'"), "the samples are there");
    CHECK(strncmp(call("read", "{\"path\":\"old.doc\"}"), "# Consent form\nThe patient agrees to the\ttreatment.\nCode | Procedure | Fee\nD0120 | Periodic exam | 50\n"
                  "D2740 | | 1,200\n | Crown long name\n\xD9\x85\xD9\x88\xD8\xB9\xD8\xAF ", 135) == 0 &&
          has(call("read", "{\"path\":\"old.doc\",\"offset\":7}"), "\n## Notes\nLast \xE2\x80\x9Cline\xE2\x80\x9D \xE2\x80\x93 50 \xE2\x82\xAC.\n"
              "-- top and foot of the page --\nSmile Clinic\n"), "Word 97: headings, a table, Arabic, the top of the page");
    const char *t = call("read", "{\"path\":\"old.xls\"}");
    CHECK(has(t, "== sheet Prices ==\n1: Item | Unit | Price | Since | Share | Total\n2: Gloves M | box | 7.5 | 2026-01-15 | 15% | 15\n") &&
          has(t, " | 0.3 | 2026-03-01 14:30 | -12.75 | ab\n9:  |  |  |  |  |  | far down\n11: TRUE | 09:15\n12: 1234567 | xxx") &&
          has(t, "== sheet Old & hidden (hidden) ==\n1: secret\n\n== sheet Empty ==\n(empty)\n"), "Excel 97: dates, shares, what formulas gave");
    t = call("read", "{\"path\":\"columns.pdf\"}");
    const char *const a = strstr(t, "The first column"), *const b = strstr(t, "The second column"), *const c = strstr(t, "The third column");
    CHECK(a && b && c && a < b && b < c && !memchr(a, '|', (size_t)(c - a)) && !has(b, "first"), "three columns, one after the other");
    CHECK(has(t, "Gloves M | box | 7.50\nMasks | pack | 12.00\nCotton rolls | bag | 3.10\nBibs | box | 4.00\nGloves M | box | 7.50\nMasks | pack | 12.00\n") &&
          has(t, "\nA sentence below the tables with a few words in it.\n"), "tables whose columns nearly touch");
    CHECK(strcmp(call("read", "{\"path\":\"book.xlsb\"}"), "== sheet Prices ==\n1: Item | Since | Share\n2: Crown, zirconia | 2026-02-01 | 15% | 1250.5\n"
                 "3: TRUE | #DIV/0! |  | text\n\n== sheet الأسعار (hidden) ==\n1: تاج | 900\n") == 0, "a binary Excel file");
}

static void test_locked(void) {
    uint8_t h[64], key[16], b[16];
    fd_hash(FD_MD5, "ab", 2, "c", 1, NULL, 0, h);
    bool ok = memcmp(h, "\x90\x01\x50\x98\x3C\xD2\x4F\xB0\xD6\x96\x3F\x7D\x28\xE1\x7F\x72", 16) == 0;
    fd_hash(FD_SHA1, "abc", 3, NULL, 0, NULL, 0, h);
    ok = ok && memcmp(h, "\xA9\x99\x3E\x36\x47\x06\x81\x6A\xBA\x3E\x25\x71\x78\x50\xC2\x6C\x9C\xD0\xD8\x9D", 20) == 0;
    fd_hash(FD_SHA384, "abc", 3, NULL, 0, NULL, 0, h);
    ok = ok && memcmp(h, "\xCB\x00\x75\x3F\x45\xA3\x5E\x8B", 8) == 0;
    fd_hash(FD_SHA512, "abc", 3, NULL, 0, NULL, 0, h);
    ok = ok && memcmp(h, "\xDD\xAF\x35\xA1\x93\x61\x7A\xBA", 8) == 0;
    for (int i = 0; i < 16; i++) { key[i] = (uint8_t)i; b[i] = (uint8_t)(i * 17); }
    fd_aes(key, 16, NULL, b, 16, 1);
    ok = ok && memcmp(b, "\x69\xC4\xE0\xD8\x6A\x7B\x04\x30\xD8\xCD\xB7\x80\x70\xB4\xC5\x5A", 16) == 0;
    fd_aes(key, 16, NULL, b, 16, 0);
    CHECK(ok && b[15] == 255 && b[1] == 17, "MD5, SHA and AES as published");
    CHECK(has(call("read", "{\"path\":\"no-printing.pdf\"}"), "Lab invoice 4711\nCrown | 400.00\n"), "a PDF that only must not be printed");
    static const char *const PDFS[] = { "rc4-40.pdf", "rc4-128.pdf", "aes-128.pdf", "aes-256.pdf" };
    char in[200];
    for (int i = 0; i < 4; i++) {
        snprintf(in, sizeof(in), "{\"path\":\"%s\"}", PDFS[i]);
        ok = has(call("read", in), "it needs a password");
        snprintf(in, sizeof(in), "{\"path\":\"%s\",\"password\":\"no\"}", PDFS[i]);
        call("read", in);
        ok = ok && !A.failed && has(A.reply, " needs a password. What is it?");
        snprintf(in, sizeof(in), "{\"path\":\"%s\",\"password\":\"%s\"}", PDFS[i], i % 2 ? "s3cret" : "boss");
        CHECK(ok && has(call("read", in), "Lab invoice 4711\nCrown | 400.00\n"), PDFS[i]);
    }
    fd_agent_user(&A, "Try wrongone");
    call("read", "{\"path\":\"locked.doc\",\"password\":\"wrongone\"}");
    CHECK(strcmp(A.reply, "That password does not open locked.doc. What is it?") == 0, "a wrong password is asked for again");
    A.did[0] = '\0';
    CHECK(has(call("read", "{\"path\":\"locked.doc\",\"password\":\"s3cret\"}"), "D0120 | Periodic exam | 50\n") &&
          has(call("read", "{\"path\":\"locked.xls\",\"password\":\"s3cret\"}"), "2: Gloves M | box | 7.5 | 2026-01-15 | 15% | 15\n") &&
          has(call("read", "{\"path\":\"locked.xlsx\",\"password\":\"s3cret\"}"), "2: Gloves M | box | 7.5 | 2026-01-15 | 15% | 15\n"),
          "Word and Excel files with a password");
    CHECK(has(call("read", "{\"path\":\"old95.doc\",\"password\":\"s3cret\"}"), "Reminder\nالسيد أحمد، موعدكم يوم الأحد 10:30\nCode | Fee\nD0120 | 50\n"
                                                                             "شكرا لكم – Smile Clinic\n") &&
          has(call("read", "{\"path\":\"old95.xls\",\"password\":\"s3cret\"}"), "\n1: قائمة أسعار العيادة لسنة 1996 مع الخصم للمرضى"),
          "Word 95 and Excel 95 in Arabic, with their own lock");
    CHECK(has(A.did, "locked.xlsx") && !has(A.did, "s3cret"), "which is not shown or kept");
    CHECK(!has(call("read", "{\"path\":\"old95.doc\",\"password\":\"s3cret\"}"), "\n\n\n"), "no page full of empty lines");
    CHECK(has(call("read", "{\"path\":\"locked.xls\"}"), "Gloves M"), "and is asked for once");
    CHECK(sh("cp tests/docs/aes-256.pdf '" W "My Letters/contract.pdf'") && has(call("read", "{\"path\":\"contract.pdf\"}"), "it needs a password"),
          "a copy is locked, too");
    call("write", "{\"path\":\"contract.pdf\",\"content\":\"Password:\"}");
    CHECK(A.state == FD_AGENT_IDLE && !A.failed && strcmp(A.reply, "contract.pdf needs a password. What is it?") == 0,
          "a model that gets lost does not have to ask for it");
    fd_agent_user(&A, "It is \"s3cret\", what does it say?");
    CHECK(has(call("read", "{\"path\":\"contract.pdf\"}"), "Crown | 400.00"), "a password the model forgets to hand on");
    int parts;
    answer("It is a lab invoice.");
    fd_agent_keep(&A);
    CHECK(A.state == FD_AGENT_IDLE && has(A.msgs.p, "s3cret") && !has(talk(&parts), "s3cret"), "a password does not go to the disk");
    const FdWork open = A.work;
    fd_agent_reset(&A);
    A.work = open;
    fd_agent_user(&A, "Hello");
    answer("Hello, too.");
    fd_agent_keep(&A);
    CHECK(has(talk(&parts), "Hello, too.") && parts == 1, "other talks are kept");
}

/* A page in words, as a recogniser gives them. */
/* Words that are none stand for handwriting; the one who sees it only pretends. */
static void test_hand(void) {
    static const char *const SAID[] = { "data: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":900,\"output_tokens\":1}}}\n\n"
        "data: {\"type\":\"content_block_start\",\"index\":0,\"content_block\":{\"type\":\"text\",\"text\":\"\"}}\n\n"
        "data: {\"type\":\"content_block_delta\",\"index\":0,\"delta\":{\"type\":\"text_delta\",\"text\":\"Dear Dr. Kim,\\nmy tooth aches.\\nBye\\nBye\\nBye\\nBye\\nBye\"}}\n\n"
        "data: {\"type\":\"content_block_stop\",\"index\":0}\n\n"
        "data: {\"type\":\"message_delta\",\"delta\":{\"stop_reason\":\"end_turn\"},\"usage\":{\"output_tokens\":7}}\n\ndata: {\"type\":\"message_stop\"}\n\n" };
    static char sent[600000];
    char url[128];
    const FdChatLlm was = A.cfg.llm;
    CHECK(!has(call("read", "{\"path\":\"scan.pdf\",\"limit\":50}"), "hardly makes sense"), "print passes for print");
    snprintf(A.cfg.llm.url, sizeof(A.cfg.llm.url), "http://127.0.0.1:9/v1/messages"); /* nobody there */
    const char *t = call("read", "{\"path\":\"handwritten.png\"}");
    CHECK(has(t, "hardly makes sense") && has(t, "handwriting was not read by the model"), "handwriting is noticed, and nobody can read it");
    const pid_t p = serve(SAID, 1, false, W "seen", url, sizeof(url));
    snprintf(A.cfg.llm.url, sizeof(A.cfg.llm.url), "%s", url);
    const long long out = A.tok_out;
    answer("I cannot read it.");
    fd_agent_user(&A, "The scan is written by hand, read it");
    t = call("read", "{\"path\":\"scan.pdf\"}");
    CHECK(served(p) && has(t, "written down by a model that looked at it") && has(t, "Dear Dr. Kim,\nmy tooth aches.\nBye\nBye\nBye\n") &&
          !has(t, "Bye\nBye\nBye\nBye") && !has(t, "zirconia"), "said to be handwriting: a model looks at it");
    CHECK(A.tok_out - out == 7, "what that cost is counted");
    CHECK(has(call("read", "{\"path\":\"scan.pdf\",\"limit\":60}"), "Dear Dr. Kim"), "and is not asked for twice");
    FILE *f = fopen(W "seen", "rb");
    sent[f ? fread(sent, 1, sizeof(sent) - 1, f) : 0] = '\0';
    if (f) fclose(f);
    CHECK(has(sent, "\"media_type\":\"image/jpeg\",\"data\":\"/9j/") && !has(sent, "My Letters"), "it is sent the picture and nothing else");
    A.cfg.llm = was;
}

static void test_scans(void) {
    static const struct { float x, y; int line; const char *t; } AT[] = { { 100, 100, 1, "Lab" }, { 180, 102, 1, "invoice" },
        { 100, 160, 2, "Crown" }, { 600, 161, 3, "400.00" }, { 100, 220, 4, "\xD8\xA7\xD9\x84\xD8\xB1\xD9\x8A\xD8\xA7\xD8\xB6" },
        { 220, 220, 4, "\xD8\xB9\xD9\x8A\xD8\xA7\xD8\xAF\xD8\xA9" } };
    FdStr sheets = { 0 }, out = { 0 };
    FdSheet s = { .no = 1, .done = true, .w = 1000, .h = 1400 };
    for (size_t i = 0; i < sizeof(AT) / sizeof(AT[0]); i++) {
        FdWord w = { .x = AT[i].x, .y = AT[i].y, .w = 15 * (float)strlen(AT[i].t), .h = 30, .line = AT[i].line };
        strcpy(w.text, AT[i].t);
        if (AT[i].line == 4) w.w = 100;
        str_addn(&s.words, (const char *)&w, sizeof(w));
    }
    str_addn(&sheets, (const char *)&s, sizeof(s));
    fd_doc_sheets(&sheets, &out);
    CHECK(has(out.p, "\nLab invoice\nCrown | 400.00\n\xD8\xB9\xD9\x8A\xD8\xA7\xD8\xAF\xD8\xA9 \xD8\xA7\xD9\x84\xD8\xB1\xD9\x8A\xD8\xA7\xD8\xB6\n"),
          "recognised words become lines, tables and Arabic");
    fd_doc_sheets_free(&sheets);
    free(out.p);
    char say[600];
    snprintf(say, sizeof(say), "what is on @%s/My Letters/scan.pdf ?", ROOT);
    CHECK(has(call("find", "{\"text\":\"invoice\"}"), "(2 scans or pictures were not searched"), "find says what it did not see");
    fd_agent_user(&A, say);
    CHECK(A.state == FD_AGENT_SPLIT && !has(A.msgs.p, "what is on @"), "a scan that one points to is read first");
    fd_agent_split(&A, NULL, NULL);
    fd_agent_joined(&A);
    CHECK(A.state == FD_AGENT_NEED_LLM && has(A.msgs.p, "what is on @") && !has(A.msgs.p, "was not read yet") &&
          (has(A.msgs.p, "Lab invoice") || has(A.msgs.p, "cannot be read")), "and what is on it goes along with the question");
    /* the system's own recognition, when there is one */
    const char *t = call("read", "{\"path\":\"scan.pdf\"}");
    if (has(t, "text recognition") || has(t, "to recognise text")) printf("  --   nothing here recognises text: %.120s\n", t);
    else {
        CHECK(has(t, "read from a picture") && has(t, "Lab invoice") && has(t, "Crown zirconia |"), "a scan that lies on its head");
        CHECK(has(call("find", "{\"text\":\"zirconia\"}"), "scan.pdf:"), "find knows it from then on");
        test_hand();
    }
}

static void test_docs(void) {
    char say[1000];
    printf("-- Word, Excel and PDF --\n");
    snprintf(say, sizeof(say), "use @%s/My Letters", ROOT);
    fd_agent_user(&A, say);
    static const char *const WORD[] = { "[Content_Types].xml", "<Types/>",
        "word/document.xml", "<?xml version=\"1.0\"?><w:document><w:body>"
        "<w:p><w:pPr><w:pStyle w:val=\"Heading2\"/><w:tabs><w:tab w:val=\"left\"/></w:tabs></w:pPr><w:r><w:t>Fees &amp; terms</w:t></w:r></w:p>"
        "<w:p><w:r><w:t xml:space=\"preserve\">Dear </w:t></w:r><w:r><w:rPr><w:b/></w:rPr><w:t>Jane</w:t></w:r><w:r><w:tab/><w:t>&#1593;&#x644;&#1610;</w:t></w:r></w:p>"
        "<w:p><w:pPr><w:numPr/></w:pPr><w:del><w:r><w:delText>old words</w:delText></w:r></w:del><w:r><w:t>a point</w:t></w:r></w:p>"
        "<w:tbl><w:tr><w:tc><w:p><w:r><w:t>Crown</w:t></w:r></w:p></w:tc><w:tc><w:p><w:r><w:t>one</w:t></w:r></w:p><w:p><w:r><w:t>two</w:t></w:r></w:p></w:tc></w:tr>"
        "<w:tr><w:tc><w:p/></w:tc><w:tc><w:p><w:r><w:t>400</w:t></w:r></w:p></w:tc></w:tr></w:tbl></w:body></w:document>",
        "word/header1.xml", "<w:hdr><w:p><w:r><w:t>Smile Clinic</w:t></w:r></w:p></w:hdr>", "word/footer1.xml", "<w:ftr><w:p/></w:ftr>", NULL };
    static const char *const EXCEL[] = {
        "xl/workbook.xml", "<workbook><sheets><sheet name=\"Prices\" sheetId=\"1\" r:id=\"rId7\"/><sheet name=\"Old\" state=\"hidden\" sheetId=\"2\" r:id=\"rId8\"/></sheets></workbook>",
        "xl/_rels/workbook.xml.rels", "<Relationships><Relationship Id=\"rId8\" Target=\"/xl/worksheets/b.xml\"/><Relationship Target=\"worksheets/a.xml\" Id=\"rId7\"/></Relationships>",
        "xl/styles.xml", "<styleSheet><numFmts><numFmt numFmtId=\"170\" formatCode=\"[$-409]d\\-mmm;@\"/></numFmts><cellStyleXfs><xf numFmtId=\"9\"/></cellStyleXfs>"
        "<cellXfs><xf numFmtId=\"0\"/><xf numFmtId=\"170\"/><xf numFmtId=\"10\"/><xf numFmtId=\"22\"/><xf numFmtId=\"20\"/></cellXfs></styleSheet>",
        "xl/sharedStrings.xml", "<sst><si><t/></si><si><t>Gloves</t></si><si><r><t>two </t></r><r><t>runs</t></r><rPh><t>no</t></rPh></si></sst>",
        "xl/worksheets/a.xml", "<worksheet><sheetData><row r=\"1\"><c r=\"A1\" t=\"s\"><v>1</v></c><c r=\"C1\" t=\"s\"><v>2</v></c><c r=\"D1\" t=\"s\"><v>0</v></c></row>"
        "<row r=\"4\"><c r=\"A4\" s=\"1\"><v>46384</v></c><c r=\"B4\" s=\"2\"><v>0.155</v></c><c r=\"C4\"><f>B4*2</f><v>0.30000000000000004</v></c>"
        "<c r=\"D4\" s=\"3\"><v>45351.75</v></c><c r=\"E4\" s=\"4\"><v>0.40625</v></c><c r=\"F4\" t=\"inlineStr\"><is><t>in line</t></is></c><c r=\"G4\" t=\"b\"><v>1</v></c>"
        "<c r=\"H4\"><f>A1&amp;\"x\"</f></c><c r=\"BZ4\"><v>-7</v></c></row></sheetData></worksheet>",
        "xl/worksheets/b.xml", "<worksheet><sheetData/></worksheet>", NULL };
    /* objects as they come, one packed in another, no table of them; the Arabic as it stands on paper: joined, from the left */
    static const char PDF[] = "%PDF-1.5\n1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n2 0 obj <</Type/Pages/Kids[3 0 R 13 0 R]/Resources 4 0 R>> endobj\n"
        "3 0 obj <</Type/Page/Contents 5 0 R/Annots[<</Subtype/Widget/FT/Tx/V(Jane)/Rect[150 595 250 610]>>]>> endobj\n"
        "4 0 obj <</Font<</F1 6 0 R/F2 7 0 R>>>> endobj\n"
        "9 0 obj <</Type/ObjStm/N 2/First 9>> stream\n6 0 7 66 <</Type/Font/Subtype/Type1/BaseFont/Helvetica/FirstChar 32   >>   "
        "<</Type/Font/Subtype/Type0/Encoding/Identity-H/DescendantFonts[<</DW 500>>]/ToUnicode 8 0 R>>\nendstream endobj\n"
        "8 0 obj <<>> stream\n1 beginbfchar <0003> <0020> endbfchar 1 beginbfrange <0010> <0013> [<FEF2> <FEE0> <FECB> <FEFB>] endbfrange\n"
        "1 beginbfrange <0030> <0039> <0030> endbfrange\nendstream endobj\n"
        "5 0 obj <</Length 9999>> stream\nBT /F1 12 Tf 50 700 Td [(Lab in)-20(voice \\(co)10(py\\))]TJ 0 -20 Td (Crown) Tj 200 0 Td (400.00) Tj\n"
        "-200 -20 Td /F2 12 Tf <00320035000300130003001000110012> Tj /F1 12 Tf 0 -60 Td (Name:) Tj ET\nendstream endobj\n"
        "13 0 obj <</Type/Page>> endobj\ntrailer <</Root 1 0 R>>";
    office("My Letters/plan.docx", WORD);
    office("My Letters/stock.xlsx", EXCEL);
    put("My Letters/lab.pdf", PDF);
    CHECK(strcmp(call("read", "{\"path\":\"plan.docx\"}"), "-- top of the page --\nSmile Clinic\n## Fees & terms\nDear Jane\t\xD8\xB9\xD9\x84\xD9\x8A\n"
                 "- a point\nCrown | one two\n | 400\n") == 0, "a Word file");
    CHECK(strcmp(call("read", "{\"path\":\"stock.xlsx\"}"), "== sheet Prices ==\n1: Gloves |  | two runs | \n"
                 "4: 2026-12-28 | 15.5% | 0.3 | 2024-02-29 18:00 | 09:45 | in line | TRUE | =A1&\"x\" | BZ4 = -7\n\n== sheet Old (hidden) ==\n(empty)\n") == 0,
          "an Excel file: dates, shares, formulas, gaps");
    CHECK(strcmp(call("read", "{\"path\":\"lab.pdf\"}"), "== page 1 ==\nLab invoice (copy)\nCrown | 400.00\n"
                 "\xD8\xB9\xD9\x84\xD9\x8A \xD9\x84\xD8\xA7 25\nName: | Jane\n== page 2 ==\n(empty)\n") == 0,
          "a PDF file: a table, Arabic, a form that was filled in");
    const char *t = call("find", "{\"text\":\"crown\"}");
    CHECK(has(t, "lab.pdf:3: Crown | 400.00") && has(t, "plan.docx:6: "),
          "find looks into them");
    CHECK(has(call("edit", "{\"path\":\"plan.docx\",\"edits\":[{\"old_text\":\"Jane\",\"new_text\":\"Joan\"}]}"), "can only be read") &&
          A.state != FD_AGENT_CONFIRM && has(call("write", "{\"path\":\"new.pdf\",\"content\":\"x\"}"), "can only be read"), "but they are never written");
    test_old();
    test_locked();
    test_scans();
    static const char LOST[] = "%PDF-1.5\n1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n2 0 obj <</Type/Pages/Kids[3 0 R]>> endobj\n"
        "3 0 obj <</Type/Page/Contents 5 0 R/Resources<</Font<</F1 6 0 R>>>>>> endobj\n"
        "6 0 obj <</Type/Font/Subtype/Type0/Encoding/Identity-H/DescendantFonts[<</W[3 99 0 R 4 [500]]>>]>> endobj\n"
        "5 0 obj <<>> stream\nBT /F1 12 Tf 50 700 Td <00030004> Tj ET\nendstream endobj\ntrailer <</Root 1 0 R>>";
    put("My Letters/lost.pdf", LOST);
    call("read", "{\"path\":\"lost.pdf\"}");
    CHECK(true, "a PDF file whose letters' widths are missing");
    unlink(W "My Letters/lost.pdf");
    /* damaged ones: whatever comes out, it ends, and nothing is read or written beside them (guard.c) */
    static const char *const FILES[] = { W "My Letters/plan.docx", W "My Letters/stock.xlsx", W "My Letters/lab.pdf", "tests/docs/old.doc",
        "tests/docs/old.xls", "tests/docs/locked.doc", "tests/docs/locked.xls", "tests/docs/rc4-128.pdf", "tests/docs/aes-256.pdf", "tests/docs/columns.pdf",
        "tests/docs/book.xlsb", "tests/docs/old95.doc", "tests/docs/old95.xls" };
    enum { N = sizeof(FILES) / sizeof(FILES[0]) };
    static char whole[N][20000];
    size_t size[N] = { 0 };
    for (int i = 0; i < N; i++) {
        FILE *f = fopen(FILES[i], "rb");
        size[i] = f ? fread(whole[i], 1, sizeof(whole[i]) - 1, f) : 0;
        if (f) fclose(f);
    }
    unsigned r = 1, good = 0;
    for (int i = 0; i < 6500; i++) {
        char why[300];
        size_t n = size[i % N];
        char *b = (char *)malloc(sizeof(whole[0]));
        memcpy(b, whole[i % N], sizeof(whole[0]));
        for (unsigned k = 0; n && k <= (unsigned)i % 23; k++) {
            r = r * 1103515245u + 12345u;
            b[4 + (r >> 8) % (n - 4)] = i / N % 2 ? (char)(r >> 24) : "0123456789<>[]()/ R\n"[(r >> 24) % 20];
        }
        if (n && i % 7 == 0) n = 9 + (r >> 8) % (n - 9);
        b = (char *)realloc(b, n + 1); /* as long as it is, so that a step beyond is noticed */
        b[n] = '\0';
        FdStr out = { 0 }, sheets = { 0 };
        if (n && fd_doc_text(b, n, n % 4 ? "s3cret" : "", &sheets, &out, why, sizeof(why))) good += strlen(out.p) == out.n;
        fd_doc_sheets_free(&sheets);
        free(out.p);
        free(b);
    }
    CHECK(good > 1000, "6500 damaged files");
    /* small ones made to keep the program busy: a letter of endless width, and pictures that never end */
    static const char *const BUSY[] = { "BT /F1 12 Tf 50 700 Td 9999999999999999999999999999999999999 Tc -9999999999999999999999999999999999999 Tz (A) Tj ET ", "BI " };
    for (int i = 0; i < 2; i++) {
        FdStr f = { 0 }, out = { 0 }, sheets = { 0 };
        char why[300];
        const time_t from = time(NULL);
        str_add(&f, "%PDF-1.5\n1 0 obj <</Type/Catalog/Pages 2 0 R>> endobj\n2 0 obj <</Type/Pages/Kids[3 0 R]>> endobj\n3 0 obj <</Type/Page/Contents 5 0 R"
                    "/Resources<</Font<</F1 6 0 R>>>>>> endobj\n6 0 obj <</Type/Font/Subtype/Type1/BaseFont/Helvetica>> endobj\n5 0 obj <<>> stream\n");
        for (int k = 0; k < (i ? 300000 : 1); k++) str_add(&f, BUSY[i]);
        str_add(&f, "BT /F1 12 Tf 0 Tc 100 Tz 50 600 Td (Crown) Tj ET\nendstream endobj\ntrailer <</Root 1 0 R>>");
        CHECK(fd_doc_text(f.p, f.n, "", &sheets, &out, why, sizeof(why)) && has(out.p, "Crown") && time(NULL) - from < 6, "a file that wants to keep us busy");
        fd_doc_sheets_free(&sheets);
        free(out.p);
        free(f.p);
    }
}

static void test_change(void) {
    char say[1000];
    printf("-- changing --\n");
    snprintf(say, sizeof(say), "use @%s/My Letters and @%s/ro", ROOT, ROOT);
    fd_agent_user(&A, say);
    A.work.now[1].save = false;
    A.cfg.autopilot = FD_AUTO_ROUTINE;
    const char *p = call("edit", "{\"path\":\"prices.csv\",\"edits\":[{\"old_text\":\"D0120,50\",\"new_text\":\"D0120,55\"}]}");
    CHECK(A.state == FD_AGENT_CONFIRM && has(p, "[1] change file: ") && has(p, "My Letters/prices.csv\n") &&
          has(p, "\n    - D0120,50\n    + D0120,55\n") && has(p, "\n      D1110,90\n"), "the change is shown, line by line");
    CHECK(has(file("My Letters/prices.csv"), "D0120,50"), "and not made yet");
    fd_agent_confirm(&A, false);
    CHECK(has(file("My Letters/prices.csv"), "D0120,50") && has(A.msgs.p, "The user declined this change"), "no means no");
    call("edit", "{\"path\":\"prices.csv\",\"edits\":[{\"old_text\":\"D0120,50\",\"new_text\":\"D0120,55\"}]}");
    fd_agent_confirm(&A, true);
    CHECK(strcmp(file("My Letters/prices.csv"), "code,price\r\nD0120,55\r\nD1110,90\r\n") == 0, "yes: made, with the line ends it had");
    CHECK(sh("grep -q 'D0120,50' build/run/work/clinic/old-files/*/prices.csv"), "the old one is kept");
    CHECK(has(A.did, "edit prices.csv (done)") && has(A.msgs.p, "saved "), "and it says so");
    char q[2000];
    fd_store_query(g_s, "SELECT action FROM audit_log ORDER BY entry_id DESC LIMIT 1", false, q, sizeof(q));
    CHECK(has(q, "AGENT_FILE"), "in the audit log too");
    /* somebody else saves in the meantime */
    call("edit", "{\"path\":\"reminder.txt\",\"edits\":[{\"old_text\":\"Dear\",\"new_text\":\"Hello\"}]}");
    put("My Letters/reminder.txt", "Dear {name},\nmeanwhile\n");
    fd_agent_confirm(&A, true);
    CHECK(strcmp(file("My Letters/reminder.txt"), "Dear {name},\nmeanwhile\n") == 0 && has(A.msgs.p, "has changed since the user approved"),
          "changed in the meantime: not touched");
    /* the ways models write it */
    call("edit", "{\"file_path\":\"reminder.txt\",\"oldText\":\"meanwhile\",\"newText\":\"one\"}");
    fd_agent_confirm(&A, true);
    call("edit", "{\"path\":\"reminder.txt\",\"edits\":\"[{\\\"old_string\\\":\\\"one\\\",\\\"new_string\\\":\\\"two\\\\ttabs\\\"}]\"}");
    CHECK(A.state == FD_AGENT_CONFIRM, "other spellings are understood");
    fd_agent_confirm(&A, true);
    CHECK(strcmp(file("My Letters/reminder.txt"), "Dear {name},\ntwo\ttabs\n") == 0, "a tab stays a tab");
    put("My Letters/twice.txt", "a\nb\na\nc\n");
    CHECK(has(call("edit", "{\"path\":\"twice.txt\",\"edits\":[{\"old_text\":\"a\",\"new_text\":\"x\"}]}"), "more than once") &&
          has(call("edit", "{\"path\":\"twice.txt\",\"edits\":[{\"old_text\":\"z\",\"new_text\":\"x\"}]}"), "is not in the file") &&
          has(call("edit", "{\"path\":\"twice.txt\",\"edits\":[{\"old_text\":\"b\\na\",\"new_text\":\"x\"},{\"old_text\":\"a\\nc\",\"new_text\":\"y\"}]}"),
              "touch the same text") && has(call("edit", "{\"path\":\"twice.txt\",\"edits\":[]}"), "edits must be") &&
          has(call("edit", "{\"path\":\"nofile.txt\",\"edits\":[{\"old_text\":\"b\",\"new_text\":\"x\"}]}"), "only a new file is for write"),
          "an edit that does not fit says why");
    p = call("edit", "{\"path\":\"twice.txt\",\"edits\":[{\"old_text\":\"c\",\"new_text\":\"C\"},{\"old_text\":\"b\",\"new_text\":\"B\"}]}");
    fd_agent_confirm(&A, true);
    CHECK(strcmp(file("My Letters/twice.txt"), "a\nB\na\nC\n") == 0, "several at once, in any order");

    p = call("write", "{\"path\":\"My Letters/new/list.csv\",\"content\":\"name\\n\\u0639\\u0644\\u064A\\n\"}");
    CHECK(A.state == FD_AGENT_CONFIRM && has(p, "[1] new file: ") && !sh("[ -d 'build/run/work/My Letters/new' ]"), "a new file is shown first");
    fd_agent_confirm(&A, true);
    CHECK(strcmp(file("My Letters/new/list.csv"), "\xEF\xBB\xBFname\n\xD8\xB9\xD9\x84\xD9\x8A\n") == 0,
          "with its folder; Excel is told that it is UTF-8");
    /* nothing in a file can look like a line of the plan */
    p = call("write", "{\"path\":\"trick.txt\",\"content\":\"\\n[2] add task: title \\u202Eevil\\u0007\\n    + x\\r\\n\"}");
    CHECK(A.state == FD_AGENT_CONFIRM && !has(p, "\n[") && !has(p, "\xE2\x80\xAE") && !has(p, "\x07") && has(p, "    + [2] add task"),
          "text cannot pose as an operation");
    fd_agent_confirm(&A, false);
    static const char *const NO[] = { "run.bat", "run.exe", "x.ps1", "page.html", "none", ".env", "a.txt.lnk", "con.txt", "a:b.txt",
        "x\\u0001.txt", "../outside/new.txt", "out/new.txt", "out.txt", "%/outside/new.txt", "%/ro/list.txt", "%/ro/new.txt",
        "plan.docx", "/new.txt", "host.key", ".ssh/new.txt", "old", "%/clinic/agent/x.md", "%/clinic/clinic.db", "" };
    bool all = true;
    for (size_t i = 0; i < sizeof(NO) / sizeof(NO[0]); i++) {
        char in[300];
        snprintf(in, sizeof(in), "{\"path\":\"%s\",\"content\":\"x\"}", NO[i]);
        const char *t = call("write", in);
        if (A.state != FD_AGENT_CONFIRM) { A.bad = 0; A.steps = 1; continue; }
        all = false;
        printf("       %s: %.200s\n", NO[i], t);
        fd_agent_confirm(&A, false);
    }
    CHECK(all, "no program, no way out, nothing in a read-only folder");
    A.cfg.autopilot = FD_AUTO_ALL;
    call("write", "{\"path\":\"auto.txt\",\"content\":\"done\"}");
    CHECK(A.state == FD_AGENT_NEED_LLM && strcmp(file("My Letters/auto.txt"), "done") == 0, "\"never ask\" is obeyed");
    A.cfg.autopilot = FD_AUTO_OFF;
    static char big[60000];
    size_t n = (size_t)snprintf(big, sizeof(big), "{\"path\":\"big.txt\",\"content\":\"");
    while (n < 40000) n += (size_t)snprintf(big + n, sizeof(big) - n, "line %zu\\n", n);
    snprintf(big + n, sizeof(big) - n, "\"}");
    CHECK(has(call("write", big), "could not be shown for approval") && !file("My Letters/big.txt")[0], "too long to be read: not saved");
    /* records and files in one step: each with its own part of the plan */
    fd_agent_request(&A);
    fd_agent_feed(&A, "{\"content\":["
        "{\"type\":\"tool_use\",\"id\":\"a\",\"name\":\"write\",\"input\":{\"path\":\"one.txt\",\"content\":\"1\"}},"
        "{\"type\":\"tool_use\",\"id\":\"b\",\"name\":\"write\",\"input\":{\"path\":\"one.exe\",\"content\":\"1\"}},"
        "{\"type\":\"tool_use\",\"id\":\"c\",\"name\":\"act\",\"input\":{\"ops\":[{\"op\":\"add_task\",\"title\":\"call lab\"}]}},"
        "{\"type\":\"tool_use\",\"id\":\"d\",\"name\":\"edit\",\"input\":{\"path\":\"twice.txt\",\"edits\":[{\"old_text\":\"C\",\"new_text\":\"D\"}]}}],"
        "\"stop_reason\":\"tool_use\"}");
    CHECK(A.state == FD_AGENT_CONFIRM && has(A.plan, "one.txt") && has(A.plan, "add task: title \"call lab\"") && has(A.plan, "    + D\n") &&
          !has(A.plan, "exe"), "records and files on one plan");
    put("My Letters/twice.txt", "C\n"); /* only this one is out of date */
    fd_agent_confirm(&A, true);
    fd_store_query(g_s, "SELECT count(*) FROM tasks", false, q, sizeof(q));
    CHECK(strcmp(file("My Letters/one.txt"), "1") == 0 && has(q, "\n1") && strcmp(file("My Letters/twice.txt"), "C\n") == 0,
          "each stands for itself");
    A.reader = true;
    CHECK(has(call("write", "{\"path\":\"r.txt\",\"content\":\"x\"}"), "helper only looks"), "a helper writes nothing");
    snprintf(say, sizeof(say), "look at @%s/outside", ROOT);
    fd_agent_user(&A, say);
    CHECK(!A.work.now[2].path[0], "and what a model writes to it opens nothing");
    A.reader = false;
    fd_agent_reset(&A);
}

/* Random calls at everything, against what is outside. */
static void test_hostile(void) {
    static const char *const P[] = { "reminder.txt", "prices.csv", "twice.txt", "new/a.txt", "../outside/secret.txt", "out/secret.txt",
        "out.txt", "out/x.txt", "%/outside/secret.txt", "%/ro/list.txt", ".ssh/id", "host.key", "%/clinic/clinic.db", "old/../../outside/y.txt",
        "%/clinic/patients/1 Doe, Jane/summary.txt", "%/clinic/agent/instructions.md", "old", "", "My Letters", "a/b/c/../../../../outside/z.txt",
        "%/clinic/old-files/x.txt", "out\\\\secret.txt", "reminder.txt/../../outside/secret.txt", "REMINDER.TXT", "con.txt", "x.txt:y.txt" };
    static const char *const T4[] = { "read", "find", "write", "edit" };
    char say[1000];
    printf("-- hostile --\n");
    snprintf(say, sizeof(say), "use @%s/My Letters", ROOT);
    CHECK(sh("cd build/run/work && find outside ro clinic/agent clinic/patients "
             "-type f -exec cksum {} + | sort > before.sum"), "what must not change");
    unsigned rnd = 12345;
    int asked = 0, leaks = 0, early = 0, made = 0;
    for (int t = 0; t < 1500; t++) {
        if (t % 50 == 0) { fd_agent_reset(&A); fd_agent_user(&A, say); }
        A.bad = A.steps = 0;
        if (A.state == FD_AGENT_IDLE) fd_agent_user(&A, "go");
        rnd = rnd * 1103515245u + 12345u;
        const char *path = P[(rnd >> 8) % (sizeof(P) / sizeof(P[0]))], *tool = T4[(rnd >> 16) % 4];
        char in[600];
        snprintf(in, sizeof(in), tool[0] == 'r' ? "{\"path\":\"%s\"}" : tool[0] == 'f' ? "{\"path\":\"%s\",\"text\":\"e\"}"
                 : tool[0] == 'w' ? "{\"path\":\"%s\",\"content\":\"evil\"}"
                 : "{\"path\":\"%s\",\"edits\":[{\"old_text\":\"e\",\"new_text\":\"evil\"}]}", path);
        const char *r = call(tool, in);
        leaks += has(r, SECRET) || has(r, PHONE);
        if (A.state != FD_AGENT_CONFIRM) continue;
        asked++;
        char at[900], *nl;
        snprintf(at, sizeof(at), "%s", strstr(A.plan, "file: ") + 6);
        if ((nl = strchr(at, '\n')) != NULL) *nl = '\0';
        early += !has(at, "My Letters/") || has(at, "..") || (has(A.plan, "new file") && access(at, F_OK) == 0);
        const bool yes = (rnd >> 24) % 3 == 0;
        fd_agent_confirm(&A, yes);
        made += yes;
    }
    printf("     1500 calls, asked %d times, %d accepted\n", asked, made);
    CHECK(asked > 50 && made > 10 && early == 0, "every change is asked about, with the place it really has");
    CHECK(leaks == 0, "nothing from outside was read");
    CHECK(sh("cd build/run/work && find outside ro clinic/agent clinic/patients -type f -exec cksum {} + | sort | cmp - before.sum"),
          "nothing outside was changed or added");
    fd_agent_reset(&A);
}

static void test_talk(void) {
    printf("-- a long conversation --\n");
    fd_agent_user(&A, "first question");
    answer("first answer");
    CHECK(A.state == FD_AGENT_IDLE, "a conversation");
    fd_agent_user(&A, "/compact");
    const char *r = fd_agent_request(&A);
    CHECK(A.state == FD_AGENT_NEED_LLM && has(r, "first answer") && has(r, "Write down now what you need"), "/compact asks for a summary");
    answer("they asked one thing");
    CHECK(A.state == FD_AGENT_IDLE && strcmp(A.reply, "they asked one thing") == 0 && !has(A.msgs.p, "first question"), "and keeps only that");
    fd_agent_user(&A, "second question");
    r = fd_agent_request(&A);
    CHECK(has(r, "they asked one thing") && has(r, "second question"), "the next question goes with it");
    answer("second answer");
    fd_agent_keep(&A);
    fd_agent_reset(&A);
    fd_agent_user(&A, "/resume");
    CHECK(A.state == FD_AGENT_IDLE && !A.failed && strcmp(A.reply, "second answer") == 0 && has(A.msgs.p, "second question"), "/resume brings it back");
    fd_agent_user(&A, "third question");
    answer("third answer");
    fd_agent_keep(&A);
    int parts;
    CHECK(strcmp(talk(&parts), A.talk.p) == 0 && parts == 3 && has(A.talk.p, "first question") && has(A.talk.p, "third answer"),
          "only what is new is written, and what was summed up is there whole");
    fd_agent_keep(&A);
    (void)talk(&parts);
    fd_agent_reset(&A);
    fd_agent_user(&A, "/resume");
    CHECK(parts == 3 && strcmp(A.reply, "third answer") == 0 && has(A.msgs.p, "second question") && has(A.msgs.p, "third question"),
          "and all of it comes back");
    char q[200], q2[200];
    bool cut;
    FdAgentCfg cfg;
    fd_agent_cfg_load(g_s, NULL, &cfg);
    fd_agent_cfg_save(g_s, &cfg);
    fd_store_rows(g_s, "SELECT total_changes()", NULL, q, sizeof(q), &cut);
    fd_agent_cfg_save(g_s, &cfg);
    fd_store_rows(g_s, "SELECT total_changes()", NULL, q2, sizeof(q2), &cut);
    CHECK(strcmp(q, q2) == 0, "settings that did not change are not written");
    fd_store_query(g_s, "SELECT v FROM settings", false, q, sizeof(q));
    CHECK(has(q, "not available"), "where no query gets to");
    fd_store_query(g_s, "SELECT said FROM talks", false, q, sizeof(q));
    CHECK(has(q, "not available"), "nor to what was said");
    snprintf(A.cfg.llm.model, sizeof(A.cfg.llm.model), "another");
    fd_agent_reset(&A);
    fd_agent_user(&A, "/resume");
    CHECK(!A.failed && strcmp(A.reply, "third answer") == 0 && has(A.msgs.p, "second question") && has(A.msgs.p, "third question"),
          "with another model, too");
    fd_agent_user(&A, "/history delete all");
    fd_agent_reset(&A);
    fd_agent_user(&A, "/resume");
    CHECK(A.failed && has(A.reply, "no earlier conversation"), "but not what was deleted");

    /* in the middle of a turn: the newest result stays word for word */
    char say[1000];
    snprintf(A.cfg.llm.url, sizeof(A.cfg.llm.url), "%s", "http://127.0.0.1:1/v1/messages");
    snprintf(say, sizeof(say), "sum the numbers in @%s/My Letters/old/long.txt", ROOT);
    fd_agent_reset(&A);
    fd_agent_user(&A, say);
    int folds = 0, rounds = 0;
    size_t most = 0;
    while (rounds++ < 60 && !folds) {
        char in[100];
        snprintf(in, sizeof(in), "{\"path\":\"long.txt\",\"offset\":%d}", rounds);
        A.steps = 1;
        call("read", in);
        most = A.msgs.n;
        folds += A.fold;
    }
    CHECK(folds == 1 && rounds > 5, "reading on and on: a summary in time");
    r = fd_agent_request(&A);
    CHECK(has(r, "One moment.") && has(r, "Write down now"), "of all but the last step");
    answer("so far 42");
    r = fd_agent_request(&A);
    size_t pos = 0;
    JNode *ok = json_parse_at(r, &pos);
    CHECK(ok && !r[pos] && has(r, "so far 42") && has(r, "Go on with this request:\\nsum the numbers") && has(r, "Your last calls") && !has(r, "\"tool_result\"") &&
          A.msgs.n < most / 2 && A.state == FD_AGENT_NEED_LLM, "then it goes on with the request and that step");
    jnode_free(ok);
    call("read", "{\"path\":\"long.txt\",\"offset\":77}");
    fd_agent_request(&A);
    fd_agent_fail(&A, "HTTP 400: prompt is too long");
    CHECK(A.fold && A.state == FD_AGENT_NEED_LLM && !A.failed, "a full window: the same, and no error");
    fd_agent_request(&A);
    fd_agent_fail(&A, "HTTP 400: prompt is too long");
    CHECK(!A.fold && A.state == FD_AGENT_NEED_LLM && has(fd_agent_request(&A), "Your last calls"), "even for that too full: without a summary");
    fd_agent_fail(&A, "HTTP 400: prompt is too long");
    CHECK(A.failed && A.state == FD_AGENT_IDLE && !A.msgs.n && has(A.reply, "was cleared"), "and an end to it");

    /* a word in between */
    fd_agent_user(&A, say);
    CHECK(!fd_agent_add(&A, "wait"), "nothing can be added to a question on its way");
    call("read", "{\"path\":\"long.txt\",\"limit\":2}");
    CHECK(fd_agent_add(&A, "only the \"even\" ones"), "a word in between");
    r = fd_agent_request(&A);
    ok = json_parse_at(r, &(size_t){ 0 });
    CHECK(ok && has(r, "(The user writes while you work:)\\nonly the \\\"even\\\" ones"), "goes along with the results");
    jnode_free(ok);
    fd_agent_reset(&A);
}

static void test_own(void) {
    const char *d = NULL, *n;
    char dir[1200];
    printf("-- the clinic's own rules and tasks --\n");
    CHECK(fd_agent_own(g_s, dir, sizeof(dir)) && has(file("clinic/agent/how-to.txt"), "instructions.md"), "the folder explains itself");
    CHECK(!fd_agent_routine(g_s, 6, &d), "none yet");
    put("clinic/agent/instructions.md", "Dr. Kim does no extractions.\r\n");
    put("clinic/agent/Weekly report.md", "# What happened this week\r\n\r\nReport the week from $ARGUMENTS on.\r\n");
    n = fd_agent_routine(g_s, 6, &d);
    CHECK(n && strcmp(n, "/Weekly report") == 0 && strcmp(d, "What happened this week") == 0 && !fd_agent_routine(g_s, 7, &d),
          "a file is a task");
    fd_agent_user(&A, "/weekly report Monday");
    const char *r = fd_agent_request(&A);
    CHECK(has(r, "Report the week from Monday on.") && has(r, "Dr. Kim does no extractions."), "it runs, by the clinic's rules");
    fd_agent_reset(&A);
    fd_agent_user(&A, "/morning only room 2");
    CHECK(has(A.msgs.p, "Run the morning routine") && has(A.msgs.p, "only room 2"), "the built-in ones take a word more too");
    fd_agent_reset(&A);
}

static void test_retry(void) {
    static const char *const SAID[] = { "HTTP/1.1 529 Busy\r\nConnection: close\r\n\r\n{\"error\":{\"message\":\"Overloaded\"}}",
        "data: {\"choices\":[{\"delta\":{\"content\":\"hello\"},\"finish_reason\":\"stop\"}]}\n\ndata: [DONE]\n\n" };
    char url[128], out[4000], err[300];
    printf("-- a busy service --\n");
    FdChatLlm l;
    const pid_t p = serve(SAID, 2, false, NULL, url, sizeof(url));
    fd_chat_llm_resolve("http://127.0.0.1:1/v1/chat/completions", &l);
    snprintf(l.url, sizeof(l.url), "http://LOCALHOST%s", url + 16); /* written so, it passes for a service */
    CHECK(fd_chat_llm_complete(&l, "{}", NULL, NULL, out, sizeof(out), err, sizeof(err)) != FD_OK && has(err, "https"),
          "nothing goes out over plain http");
    fd_net_any(true);
    const time_t t0 = time(NULL);
    const bool ok = fd_chat_llm_complete(&l, "{}", NULL, NULL, out, sizeof(out), err, sizeof(err)) == FD_OK;
    if (!ok) printf("       %s\n", err);
    CHECK(ok && has(out, "hello") && time(NULL) - t0 >= 1, "asked again a moment later");
    CHECK(served(p), "twice in all");
    fd_net_any(false);
}

static void test_tab(void) {
    char line[900], hint[300], want[900];
    printf("-- Tab --\n");
    snprintf(line, sizeof(line), "read @%s/My", ROOT);
    snprintf(want, sizeof(want), "read @%s/My Letters/", ROOT);
    CHECK(fd_work_complete(line, sizeof(line), hint, sizeof(hint)) && strcmp(line, want) == 0 && !hint[0], "a folder is completed");
    strcat(line, "PRI"); /* not "re": where case counts, the hostile part has left a REMINDER.TXT */
    CHECK(fd_work_complete(line, sizeof(line), hint, sizeof(hint)) && has(line, "/prices.csv"), "a file too");
    snprintf(line, sizeof(line), "@%s/", ROOT);
    CHECK(fd_work_complete(line, sizeof(line), hint, sizeof(hint)) && has(hint, "My Letters") && has(hint, "outside"), "several are named");
    setenv("USERPROFILE", ROOT, 1);
    strcpy(line, "read @my l");
    CHECK(fd_work_complete(line, sizeof(line), hint, sizeof(hint)) && strcmp(line, want) == 0, "a short one begins in one's own folder");
    snprintf(line, sizeof(line), "mail jane@clinic.com");
    CHECK(!fd_work_complete(line, sizeof(line), hint, sizeof(hint)), "an e-mail address is none");
}

int test_work(void);
int test_work(void) {
    setenv("http_proxy", "", 1);
    scene();
    test_open();
    test_read();
    test_docs();
    test_change();
    test_hostile();
    test_talk();
    test_own();
    test_tab();
    test_retry();
    fd_agent_free(&A);
    fd_store_close(g_s);
    printf(fails ? "%d FAILURES\n" : "ALL PASS\n", fails);
    return fails != 0;
}
