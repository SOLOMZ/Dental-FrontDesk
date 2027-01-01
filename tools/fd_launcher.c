/* fd_launcher.c - native Win32 self-extracting launcher for the unified
 * single-file bundle (fd_unified.exe).
 *
 * Build:  ucrt64 mingw gcc -static -O2 -o fd_launcher.exe fd_launcher.c
 *         (static => zero runtime dependencies, unlike the cygwin-ABI client)
 * Pack:   tools/make_bundle.py appends the payload container to this exe.
 *
 * Container layout (appended to the launcher image):
 *   [entry blob]  repeated: u32 name_len, name bytes ('/' separated),
 *                 u64 size, u64 packed_size, the data packed with LZMS
 *                 (the Compression API that is part of Windows)
 *   [footer]      u32 magic 0x32424446 ('FDB2' LE), u32 entry_count,
 *                 u64 blob_offset   (16 bytes, last bytes of the file, or
 *                 the last before the signature when the file is signed)
 *
 * On run: extracts every entry whose target is missing or different
 * into %LOCALAPPDATA%\fd-unified, then spawns
 * fd_tui.exe from there with the caller's arguments and working directory. The
 * client finds its assets beside itself. The clinic's data is frontdesk.db in
 * that folder, unless the caller names another file with --db.
 *
 * The file is large, so it is compared once: unpacked.txt there remembers which
 * bundle has been unpacked. The next start then reads a few KB and unpacks nothing.
 */
#include <windows.h>
#include <compressapi.h>
#include <shlobj.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define BUNDLE_MAGIC 0x32424446u /* 'FDB2' little-endian */
#define FOOTER_SIZE 16
#define RUNTIME_DIR "fd-unified"

/* People start this from their downloads, where anything can lie beside it. Windows reads here,
 * before a line of ours runs, that our DLLs come from System32 and from nowhere else.
 * tools/make_bundle.py refuses a launcher in which the linker has left this out. */
const IMAGE_LOAD_CONFIG_DIRECTORY64 _load_config_used __attribute__((used)) = {
    .Size = sizeof(IMAGE_LOAD_CONFIG_DIRECTORY64), .DependentLoadFlags = LOAD_LIBRARY_SEARCH_SYSTEM32 };

static void *xmalloc(size_t n) {
    void *p = malloc(n);
    if (!p) {
        fprintf(stderr, "[unified] out of memory\n");
        exit(9001);
    }
    return p;
}

typedef unsigned long long u64;

static u64 le(const unsigned char *p, int n) {
    u64 v = 0;
    while (n-- > 0) v = v << 8 | p[n];
    return v;
}

static int read_at(FILE *f, u64 off, void *to, size_t n) {
    return _fseeki64(f, (long long)off, SEEK_SET) == 0 && fread(to, 1, n, f) == n;
}

/* An entry as it was before it was packed; NULL when the bundle is damaged. */
static unsigned char *unpack(FILE *self, u64 off, u64 packed, u64 size) {
    DECOMPRESSOR_HANDLE h = NULL;
    SIZE_T n = 0;
    unsigned char *in = xmalloc((size_t)packed + 1), *out = xmalloc((size_t)size + 1);
    const int ok = read_at(self, off, in, (size_t)packed) &&
                   CreateDecompressor(COMPRESS_ALGORITHM_LZMS, NULL, &h) &&
                   Decompress(h, in, (SIZE_T)packed, out, (SIZE_T)size, &n) && n == size;
    if (h) CloseDecompressor(h);
    free(in);
    if (ok) return out;
    free(out);
    return NULL;
}

/* True when the file holds exactly these bytes. Size alone is not enough: a
 * rebuilt exe is often the same size as the one it replaces. */
static int same_file(const char *path, const unsigned char *data, u64 size) {
    static unsigned char a[1 << 16];
    FILE *f = fopen(path, "rb");
    int same = f != NULL;
    for (u64 at = 0; same && at < size; at += sizeof(a)) {
        const size_t n = size - at < sizeof(a) ? (size_t)(size - at) : sizeof(a);
        same = fread(a, 1, n, f) == n && memcmp(a, data + at, n) == 0;
    }
    if (f) fclose(f);
    return same;
}

static int copy_out(const char *path, const unsigned char *data, u64 size) {
    FILE *f = fopen(path, "wb");
    const int ok = f && fwrite(data, 1, (size_t)size, f) == size;
    return f && fclose(f) == 0 && ok; /* a full disk may show only now */
}

int main(int argc, char **argv) {
    (void)argc;
    (void)argv;
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32); /* the same for what Windows loads later on */

    char me[MAX_PATH];
    WIN32_FILE_ATTRIBUTE_DATA fad;
    const DWORD ml = GetModuleFileNameA(NULL, me, sizeof(me));
    FILE *self = ml && ml < sizeof(me) ? fopen(me, "rb") : NULL;
    if (!self || !GetFileAttributesExA(me, GetFileExInfoStandard, &fad)) {
        fprintf(stderr, "[unified] cannot read own executable\n");
        return 9002;
    }
    const u64 self_size = (u64)fad.nFileSizeHigh << 32 | fad.nFileSizeLow;
    char which[80]; /* this bundle and no other */
    snprintf(which, sizeof(which), "%llu %08lx%08lx\n", self_size, fad.ftLastWriteTime.dwHighDateTime,
             fad.ftLastWriteTime.dwLowDateTime);

    /* --- parse footer: signing adds the signature behind it and notes in our header where that begins --- */
    const unsigned char *image = (const unsigned char *)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS64 *nt = (const void *)(image + ((const IMAGE_DOS_HEADER *)image)->e_lfanew);
    const DWORD signature = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_SECURITY].VirtualAddress;
    const u64 bundle_size = signature ? signature : self_size;
    unsigned char foot[FOOTER_SIZE];
    if (bundle_size < FOOTER_SIZE || !read_at(self, bundle_size - FOOTER_SIZE, foot, FOOTER_SIZE) ||
        le(foot, 4) != BUNDLE_MAGIC) {
        fprintf(stderr,
                "[unified] bad bundle magic - was this exe packed by "
                "tools/make_bundle.py?\n");
        return 9003;
    }
    const u64 count = le(foot + 4, 4), end = bundle_size - FOOTER_SIZE;
    u64 at = le(foot + 8, 8);
    if (at > end || count == 0 || count > 64) {
        fprintf(stderr, "[unified] corrupt bundle footer\n");
        return 9003;
    }

    /* --- the program's folder, which also holds the clinic's data: always the
     * same one, because in another the clinic would look empty --- */
    char home[MAX_PATH] = "", base[240];
    const char *lap = getenv("LOCALAPPDATA"); /* some service shells strip it */
    if (lap && lap[0]) snprintf(home, sizeof(home), "%s", lap);
    else if (SHGetFolderPathA(NULL, CSIDL_LOCAL_APPDATA, NULL, 0, home) != S_OK) home[0] = 0;
    snprintf(base, sizeof(base), "%.200s\\%s", home, RUNTIME_DIR);
    CreateDirectoryA(base, NULL);
    DWORD attr = GetFileAttributesA(base);
    if (!home[0] || attr == INVALID_FILE_ATTRIBUTES || !(attr & FILE_ATTRIBUTE_DIRECTORY)) {
        fprintf(stderr, "[unified] cannot create the folder %s\n", base);
        return 9004;
    }

    /* Legacy cleanup: old bundles deployed msys-2.0.dll flat next to the
     * exes. The application-directory search would pick that copy first and
     * the MSYS2 runtime would compute the wrong POSIX root (dll_dir/../..).
     * The packed DLL now lives at <base>\usr\bin\ where root == <base>.
     * They also deployed the demo-data seeder. */
    {
        char legacy[MAX_PATH];
        snprintf(legacy, sizeof(legacy), "%s\\msys-2.0.dll", base);
        DeleteFileA(legacy);
        snprintf(legacy, sizeof(legacy), "%s\\fd_seed.exe", base);
        DeleteFileA(legacy);
    }

    /* Put <base>\usr\bin first on PATH: the cygwin-ABI client finds
     * msys-2.0.dll there and inherits the correct root. Windows would look into
     * the folder we are started from before that; naming a DLL directory takes
     * that folder out, for the client and all that it starts. */
    {
        char pathbuf[8192];
        snprintf(pathbuf, sizeof(pathbuf), "%s\\usr\\bin", base);
        if (!SetDllDirectoryA(pathbuf)) {
            fprintf(stderr, "[unified] cannot set the folder of the DLLs (%lu)\n", GetLastError());
            return 9008;
        }
        const char *oldp = getenv("PATH");
        int n = snprintf(pathbuf, sizeof(pathbuf), "%s\\usr\\bin;%s", base,
                         oldp ? oldp : "");
        if (n > 0 && n < (int)sizeof(pathbuf)) {
            SetEnvironmentVariableA("PATH", pathbuf);
        }
    }

    /* --- has this bundle been unpacked here already? --- */
    char stamp[MAX_PATH], was[80] = "";
    FILETIME then = { 0, 0 };
    snprintf(stamp, sizeof(stamp), "%s\\unpacked.txt", base);
    FILE *sf = fopen(stamp, "rb");
    if (sf) {
        was[fread(was, 1, sizeof(was) - 1, sf)] = '\0';
        fclose(sf);
        if (GetFileAttributesExA(stamp, GetFileExInfoStandard, &fad)) then = fad.ftLastWriteTime;
    }
    const int known = strcmp(was, which) == 0;
    if (!known) DeleteFileA(stamp); /* should we be stopped half way */

    /* --- walk entries, extract missing/mismatched --- */
    int extracted = 0, skipped = 0;
    for (unsigned i = 0; i < count; i++) {
        unsigned char num[16];
        char name[256];
        const u64 name_len = at + 4 <= end && read_at(self, at, num, 4) ? le(num, 4) : sizeof(name);
        if (name_len >= sizeof(name) || at + 20 + name_len > end ||
            !read_at(self, at + 4, name, (size_t)name_len) || !read_at(self, at + 4 + name_len, num, 16) ||
            le(num + 8, 8) > end - (at + 20 + name_len)) {
            fprintf(stderr, "[unified] truncated entry %u\n", i);
            return 9005;
        }
        name[name_len] = '\0';
        const u64 dsize = le(num, 8), packed = le(num + 8, 8), from = at + 20 + name_len;
        at = from + packed;

        /* target path: base\<name with \ separators> */
        char target[MAX_PATH + sizeof(name)];
        snprintf(target, sizeof(target), "%s\\", base);
        size_t tl = strlen(target);
        for (u64 j = 0; j < name_len; j++) {
            target[tl++] = (name[j] == '/') ? '\\' : name[j];
        }
        target[tl] = '\0';

        /* ensure parent dir (knowledge/...) */
        char *slash = strrchr(target, '\\');
        if (slash) {
            *slash = '\0';
            /* recursive mkdir for the parent chain */
            for (char *q = target + 1; *q; q++) {
                if (*q == '\\') {
                    *q = '\0';
                    CreateDirectoryA(target, NULL);
                    *q = '\\';
                }
            }
            CreateDirectoryA(target, NULL);
            *slash = '\\';
        }

        /* skip when already deployed: as large as it was, and not written to since */
        const int there = GetFileAttributesExA(target, GetFileExInfoStandard, &fad) &&
                          ((u64)fad.nFileSizeHigh << 32 | fad.nFileSizeLow) == dsize;
        if (there && known && CompareFileTime(&fad.ftLastWriteTime, &then) <= 0) {
            skipped++;
            continue;
        }
        unsigned char *data = unpack(self, from, packed, dsize);
        if (!data) {
            fprintf(stderr, "[unified] %s is damaged in this file. Please copy or download "
                    "fd_unified.exe again\n", name);
            return 9005;
        }
        const int same = there && same_file(target, data, dsize);
        const int ok = same || copy_out(target, data, dsize);
        free(data);
        if (same) {
            skipped++;
            continue;
        }
        if (!ok) {
            fprintf(stderr, "[unified] cannot write %s (err %lu). Close "
                    "FrontDesk if it is still open, then try again\n", target,
                    GetLastError());
            return 9006;
        }
        extracted++;
        fprintf(stderr, "[unified] deployed %s (%llu KB)\n", name, dsize / 1024);
    }
    fclose(self);
    if ((!known || extracted) && (sf = fopen(stamp, "wb")) != NULL) {
        fputs(which, sf);
        fclose(sf);
    }
    if (extracted > 0 && skipped == 0) {
        fprintf(stderr,
                "[unified] first run: components deployed to %s\n", base);
    }

    /* --- spawn the real client, passing through all arguments --- */
    char tuipath[MAX_PATH];
    snprintf(tuipath, sizeof(tuipath), "%s\\fd_tui.exe", base);
    if (GetFileAttributesA(tuipath) == INVALID_FILE_ATTRIBUTES) {
        fprintf(stderr, "[unified] fd_tui.exe missing after extraction\n");
        return 9007;
    }
    /* command line: quoted client path + everything after the launcher's
     * own first token (quotes-aware) */
    const char *cmd0 = GetCommandLineA();
    const char *rest = cmd0;
    if (*rest == '"') {
        rest = strchr(rest + 1, '"');
        rest = rest ? rest + 1 : cmd0;
    } else {
        rest = strchr(rest, ' ');
        rest = rest ? rest : cmd0 + strlen(cmd0);
    }
    while (*rest == ' ') rest++;
    /* our --db first: the client takes the last one, so the caller's wins */
    const size_t cap = strlen(tuipath) + strlen(base) + strlen(rest) + 32;
    char *cmdline = (char *)xmalloc(cap);
    snprintf(cmdline, cap, "\"%s\" --db \"%s\\frontdesk.db\" %s", tuipath, base,
             rest);

    STARTUPINFOA si = {0};
    PROCESS_INFORMATION pi = {0};
    si.cb = sizeof(si);
    /* Pass the parent's std handles through so the child TUI is genuinely
     * interactive: without this the child's stdin is not the launching
     * console/pty, isatty() fails, and fd_tui falls back to a one-frame
     * smoke render (or, under a pty, never receives keystrokes). */
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    si.hStdOutput = GetStdHandle(STD_OUTPUT_HANDLE);
    si.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    if (!CreateProcessA(tuipath, cmdline, NULL, NULL, TRUE, 0, NULL, NULL,
                        &si, &pi)) {
        fprintf(stderr, "[unified] cannot launch fd_tui.exe (%lu)\n",
                GetLastError());
        free(cmdline);
        return 9008;
    }
    free(cmdline);
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    if (!GetExitCodeProcess(pi.hProcess, &code)) code = 1;
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);
    return (int)code;
}