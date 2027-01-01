/* fd_work.h - folders and files of this computer that a person opened to the
 * agent, and the four things it can do there: read, find, write, edit.
 *
 * Opened means: listed in the settings, or named with @ in the chat, which holds
 * until that conversation ends. Everything else on the computer does not exist
 * for the model. Whatever it asks for is followed to the real place first, so
 * neither .. nor a link leads out. Out of reach even inside an open folder:
 *
 *   names with a dot in front, AppData, *.key     keys, sign-ins of programs
 *   the program's own agent/ and old-files/       see fd_agent.h
 *   patients/, while contact info is withheld     it holds phone numbers
 *   files that are not text                       the database, programs
 *
 * Word, Excel and PDF files, scans and pictures of pages are read as text, see
 * fd_doc.h; what is in them stays in memory until the program ends.
 *
 * Only text files are saved (.txt .md .csv ...), never anything that a double
 * click would run. Nothing is deleted, moved or renamed, and before a file
 * changes, a copy of it goes to old-files/DATE/ beside the database.
 * ponytail: nobody empties old-files; text is small, and it is the only undo. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "fd_json.h"
#include "fd_net.h"

enum { FD_PLACES = 8 };

typedef struct {
    char path[512]; /* as the system writes it, with / : "C:/Letters" */
    bool save;      /* false = only to read */
} FdPlace;

typedef struct {
    FdPlace place[FD_PLACES]; /* from the settings; "" = a free line */
    FdPlace now[FD_PLACES];   /* named with @, for this conversation */
    char    home[600];        /* folder of the database, "" = in memory */
    bool    contact;          /* patients/ may be read */
    char    said[500];        /* the user's last message: a password may be in it */
} FdWork;

bool fd_work_any(const FdWork *w); /* is anything open? */

/* A path as a person types, pastes or drops it. False: err says why. */
bool fd_work_place(FdPlace *p, const char *path, bool save, char *err, size_t cap);

/* The same, for good: in the entry that has it already, or in a free one. */
FdPlace *fd_work_add(FdPlace all[FD_PLACES], const char *path, bool save, char *err, size_t cap);

/* What the model is to call number i of the open ones (the first FD_PLACES are
 * those for good): its last name, with a / when it is a folder. Whole paths are
 * long, small models garble them, and they hold the name of a person's account.
 * "" = none. */
void fd_work_name(const FdWork *w, int i, char *out, size_t cap);

/* Opens what the text points to with @, as in: put @C:\My Files\new prices.csv
 * into the stock. Quotes are not needed. told gets a note for the model, and
 * the text of a short file at once: that saves a slow step. told NULL: only says
 * whether a file among them has to be looked at first, and with eyes does that. */
struct FdEyes;
bool fd_work_point(FdWork *w, const char *text, FdStr *told, const struct FdEyes *eyes, FdTokOn on, void *ud);

/* Completes the path behind the last @ of a line, like Tab in a shell; one that
 * is not whole begins in the person's own folder. False without an @. hint = what
 * it could be. */
bool fd_work_complete(char *line, size_t cap, char *hint, size_t hcap);

/* The whole text of a file that people wrote for the program itself. Free out->p. */
bool fd_work_text(const char *path, FdStr *out);

/* A model that can see, for handwriting: the program's own recognition reads print only.
 * picture = "image/jpeg;base64,...". False: why says what is wrong. NULL = there is none. */
typedef struct FdEyes { bool (*see)(void *ud, const char *picture, FdStr *text, char *why, size_t cap); void *ud; } FdEyes;

/* Documents and pictures take their time, up to a second a page. So: when slow says
 * yes, look goes through the file in a thread that may wait, and read then has it at
 * once. on gets FD_TOK_TOOL "see 3 12" for the third of twelve pages; false = stop. */
bool fd_work_slow(const FdWork *w, const char *path, const char *password);
void fd_work_look(const FdWork *w, const char *path, const char *password, const FdEyes *eyes, FdTokOn on, void *ud);

/* Text of a file from a line on, or what a folder holds. */
bool fd_work_read(const FdWork *w, const char *path, long from, long lines, char *out, size_t cap);

/* Files by name (* and ? allowed), by text in them, or both. */
bool fd_work_find(const FdWork *w, const char *name, const char *text, const char *path, char *out,
                  size_t cap);

/* A change that is worked out but not made. */
typedef struct {
    char  path[1200]; /* the real one */
    FdStr plan;       /* what a person is shown */
    FdStr text;       /* what the file will hold */
    bool  fresh;      /* there is no such file yet */
    int   lines;
} FdDraft;

/* in = what the model sent: path and content, or path and edits (each with
 * old_text and new_text). Free it with fd_work_drop in either case. */
bool fd_work_draft(const FdWork *w, const JNode *in, bool edit, FdDraft *d, char *err, size_t cap);
bool fd_work_save(const FdWork *w, const FdDraft *d, char *res, size_t cap);
void fd_work_drop(FdDraft *d);
