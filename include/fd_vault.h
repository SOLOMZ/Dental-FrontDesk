/* fd_vault.h - the clinic's database encrypted on the disk.
 *
 * SQLite3 Multiple Ciphers encrypts every page, those of the -wal file and of the
 * daily copies too, with AES-256-GCM-SIV and one random key of 256 bits: a length
 * that quantum computers do not bring within reach either. The key lies beside the
 * database in FILE.key, a small database that a password opens (Argon2id: 64 MB of
 * memory and about 0.1 s for each try). So the password can change without the
 * clinic being written anew, and the copies in "backups" open with the same one.
 *
 * Without the password there is the recovery code, which is the key itself in
 * letters. Without both nobody can read the data again, we neither.
 *
 * What it does not do: hide the data while FrontDesk is open, or from a program
 * that watches the keyboard. Files of patients: fd_files.h. */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "fd_types.h"

struct sqlite3;

enum { FD_VAULT_CODE = 71, FD_VAULT_MIN = 10 }; /* room for the code; shortest password */

/* Is this file encrypted? Not if it is empty, new, or a plain database. */
bool fd_vault_sealed(const char *file);
bool fd_vault_on(void); /* the key is at hand, that is: this clinic is encrypted */

/* Gets the key for file from its key file (or one beside it, or that of db) with the
 * password, or from the recovery code. ask: takes FD_DB_PASSWORD or asks in the
 * terminal, and leaves db with a key file of its own. */
bool fd_vault_open(const char *file, const char *db, const char *secret);
bool fd_vault_ask(const char *file, const char *db);
bool fd_vault_secret(const char *prompt, char *out, size_t cap); /* a line from the terminal, not shown; false: given up */

/* A copy that another key file opened is about to take the place of db. brought: is that so (1), and its key file lies
 * ready; 0 = nothing to do, -1 = the disk is full. swap, afterwards: it becomes db's, the one before is
 * set aside; with stamp NULL nothing came of it. */
int  fd_vault_key_brought(const char *db);
void fd_vault_key_swap(const char *db, const char *stamp);

/* sqlite3_open_v2, and the key for a file that needs it. */
int fd_vault_sqlite(const char *file, struct sqlite3 **db, int flags);

/* The open database, and the copies beside it: all or nothing for the database; err
 * may name copies that stayed as they were although it went well. No other program
 * may have it open. */
bool fd_vault_encrypt(struct sqlite3 *db, const char *password, char *err, size_t cap);
bool fd_vault_decrypt(struct sqlite3 *db, char *err, size_t cap); /* the copies stay encrypted */
int  fd_vault_rekey(struct sqlite3 *db); /* encrypts a database just opened or made */

bool fd_vault_right(const char *db, const char *password); /* is it this clinic's? */
bool fd_vault_password(const char *db, const char *password, char *err, size_t cap); /* a new one */
void fd_vault_code(char out[FD_VAULT_CODE]);
void fd_vault_copy_key(const char *db); /* into the folder of the copies */
bool fd_vault_copy_file(const char *from, const char *to); /* as it is; whole or not at all */

/* A file as an encrypted database of its own, with the same key; its date stays. seal
 * reads it back before it says yes; neither overwrites anything nor removes from. In a patient's folder it
 * keeps the patient's number, and does not open in the folder of another one. */
bool fd_vault_seal(const char *from, const char *to);
bool fd_vault_unseal(const char *from, const char *to);
bool fd_vault_same(const char *sealed, const char *plain);

/* ---- a copy to take along: FILE.fdz ----
 * The whole clinic as one small file, encrypted like a key file (Argon2id, AES-256-GCM-SIV)
 * with a key of its own, so it opens on any computer with nothing but that. It is about a
 * quarter smaller than the best zip programs make it. Nothing readable touches the disk on the way.
 * pack: from the database file, also while it is open; reads the copy back before it says yes, and
 * overwrites nothing. unpack: the clinic in memory, checked, or NULL and why. Any thread may do
 * either; packing takes about two seconds for each megabyte, opening one. */
enum { FD_PACK_KEY = 30 };
bool fd_vault_new_key(char out[FD_PACK_KEY]); /* six groups of four letters, 120 bits */
bool fd_vault_pack(const char *db, const char *to, const char *key, char *err, size_t cap);
struct sqlite3 *fd_vault_unpack(const char *from, const char *key, char *err, size_t cap);
struct sqlite3 *fd_vault_unpack_ask(const char *from, char *err, size_t cap); /* asks in the terminal */

void fd_vault_forget(void); /* for the tests */
