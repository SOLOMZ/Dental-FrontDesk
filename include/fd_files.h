/* fd_files.h - a folder of its own for each patient, beside the database:
 *
 *   patients/
 *     1001 Doe, Jane/
 *       summary.txt    who it is, visits, treatments, bills, notes; written
 *                      anew whenever the files are looked at
 *       xrays/         an X-ray that was read under this patient comes here
 *       images/        photos
 *       documents/     letters, consents, reports
 *
 * People may put files there with any other program. The number in front is what
 * counts; the name behind it follows the patient's name.
 * The daily copy of the database does not hold these files; the second copy does.
 *
 * In an encrypted clinic (fd_vault.h) the folder is only the number, there is no
 * summary.txt, and every file is encrypted: "left.dcm.fdx". What people drop in is
 * encrypted when the page of the patient opens, or at the next start. A file that
 * is looked at lies readable in "patients/.open" until the program ends. */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

#include "fd_store.h"

typedef struct {
    char   name[256]; /* "xrays/left.dcm" */
    time_t when;
} FdFile;

/* The patient's folder, made or renamed if need be. False without a file for
 * the database, or when the disk refuses. */
bool fd_files_dir(FdStore *store, const Patient *p, char *out, size_t cap);

/* What is in it, newest first. Links and folders are left out. */
int fd_files_list(const char *dir, FdFile *f, int max);

/* Copies a file into sub ("xrays"); name gets its place as fd_files_list has
 * it. Nothing is overwritten: another file of that name gets a number. */
bool fd_files_add(const char *dir, const char *sub, const char *from, char *name, size_t cap);

/* Encrypts what still lies there readable (seal), or the other way round, for a
 * short while at a time: true = there may be more. bad counts what did not work. */
bool fd_files_turn(FdStore *store, bool seal, int *bad);
void fd_files_seal(const char *dir); /* one patient's, all of it; nothing in a clinic that is not encrypted */
void fd_files_tidy(FdStore *store); /* removes what was opened; what a viewer still holds goes next time */
void fd_files_tidy_at(const char *db); /* the same without the password */

/* The second copy, for the day this disk dies: the daily copies of the database (the
 * newest 14) and the patients' files go to the folder "frontdesk-copy" in to, a folder
 * on another disk. Only what is new or changed is copied, and patients' files are never
 * deleted there. An encrypted clinic has a "frontdesk-copy-encrypted" of its own.
 * Any thread may do it. How many files failed; -1 = there is no such folder. */
int fd_files_second(const char *db, const char *to);

/* The file itself, or a readable copy of an encrypted one. */
bool fd_files_plain(const char *path, char *out, size_t cap);

/* Shows it with the program this computer has for such files. An X-ray (.dcm,
 * .raw) becomes a picture first. What is no picture and no document, a program
 * above all, is not started: its folder opens instead. FD_OPENER = a program to
 * use for all of them. */
bool fd_files_open(const char *path);

/* A path as people paste it: without the quotes and blanks around it,
 * and without the backslashes of macOS inside. */
void fd_files_unquote(char *path);
