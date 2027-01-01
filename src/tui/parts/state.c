/* Everything the screens share: colours and themes, the records on the screen, the state of the
 * agent, of dictation and of the keyboard.
 *
 * A part of fd_tui.c, which includes it: not compiled by itself. */

/* ------------------------------ palette ------------------------------- */
/* What the screens are drawn with, and what the companion wears. Both can be chosen; text keeps
 * 4.5:1 contrast on all three grounds whatever that is (pal_bad), else nobody could undo it. */
enum { C_BG, C_RAISED, C_SEL, C_TEXT, C_DIM, C_ACCENT, C_WARN, C_DANGER, C_OK, C_LINE, C_COUNT };
enum { B_HAIR, B_TOP, B_TROUSERS, B_SKIN, B_BAND, B_COUNT };
enum { PRESETS = 5 };
static struct {
    const char *key;             /* the setting that holds them, "RRGGBB RRGGBB ..." */
    int         n;
    uint32_t    now[C_COUNT];
    const char *name[PRESETS];
    uint32_t    set[PRESETS + 1][C_COUNT]; /* the last: what somebody has mixed */
    bool        own;                       /* there is one */
} g_pal[2] = {
    { "ui_colors", C_COUNT,
      { FD_ASCII_BG, 0x1C2530, 0x1F3B55, 0xE6EDF3, 0xA9B5C1, 0x6CC4F5, 0xF2B65C, 0xFF8A80, 0x74D494, 0x445261 },
      { N_("Dark"), N_("Light"), N_("High contrast"), N_("Warm"), N_("Forest") },
      { { FD_ASCII_BG, 0x1C2530, 0x1F3B55, 0xE6EDF3, 0xA9B5C1, 0x6CC4F5, 0xF2B65C, 0xFF8A80, 0x74D494, 0x445261 },
        { 0xFAFBFC, 0xE9EEF3, 0xCFE3F5, 0x16202A, 0x3F4D5A, 0x00568F, 0x7A4500, 0xA3161B, 0x0B5E32, 0x9AA8B5 },
        { 0x000000, 0x1A1A1A, 0x00305E, 0xFFFFFF, 0xE0E0E0, 0x7FE0FF, 0xFFD75F, 0xFFA8A0, 0x8CFFB0, 0x9A9A9A },
        { 0x1D1815, 0x2B231E, 0x4A3426, 0xF3E9DF, 0xC6B5A5, 0xF0B072, 0xF5CB5C, 0xFF9C8C, 0xA5D28A, 0x5E5047 },
        { 0x101A16, 0x1A2822, 0x1F4636, 0xE4F0E9, 0xA8BFB3, 0x7FD8B0, 0xEBC266, 0xFF9489, 0x9BDB7D, 0x40584D } }, false },
    { "buddy_colors", B_COUNT, { 0x24262C, 0x2A2C33, 0x2A2C33, 0xF4F3F0, 0x3A3D45 },
      { N_("Original"), N_("Teal scrubs"), N_("Navy scrubs"), N_("Rose scrubs"), N_("White coat") },
      { { 0x24262C, 0x2A2C33, 0x2A2C33, 0xF4F3F0, 0x3A3D45 }, { 0x3B2A20, 0x1F6F6B, 0x1F6F6B, 0xF1D3BC, 0x12403E },
        { 0x1C1A1E, 0x24407A, 0x24407A, 0xC98F68, 0x14264A }, { 0x6E3B24, 0xA8506E, 0x7A3A50, 0xF6DCCB, 0x54283A },
        { 0x2A2320, 0xE4E8EC, 0x39506B, 0xE0B08C, 0x6B7A8A } }, false } };
static bool g_buddy_chat = true, g_buddy_moves = true; /* she stands beside the agent; she moves */
static char g_buddy_name[24];
static bool g_custom; /* the Companion tab: what she wears is being chosen */

#define UI(c)          (0xFF000000u | g_pal[0].now[c])
#define FG_DEFAULT     UI(C_TEXT)
#define BG_DEFAULT     UI(C_BG)     /* companion blends in */
#define COL_HEADER_BG  UI(C_RAISED) /* raised: tab bar, chips, key caps */
#define COL_SEL_BG     UI(C_SEL)
#define COL_LINE       UI(C_LINE)
#define COL_ACCENT     UI(C_ACCENT)
#define COL_WARN_FG    UI(C_WARN)
#define COL_DANGER_FG  UI(C_DANGER)
#define COL_OK_FG      UI(C_OK)
#define COL_DIM_FG     UI(C_DIM)
#define COL_TEXT_FG    FG_DEFAULT

#define ATTR_BOLD 0x0001u
#define ATTR_DIM  0x0002u

enum { MIN_ROWS = 24, MIN_COLS = 80 };

/* --------------------------- data cache ------------------------------- */
#define MAX_APPTS 256
#define MAX_EXC   128
#define MAX_REFS  256
#define MAX_JOBS  256
#define MAX_STOCK 1000

#define CHAT_MAX_MSGS 48 /* transcript messages retained in the chat tab */

typedef struct {
    FdStore *store;

    Appointment appts[MAX_APPTS];
    size_t      appt_count;
    Patient     patients[MAX_APPTS];
    size_t      patient_count;
    FdExceptionItem excs[MAX_EXC];
    size_t      exc_count;
    Referral    refs[MAX_REFS];
    size_t      ref_count;
    OutboxJob   jobs[MAX_JOBS];
    size_t      job_count;

    FdStockItem stock[MAX_STOCK];
    size_t      stock_count;
    char        stock_sel[64];    /* chosen item: its place moves with its level */
    char        provs[2048];      /* the providers, as fd_store_rows gives them */

    bool        filter_on;        /* the / filter of the list on screen    */
    char        filter_buf[64];

    int64_t     now_utc;
    fd_utc_t    day0, day1;       /* the day on the board, clinic midnights */
    int         day_off;          /* that day, 0 = today                   */
    int64_t     lock_ms;          /* idle time before the screen locks     */
    bool        read_failed;      /* what is on screen may be out of date  */

    /* the calendar: six weeks, from the Sunday on or before the 1st */
    struct { uint8_t dom; bool in; uint16_t visits, minutes; } cal[42];
    int         cal_sel;          /* the chosen day's place in it          */
    bool        cal_rooms;        /* Enter: that day, one column a room    */

    /* clinical engine bridge (fd_clinical) - F6 Diagnosis view */
    FdDiagnosis  diag;          /* last completed run                     */
    bool         diag_valid;    /* a completed run exists                 */
    bool         diag_running;  /* engine child in flight                 */
    size_t       diag_sel;      /* selected finding index                 */
    fd_id_t      diag_patient;  /* patient association (audit / handoff)  */
    char         img_path[256]; /* radiograph path (DICOM or 16-bit raw)  */
    char         diag_path[1200];/* the one that is being read             */
    bool         img_edit;      /* image-path editing mode                */

    /* LLM chat tab (F7): async conversation. The LLM transport runs in a
     * worker thread (see g_chat_* below) so the poll loop never blocks. */
    struct { char who, *content; } msgs[CHAT_MAX_MSGS]; /* see chat_push_msg */
    size_t       msg_count;
    size_t       chat_scroll;   /* 0 = latest message pinned to bottom    */
    char         chat_input[FCHAT_MSG_CAP]; /* line being composed        */
    bool         chat_edit;     /* composing-input mode                   */
} TuiData;

static TuiData g_data;
static TuiApp  g_app;
static int     g_sig_pipe_wr = -1;
static struct termios g_saved_termios;
static bool    g_raw_active = false;

/* ---- LLM agent (F7) --------------------------------------------------
 * The worker thread only runs fd_chat_llm_complete (fork+exec curl) on
 * g_agent.body; the agent, its tools and SQLite stay on the main thread.
 * One request at a time: while g_chat_busy nothing may touch g_agent. */
static FdAgent     g_agent;
static char        g_chat_resp[FCHAT_REPLY_CAP];     /* raw response body  */
static char        g_chat_err[512];
static bool        g_chat_busy;
static atomic_bool g_chat_done;
static pthread_t   g_chat_thread;
static atomic_bool g_chat_stop;                      /* a person pressed Esc */
static int64_t     g_chat_t0;                        /* when the request left */

/* What the model is writing at this moment: the worker adds, the screen reads.
 * A byte in g_wake wakes the main loop, 30 times a second at most. */
#define LIVE_MAX (256u * 1024u)
static pthread_mutex_t g_live_mx = PTHREAD_MUTEX_INITIALIZER;
static FdStr       g_live_think, g_live_text;
static char        g_live_tool[48];
static int64_t     g_think_ms;                       /* 0 = still thinking   */
static int         g_wake[2] = { -1, -1 };
static FdStr       g_trace;      /* thoughts and lookups of the present turn */
static bool        g_thoughts = true;                /* T shows, hides them  */

/* ---- dictation: the program fd_voice, see fd_voice.h ---- */
typedef enum { V_OFF = 0, V_START, V_REC, V_FINISH } VoiceState;
static struct {
    pid_t   pid;            /* 0 = not running */
    int     to, from;
    VoiceState state;
    int     skip;           /* cancelled ones whose last line is still to come */
    int     level;
    bool    held;           /* it waits until the agent's model is out of memory */
    long    room;           /* MB free beside a loaded speech model; 0 = unknown */
    bool    card;           /* and those are a graphics card's */
    int64_t t0;             /* since when it listens */
    char    part[FD_VOICE_LINE];
    char    line[FD_VOICE_LINE];
    size_t  n;
} g_voice = { .to = -1, .from = -1 };
static char g_voice_using[200];                      /* what fd_voice chose  */
static bool g_preload;      /* off for --smoke and --bench: no model for those */
static FdAsciiMood g_mood = FD_MOOD_IDLE;
static int64_t     g_mood_until;                     /* 0 = until changed  */

/* [o] settings form: a draft, applied on save. */
enum { CF_PROVIDER, CF_URL, CF_MODEL, CF_KEY, CF_OPTS, CF_THINK, CF_EFFORT, CF_ASK, CF_CONTACT,
       CF_NET, CF_CACHE, CF_VOICE, CF_VFILE, CF_VURL, CF_VMODEL, CF_VKEY, CF_FIELDS };
static FdAgentCfg  g_cf;
static int         g_cf_field;
static bool        g_cf_fresh;  /* next typed char replaces the field */
static char        g_cf_model[64][256]; /* the model files of this computer */
static int         g_cf_models;         /* -1 = not looked for yet */
static int         g_opt;               /* the chosen line of the model options */

/* F9 periodontal chart. */
static FdPerioChart g_pc;
static fd_id_t      g_pc_pat;
static int          g_pc_tooth = 1, g_pc_col; /* universal no.; column 0-2 */
static bool         g_pc_lingual;

/* An Arabic screen is turned over as a whole; pictures and the tooth chart are
 * not: they are drawn with this on, and turned back by unturn(). */
static bool        g_ltr;
static bool        g_term_bidi; /* the terminal orders right-to-left text itself */

static FdClinicalEngine *g_eng = NULL;   /* radiograph engine child         */
static FdAsciiEngine    *g_ascii = NULL; /* F8 companion (lazy)              */

/* Keys: bytes as they are, the rest numbered from 256. */
enum { K_UP = 256, K_DOWN, K_RIGHT, K_LEFT, K_PGUP, K_PGDN, K_HOME, K_END,
       K_BTAB, K_F1 /* .. K_F1 + 11 */, K_ESC = 27 };

/* Escape-sequence state machine: survives sequences that arrive split
 * across reads (Windows consoles deliver keys byte-by-byte), and covers
 * both CSI (ESC [ ... final) and SS3 (ESC O P..S = F1..F4) encodings so
 * F2 can never leak a literal 'Q' into the quit handler. */
typedef enum { KS_NORMAL, KS_ESC, KS_CSI, KS_SS3, KS_LINUX } KeySeqState;
static KeySeqState g_ks = KS_NORMAL;
static char        g_csi[16];
static size_t      g_csi_n = 0;
