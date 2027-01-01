/* The short words of a dental office: what they stand for, which procedure code and which specialty they mean.
 *
 * A part of fd_agent.c, which includes it: not compiled by itself. */

/* Small models booked "exo" as a procedure of that name, so an implant had no pre-authorization. The program
 * knows these words, and no model has to: they are written out before it reads the request, and turned into
 * codes before anything is saved. One line is enough for a new one; the first line that fits counts.
 * brief: what is written out as full; # = only before a number, for words that are others too ("she sat down").
 * also: more names of the same, for the code. */
static const struct { const char *brief, *full, *also, *code, *field; } WORD[] = {
    { "surgical exo|surg exo|surg ext", "surgical extraction", "impacted tooth|خلع جراحي", "D7210", NULL },
    { "exo|exos|ext|exts|extn", "extraction", "extract|tooth pulled|pull a tooth|خلع|قلع", "D7140", NULL },
    { "srp|sc/rp", "scaling and root planing", "root planing|deep cleaning|تنظيف عميق", "D4341", NULL },
    { "perio maint|perio mnt", "periodontal maintenance", "", "D4910", NULL },
    { "perio surg", "periodontal surgery", "gum surgery|osseous surgery|flap surgery|جراحة اللثة", "D4260", NULL },
    { "perio chart|perio charting", "periodontal chart", "", NULL, NULL },
    { "perio", "periodontal therapy",
      "periodontics|periodontist|periodontal|gum specialist|علاج اللثة|لثة", "D4341", "periodontics" },
    { "prophy|prophys|prophies", "cleaning", "prophylaxis|teeth cleaned|تنظيف", "D1110", NULL },
    { "hyg", "hygiene", "hygiene visit", "D1110", NULL },
    { "rct|rcts", "root canal treatment",
      "root canal|حشو عصب|سحب عصب|علاج عصب|علاج جذور|علاج الجذور", "D3330", NULL },
    { "endo", "endodontic treatment", "endodontics|endodontist|endodontic", "D3330", "endodontics" },
    { "pulpo", "pulpotomy", "بتر اللب", "D3220", NULL },
    { "ssc", "stainless steel crown", "", "D2930", NULL },
    { "", "crown lengthening", "تطويل التاج", "D4249", NULL },
    { "pfm", "porcelain fused to metal crown", "", "D2750", NULL },
    { "", "implant crown", "crown on an implant|crown on implant", "D6065", NULL },
    { "crn|crwn", "crown", "تاج|لتاج|التاج|تلبيسة|تلبيس", "D2740", NULL },
    { "resto|restos", "restorative filling", "filling|restoration|restorative|حشوة|حشو", "D2391", NULL },
    { "", "veneer", "فينير|قشرة تجميلية", "D2962", NULL },
    { "", "implant", "زراعة|زرعة", "D6010", NULL },
    { "", "bridge", "جسر", "D6240", NULL },
    { "rpd", "partial denture", "طقم جزئي", "D5213", NULL },
    { "", "denture", "طقم أسنان|طقم", "D5110", NULL },
    { "bwx|bws|bitewings", "bitewing x-rays", "bitewing|bite-wing", "D0274", NULL },
    { "pano|opg", "panoramic x-ray", "panoramic|بانوراما", "D0330", NULL },
    { "fmx", "full mouth x-rays", "full mouth series", "D0210", NULL },
    { "", "fluoride", "فلورايد", "D1206", NULL },
    { "", "sealant", "", "D1351", NULL },
    { "nightguard", "night guard", "واقي ليلي", "D9944", NULL },
    { "", "whitening", "bleaching|تبييض", "D9972", NULL },
    { "", "consultation", "consult|استشارة", "D9310", NULL },
    { "loe", "limited exam", "emergency exam|toothache|ألم أسنان", "D0140", NULL },
    { "", "comprehensive exam", "new patient exam", "D0150", NULL },
    { "poe", "periodic exam", "check-up|checkup|check up|recall exam|exam|فحص|كشف", "D0120", NULL },
    { "pedo|peds", "pediatric dentistry",
      "pediatric dentist|pediatric|pedodontist|pedodontics|أسنان الأطفال", NULL, "pediatric dentistry" },
    { "ortho", "orthodontics", "orthodontist|orthodontic|braces|تقويم", NULL, "orthodontics" },
    { "omfs|oms|os|oral surg", "oral surgery",
      "oral surgeon|maxillofacial surgery|maxillofacial surgeon|جراحة الفم|جراح الفم", NULL, "oral surgery" },
    { "prosth|prostho", "prosthodontics", "prosthodontist|تركيبات", NULL, "prosthodontics" },
    { "np exam", "new patient exam", "", NULL, NULL }, { "new pt", "new patient", "", NULL, NULL },
    { "pt", "patient", "", NULL, NULL }, { "pts", "patients", "", NULL, NULL },
    { "appt|apt|appnt", "appointment", "", NULL, NULL }, { "appts|apts", "appointments", "", NULL, NULL },
    { "resched|r/s", "reschedule", "", NULL, NULL }, { "cxl|cx|cnx|canx", "cancel", "", NULL, NULL },
    { "cxld|cxled", "canceled", "", NULL, NULL }, { "n/s|noshow", "no-show", "", NULL, NULL },
    { "tmrw|tmr|tmw|tomo|2moro", "tomorrow", "", NULL, NULL }, { "2day|tdy", "today", "", NULL, NULL },
    { "yday|ystd", "yesterday", "", NULL, NULL }, { "mon", "Monday", "", NULL, NULL },
    { "tue|tues", "Tuesday", "", NULL, NULL }, { "wed#|weds", "Wednesday", "", NULL, NULL },
    { "thu|thur|thurs", "Thursday", "", NULL, NULL }, { "fri", "Friday", "", NULL, NULL },
    { "sat#", "Saturday", "", NULL, NULL }, { "sun#", "Sunday", "", NULL, NULL },
    { "ins", "insurance", "", NULL, NULL }, { "bal", "balance", "", NULL, NULL },
    { "acct", "account", "", NULL, NULL }, { "pymt|pmt", "payment", "", NULL, NULL },
    { "ph|tel", "phone", "", NULL, NULL }, { "dob", "birth date", "", NULL, NULL },
    { "tx", "treatment", "", NULL, NULL }, { "hx", "history", "", NULL, NULL },
    { "rx", "prescription", "", NULL, NULL }, { "op#|rm#", "chair", "", NULL, NULL },
    { "recd|rcvd|rec'd", "received", "", NULL, NULL }, { "carps", "anesthetic carpules", "", NULL, NULL } };
enum { WORDS = sizeof(WORD) / sizeof(WORD[0]) };

static bool letter(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || (c & 0x80); }

/* Does one of the words "a|b c" stand at p, whole? Small letters. Its length, or 0. An Arabic word may go on. */
static size_t word_at(const char *from, const char *p, const char *words, bool brief) {
    if (p > from && (letter(p[-1]) || (brief && !strchr(" \t\n(,;:\"'", p[-1])))) return 0;
    for (size_t n; *words; words += n + (words[n] == '|')) {
        n = strcspn(words, "|");
        const bool number = n > 1 && words[n - 1] == '#';
        const size_t w = n - number;
        const char *e = p + w;
        if (!w || strncmp(p, words, w) != 0) continue;
        if (!brief && (*words & 0x80)) return w;
        if (!brief && *e == 's') e++;
        if (letter(*e) || (brief && *e && !strchr(" \t\n).,;:!?\"'", *e)) || (brief && *e == '.' && letter(e[1]))) continue;
        if (number && !(*e == ' ' && e[1] >= '0' && e[1] <= '9') && strncmp(e, " at ", 4) != 0) continue;
        return w;
    }
    return 0;
}

/* Is line i in the text, in whatever words? */
static bool word_in(const char *low, size_t i) {
    for (const char *p = low; *p; p++)
        if (word_at(low, p, WORD[i].brief, true) || word_at(low, p, WORD[i].full, false) || word_at(low, p, WORD[i].also, false)) return true;
    return false;
}

/* The request with its short words written out. Those in a patient's name stay: Endo is one. So do procedures
 * when it is about things: "endo files" and "prophy paste" are in the stock under these names. What was understood
 * goes to did, for the person to see. */
static void spell_out(const char *text, const char *name, bool things, char *did, size_t cap, FdStr *out) {
    char low[1000], who[160];
    size_t n = strlen(did);
    snprintf(low, sizeof(low), "%s", text);
    snprintf(who, sizeof(who), "%s", name);
    for (char *s = low; *s; s++) if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32);
    for (char *s = who; *s; s++) if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32);
    for (const char *p = low; *p;) {
        size_t w = 0, i = 0;
        while (i < WORDS && ((things && (WORD[i].code || WORD[i].field)) || !(w = word_at(low, p, WORD[i].brief, true)))) i++;
        const char *b = p; /* "555-0142 ext 12" is no tooth */
        while (b > low && b[-1] == ' ') b--;
        if (w && strncmp(p, "ext", 3) == 0 && b > low + 3 && strspn(b - 3, "0123456789") >= 3) w = 0;
        for (const char *q = who; w && *q; q++)
            if (strncmp(q, p, w) == 0 && (q == who || !letter(q[-1])) && !letter(q[w])) w = 0;
        if (w) {
            str_add(out, WORD[i].full);
            fd_chat_sbadd(did, cap, &n, "%.*s = %s\n", (int)w, text + (p - low), WORD[i].full);
        } else str_addn(out, text + (p - low), w = 1);
        p += w;
    }
}

/* The words of a patient's name taken out of a text in small letters: Jeff Bridges needs no bridge. */
static void no_name(char *low, const char *name) {
    for (size_t n; *(name += strspn(name, " ,.")); name += n) {
        n = strcspn(name, " ,.");
        for (char *p = low; n > 2 && *p; p++)
            if ((p == low || !letter(p[-1])) && strncasecmp(p, name, n) == 0 && !letter(p[n])) memset(p, ' ', n);
    }
}

/* The code of the procedure that a text in small letters names first, "" = none; its name, or NULL. more: it names
 * another one too. The user's own D1234 goes before all. Root canals and fillings have other codes for front teeth
 * and premolars. */
static const char *code_in(const char *low, char code[8], bool *more) {
    code[0] = '\0';
    if (more) *more = false;
    for (const char *p = low; (p = strchr(p, 'd')) != NULL; p++)
        if ((p == low || !letter(p[-1])) && strspn(p + 1, "0123456789") == 4)
            return snprintf(code, 8, "D%.4s", p + 1), "that code";
    size_t first = WORDS;
    for (const char *p = low; *p;) {
        size_t w = 0, i = 0;
        for (; i < WORDS; i++)
            if (WORD[i].code && ((w = word_at(low, p, WORD[i].brief, true)) || (w = word_at(low, p, WORD[i].full, false)) ||
                                 (w = word_at(low, p, WORD[i].also, false)))) break;
        if (w && first < WORDS && i != first && more) *more = true;
        if (w && first == WORDS) first = i;
        p += w ? w : 1;
    }
    if (first == WORDS) return NULL;
    const char *t = strstr(low, "tooth "), *h = strchr(low, '#');
    const int tooth = t ? atoi(t + 6 + (t[6] == '#')) : h ? atoi(h + 1) : (t = strstr(low, "السن ")) ? atoi(t + strlen("السن ")) : 0;
    const bool front = (tooth >= 6 && tooth <= 11) || (tooth >= 22 && tooth <= 27);
    const bool pre = tooth == 4 || tooth == 5 || tooth == 12 || tooth == 13 || tooth == 20 || tooth == 21 || tooth == 28 || tooth == 29;
    snprintf(code, 8, "%s", strcmp(WORD[first].code, "D3330") == 0 ? front ? "D3310" : pre ? "D3320" : "D3330"
                            : strcmp(WORD[first].code, "D2391") == 0 && front ? "D2330" : WORD[first].code);
    return WORD[first].full;
}

/* Is a code of the kind that the text names? D27.. are crowns; D71.. and D72.. are both extractions. */
static bool code_fits(const char *low, const char *code) {
    char own[8];
    if (code_in(low, own, NULL) && strcmp(own, code) == 0) return true;
    for (size_t i = 0; i < WORDS; i++)
        if (WORD[i].code && strncmp(WORD[i].code, code, code[1] == '7' ? 2 : 3) == 0 && word_in(low, i)) return true;
    return false;
}

static void field_in(const char *low, char out[24]) { /* the specialty that a text in small letters names, "" = none */
    out[0] = '\0';
    for (size_t i = 0; i < WORDS && !out[0]; i++)
        if (WORD[i].field && word_in(low, i)) snprintf(out, 24, "%s", WORD[i].field);
}

/* "exo" -> D7140 as a procedure, "endo" -> endodontics as a specialty; "" = it stays as it is. */
static void meant(const char *key, const char *value, char out[24]) {
    char low[80];
    out[0] = '\0';
    if (snprintf(low, sizeof(low), "%s", value) >= (int)sizeof(low)) return;
    for (char *s = low; *s; s++) if (*s >= 'A' && *s <= 'Z') *s = (char)(*s + 32);
    if (strcmp(key, "procedure") == 0 || strcmp(key, "procedure_code") == 0 || strcmp(key, "code") == 0) (void)code_in(low, out, NULL);
    else if (strcmp(key, "specialty") == 0) field_in(low, out);
    if (strcmp(out, value) == 0) out[0] = '\0';
}

/* "D2740" in a result -> "D2740 crown": a small model does not know the codes. */
static void say_codes(char *out, size_t cap) {
    size_t n = strlen(out);
    for (char *p = out; (p = strchr(p, 'D')) != NULL; p++) {
        if (strspn(p + 1, "0123456789") != 4 || (p > out && letter(p[-1]))) continue;
        size_t i = 0;
        while (i < WORDS && !(WORD[i].code && strncmp(WORD[i].code, p, 5) == 0)) i++;
        p += 4;
        const size_t k = i < WORDS ? strlen(WORD[i].full) + 1 : 0;
        if (!k || n + k + 1 > cap) continue;
        memmove(p + 1 + k, p + 1, n - (size_t)(p - out));
        p[1] = ' ';
        memcpy(p + 2, WORD[i].full, k - 1);
        n += k;
        p += k;
    }
}
