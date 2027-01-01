/* test_send.c - what goes out of the clinic: text messages, questions to insurers;
 * and the parts of the second step of a sign-in. */
#include "fd_send.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "fd_clinic.h"
#include "fd_net.h"
#include "fd_qr.h"
#include "fake_server.h"

#define LAST "build/run/send.txt"
#define QR_SUM 0xf5b447bdu

static int g_bad;

static void ok(bool good, const char *what) {
    printf("%s %s\n", good ? "ok  " : "FAIL", what);
    g_bad += !good;
}

/* Is that in the last request? */
static bool asked(const char *want) {
    static char b[16384];
    FILE *f = fopen(LAST, "rb");
    const size_t n = f ? fread(b, 1, sizeof(b) - 1, f) : 0;
    if (f) fclose(f);
    b[n] = '\0';
    return strstr(b, want) != NULL;
}

static void phones(void) {
    static const struct { const char *in, *cc, *out; } P[] = {
        { "+20 100 555 0199", "", "+201005550199" }, { "0100 555 0199", "20", "+201005550199" },
        { "00201005550199", "1", "+201005550199" }, { "201005550199", "20", "+201005550199" },
        { "(415) 555-0101", "1", "+14155550101" }, { "1 415 555 0101", "1", "+14155550101" },
        { "٠١٠٠٥٥٥٠١٩٩", "20", "+201005550199" }, { "050 123 4567", "966", "+966501234567" },
        { "555-0101", "1", "" }, { "415 555 0101", "", "" }, { "+1 415 555 0101 ext 5", "1", "" }, { "", "1", "" },
        { "+", "1", "" }, { "+0100", "20", "" }, { "123456789012345678901234567890", "1", "" }, { "+14155550101&To=+1900", "1", "" },
    };
    bool good = true;
    for (size_t i = 0; i < sizeof(P) / sizeof(P[0]); i++) {
        char got[20];
        const bool yes = fd_phone(P[i].in, P[i].cc, got);
        if (yes != (P[i].out[0] != '\0') || strcmp(got, P[i].out) != 0) printf("  %s -> %s\n", P[i].in, got), good = false;
    }
    ok(good, "phone numbers as people write them, and none out of what is no number");
    ok(fd_npi_ok("1999999984") && fd_npi_ok("1234567893") && !fd_npi_ok("1234567890") && !fd_npi_ok("199999998") &&
       !fd_npi_ok("3999999984") && !fd_npi_ok("19999999a4"), "the last digit of an NPI checks the rest");
}

static void texts(void) {
    FdSms s = { .sid = "AC1", .key = "tok\"en", .from = "+14155550100", .cc = "20" };
    char url[100], res[300];
    static const char OK[] = "HTTP/1.1 201 Created\r\nConnection: close\r\n\r\n{\"sid\":\"SM77\",\"status\":\"queued\",\"error_code\":null}";
    static const char STOP[] = "HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\n"
                               "{\"code\":21610,\"message\":\"Attempt to send to unsubscribed recipient\",\"status\":400}";
    static const char *const A[] = { OK, STOP, "HTTP/1.1 500 Oops\r\nConnection: close\r\n\r\n{}",
                                     "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n<html>hotel wifi</html>",
                                     "HTTP/1.1 201 Created\r\nContent-Length: 900\r\nConnection: close\r\n\r\n{\"sid\":" };
    const pid_t p = serve(A, 5, false, LAST, url, sizeof(url));
    url[strcspn(url + 8, "/") + 8] = '\0';
    snprintf(s.url, sizeof(s.url), "%s", url);
    ok(fd_sms_send(&s, "+201005550199", "Hi & bye=1+1 \"%\" موعدك\n--data x", res, sizeof(res)) == FD_SENT &&
       strcmp(res, "SM77") == 0, "a text message goes out");
    ok(asked("POST /Accounts/AC1/Messages.json ") && asked("To=%2B201005550199&From=%2B14155550100&Body=Hi") && asked("%26") && asked("bye%3D1%2B1") && asked("%22%25%22") &&
       asked("Authorization: Basic QUMxOnRvayJlbg==") && !asked("\n--data x"), "just as written, to the right number, with the key");
    snprintf(s.from, sizeof(s.from), "MG5");
    snprintf(s.key, sizeof(s.key), "SK2:secret");
    ok(fd_sms_send(&s, "+201005550199", "a", res, sizeof(res)) == FD_NOT_SENT && fd_sms_stopped(res) &&
       strstr(res, "unsubscribed") && asked("MessagingServiceSid=MG5") && asked("Basic U0syOnNlY3JldA=="), "who has said STOP is told apart");
    ok(fd_sms_send(&s, "+201005550199", "a", res, sizeof(res)) == FD_MAYBE && !fd_sms_stopped(res), "a server that stumbles may have sent it");
    ok(fd_sms_send(&s, "+201005550199", "a", res, sizeof(res)) == FD_MAYBE, "a page of somebody else is no yes");
    ok(fd_sms_send(&s, "+201005550199", "a", res, sizeof(res)) == FD_MAYBE, "nor half an answer");
    waitpid(p, NULL, 0);
    ok(fd_sms_send(&s, "+201005550199", "a", res, sizeof(res)) == FD_NOT_SENT && strstr(res, "cannot connect"), "nobody there: not sent");
    snprintf(s.url, sizeof(s.url), "http://example.com");
    ok(fd_sms_send(&s, "+201005550199", "a", res, sizeof(res)) == FD_NOT_SENT && strstr(res, "not encrypted"), "never without encryption");
    snprintf(s.key, sizeof(s.key), "a\nurl=x");
    ok(fd_sms_send(&s, "+201005550199", "a", res, sizeof(res)) == FD_NOT_SENT && strstr(res, "cannot be in it"), "a key with a line break is none");
}

/* 106 letters of ISA, then rows. */
#define ISA "ISA*00*          *00*          *ZZ*STEDI          *ZZ*CLINIC         *261229*1200*^*00501*000000001*0*P*:~"

static void answers(void) {
    FdCover c;
    char why[200];
    ok(strlen(ISA) == 106 &&
       fd_x12_read(ISA "GS*HB~ST*271*1~EB*1*IND*30**PPO~EB*C*IND*30***23*100~EB*C*IND*35***29*25*****Y~EB*C*IND*35***29*75*****N~"
                   "EB*F*IND*35***23*2000*****Y~EB*F*IND*35***29*1250.5*****Y~EB*F*FAM*35***29*9~EB*F*IND*38***29*400*****Y~SE*1~", &c) &&
       c.active == 1 && c.left_max == 125050 && c.left_ded == 2500, "X12: what is left in the network, not the year's total or the family's");
    ok(fd_x12_read(ISA "EB*6*IND*35~", &c) && c.active == 0 && c.left_max == -1, "X12: not active");
    ok(fd_x12_read(ISA "EB*1*IND*30~\nEB*I*IND*35~", &c) && c.active == 0, "X12: a good plan without dental cover is none");
    ok(fd_x12_read(ISA "EB*6*IND*30~EB*1*IND*23^35^24~", &c) && c.active == 1, "X12: several services in one row");
    ok(!fd_x12_read(ISA "AAA*N**72*C~", &c) && !fd_x12_read("EB*1", &c) && !fd_x12_read("", &c) && !fd_x12_read(ISA, &c) &&
       !fd_x12_read(ISA "EB", &c) && c.active == -1, "X12: an error is no answer");
    static const char F[] = "{\"resourceType\":\"Bundle\",\"entry\":[{\"resource\":{\"resourceType\":\"MessageHeader\"}},{\"resource\":"
        "{\"resourceType\":\"CoverageEligibilityResponse\",\"outcome\":\"complete\",\"insurance\":[{\"inforce\":true,\"item\":[{\"network\":"
        "{\"coding\":[{\"code\":\"in\"}]},\"unit\":{\"coding\":[{\"code\":\"individual\"}]},\"benefit\":[{\"type\":{\"coding\":[{\"code\":"
        "\"benefit\"}]},\"allowedMoney\":{\"value\":2000,\"currency\":\"SAR\"},\"usedMoney\":{\"value\":300.25}},{\"type\":{\"coding\":"
        "[{\"code\":\"deductible\"}]},\"allowedMoney\":{\"value\":50},\"usedMoney\":{\"value\":60}}]}]}]}}]}";
    ok(fd_fhir_read(F, &c, why, sizeof(why)) && c.active == 1 && c.left_max == 169975 && c.left_ded == 0, "FHIR: allowed less used, never below 0");
    ok(!fd_fhir_read("{\"resourceType\":\"OperationOutcome\",\"issue\":[{\"diagnostics\":\"member unknown\"}]}", &c, why, sizeof(why)) &&
       strcmp(why, "member unknown") == 0, "FHIR: a refusal with its reason");
    ok(!fd_fhir_read("", &c, why, sizeof(why)) && !fd_fhir_read("[[[", &c, why, sizeof(why)) && !fd_fhir_read("{\"insurance\":7}", &c, why, sizeof(why)),
       "FHIR: nonsense is no answer");
    #define ITEM(kind, more, sum) "{\"category\":{\"coding\":[{\"code\":\"" kind "\"}]}," more "\"benefit\":[{\"type\":{\"coding\":" \
        "[{\"code\":\"benefit\"}]},\"allowedMoney\":{\"value\":" sum "}}]}"
    #define ANSWER(status, outcome, items) "{\"resourceType\":\"CoverageEligibilityResponse\",\"status\":\"" status "\",\"outcome\":\"" \
        outcome "\",\"insurance\":[{\"inforce\":true,\"item\":[" items "]}]}"
    ok(fd_fhir_read(ANSWER("active", "complete", ITEM("38", "", "9") "," ITEM("30", "", "5000") "," ITEM("35", "", "1000") "," ITEM("30", "", "7")),
                    &c, why, sizeof(why)) && c.active == 1 && c.left_max == 100000, "FHIR: dental cover before the whole plan, never another one");
    ok(fd_fhir_read(ANSWER("active", "complete", ITEM("35", "\"excluded\":true,", "0")), &c, why, sizeof(why)) && c.active == 0 && c.left_max == -1,
       "FHIR: a good plan without dental cover is none");
    ok(!fd_fhir_read(ANSWER("cancelled", "complete", ITEM("35", "", "1")), &c, why, sizeof(why)) && c.left_max == -1 &&
       !fd_fhir_read(ANSWER("active", "queued", ITEM("35", "", "1")), &c, why, sizeof(why)) && c.active == -1, "FHIR: withdrawn or still waiting is no answer");
    #undef ITEM
    #undef ANSWER
}

static void insurers(void) {
    FdIns i = { .key = "k1", .npi = "1999999984" };
    FdAsk a = { .payer = "AMTAS00425", .member = "007", .dob = "1985-06-07" };
    FdCover c;
    char url[100], res[300];
    fd_ask_name("Dent, Falcon", &a);
    static const char *const A[] = { "HTTP/1.1 401 No\r\nConnection: close\r\n\r\n{\"message\":\"Unauthorized\"}",
        "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"id\":\"x\",\"x12\":\"" ISA "EB*1*IND*35~EB*F*IND*35***29*900~\"}",
        "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"errors\":[{\"code\":\"75\",\"description\":\"Subscriber not found\"}],\"x12\":\"" ISA "AAA*N~\"}",
        "HTTP/1.1 200 OK\r\nConnection: close\r\n\r\n{\"resourceType\":\"CoverageEligibilityResponse\",\"insurance\":[{\"inforce\":false}]}" };
    const pid_t p = serve(A, 4, false, LAST, url, sizeof(url));
    snprintf(i.url, sizeof(i.url), "%s", url);
    (void)!system("mkdir -p build/run/rc && echo 'user-agent = planted' > build/run/rc/.curlrc");
    setenv("CURL_HOME", "build/run/rc", 1);
    ok(fd_ins_ask(&i, &a, &c, res, sizeof(res)) == FD_SENT && c.active == 1 && c.left_max == 90000 && asked("Authorization: k1\r"),
       "an insurer answers; the key in either of its two forms");
    ok(!asked("planted"), "a .curlrc on this computer has no say");
    unsetenv("CURL_HOME");
    ok(asked("{\"payerId\":\"AMTAS00425\",\"provider\":{\"npi\":\"1999999984\"}") && asked("\"value\":\"35\"") &&
       asked("\"memberId\":\"007\",\"dateOfBirth\":\"1985-06-07\",\"name\":{\"person\":{\"firstName\":\"Falcon\",\"lastName\":\"Dent\"}}"),
       "asked about dental cover, with nothing but what is needed");
    ok(fd_ins_ask(&i, &a, &c, res, sizeof(res)) == FD_NOT_SENT && strcmp(res, "Subscriber not found") == 0, "its reason is passed on");
    i.fhir = true;
    fd_ask_name("Mona Aly Hassan", &a);
    ok(fd_ins_ask(&i, &a, &c, res, sizeof(res)) == FD_SENT && c.active == 0 && asked("/CoverageEligibilityRequest/$submit ") &&
       asked("Bearer k1") && asked("\"code\":\"35\"") && asked("\"family\":\"Hassan\",\"given\":[\"Mona Aly\"]"), "the same by FHIR");
    waitpid(p, NULL, 0);
    fd_offline_at("build/run/send.db");
    ok(fd_offline_set(true), "disconnected");
    snprintf(i.url, sizeof(i.url), "https://example.com");
    ok(fd_ins_ask(&i, &a, &c, res, sizeof(res)) == FD_NOT_SENT, "Ctrl+X holds here too");
    fd_offline_set(false);
}

static void second_step(void) {
    static const char KEY[] = "GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ"; /* RFC 6238, appendix B, last six digits */
    ok(fd_totp_step(KEY, "287082", 59) == 1 && fd_totp_step(KEY, "081804", 1111111109) && fd_totp_step(KEY, "005924", 1234567890) &&
       fd_totp_step(KEY, "279037", 2000000000) && fd_totp_step(KEY, "353130", 20000000000), "the codes of the standard");
    ok(fd_totp_step(KEY, "287082", 59 + 30) == 1 && !fd_totp_step(KEY, "287082", 59 + 61) && !fd_totp_step(KEY, "28708", 59) &&
       !fd_totp_step(KEY, "", 59) && !fd_totp_step("", "287082", 59), "half a minute late is allowed, more is not");
    FdStore *s = fd_store_sqlite_open(":memory:");
    char err[200] = "", key[FD_TOTP_KEY], k2[FD_TOTP_KEY], code[8];
    ok(s && fd_staff_set(s, "JD", "1234", err, sizeof(err)) == FD_OK && !fd_staff_second(s, "JD") && fd_totp_key(s, key) &&
       fd_totp_key(s, k2) && strcmp(key, k2) != 0 && strlen(key) == 32, "a new key each time");
    ok(fd_staff_phone(s, "JD", key, "000000", err, sizeof(err)) != FD_OK || fd_totp_step(key, "000000", time(NULL)), "no phone without its digits");
    const int64_t now = time(NULL);
    ok(fd_totp(key, now / 30, code) && fd_staff_phone(s, "JD", key, code, err, sizeof(err)) == FD_OK && fd_staff_second(s, "JD") && !fd_staff_code(s, "JD", code) &&
       !fd_staff_code(s, "XX", code), "the digits that set it up do not open it again");
    ok(fd_totp(key, now / 30 + 1, code) && fd_staff_code(s, "JD", code) && !fd_staff_code(s, "JD", code), "each code opens once");
    ok(fd_staff_set(s, "JD", "4321", err, sizeof(err)) == FD_OK && !fd_staff_second(s, "JD"), "a new PIN takes the phone off");
    fd_store_close(s);

    uint8_t qr[FD_QR][FD_QR];
    uint32_t sum = 2166136261u; /* the picture that OpenCV has read back to this very text */
    ok(fd_qr("otpauth://totp/FrontDesk:JD?secret=GEZDGNBVGY3TQOJQGEZDGNBVGY3TQOJQ", qr), "a QR code");
    for (int i = 0; i < FD_QR * FD_QR; i++) sum = (sum ^ qr[i / FD_QR][i % FD_QR]) * 16777619u;
    if (sum != QR_SUM) printf("  its sum is 0x%08xu\n", sum);
    ok(sum == QR_SUM && !fd_qr("0123456789012345678901234567890123456789012345678901234567890123456789012345678", qr), "the one that phones read");
}

int test_send(void);
int test_send(void) {
    setenv("no_proxy", "127.0.0.1", 1);
    phones();
    texts();
    answers();
    insurers();
    second_step();
    printf(g_bad ? "%d FAILED\n" : "ALL PASS\n", g_bad);
    return g_bad != 0;
}
