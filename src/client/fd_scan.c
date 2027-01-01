/* fd_scan.c - the words on a scanned page or in a picture file: see fd_doc.h.
 *
 * The system reads them, in a program of its own: Windows with the recognition it
 * brings along (through PowerShell), other systems with tesseract and pdftoppm.
 * Nothing leaves the computer here. What comes back is the same for all, line by line:
 *
 *   L            Arabic can be recognised
 *   P no w h     a page begins, so large is its picture
 *   W a l x y w h text   a word in line l; a = 1: from the recogniser for Arabic
 *   E            the page is done
 *   N            there is nothing that recognises text
 *   J data       the page as a picture, which was asked for instead
 *   X why        it went wrong
 *
 * or, between P and E, a table of tesseract (tsv).
 * ponytail: macOS has a recogniser too (Vision); use it when there is a Mac to try it on. */
#define _GNU_SOURCE
#include "fd_doc.h"

#include <errno.h>
#include <fcntl.h>
#include <math.h>
#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "fd_lang.h"

#define ITEMS(T, s) ((s).n / sizeof(T))
#define ITEM(T, s, i) (((T *)(void *)(s).p)[i])

enum { MOST_MS = 600000, QUIET_MS = 90000, MOST_WORDS = 20000 };

extern char **environ;

#ifdef __CYGWIN__
/* Two recognisers look at each page: the one for Arabic makes nonsense of Latin
 * letters and numbers, and the other way round. A page of which little can be made
 * out may lie on its side or on its head: then the best way round counts. */
static const char *const LOOK[] = { "C:/Windows/System32/WindowsPowerShell/v1.0/powershell.exe", "-NoProfile",
    "-NonInteractive", "-Command",
    "$ErrorActionPreference='Stop'\n"
    "$o=New-Object IO.StreamWriter ([Console]::OpenStandardOutput()),(New-Object Text.UTF8Encoding $false)\n"
    "function say($s){$o.Write($s+\"`n\");$o.Flush()}\n"
    "try{\n"
    "Add-Type -AssemblyName System.Runtime.WindowsRuntime\n"
    "$pdfs=[Windows.Data.Pdf.PdfDocument,Windows.Data.Pdf,ContentType=WindowsRuntime]\n"
    "$ocr=[Windows.Media.Ocr.OcrEngine,Windows.Foundation,ContentType=WindowsRuntime]\n"
    "$store=[Windows.Storage.StorageFile,Windows.Storage,ContentType=WindowsRuntime]\n"
    "$mem=[Windows.Storage.Streams.InMemoryRandomAccessStream,Windows.Storage.Streams,ContentType=WindowsRuntime]\n"
    "$bits=[Windows.Graphics.Imaging.BitmapDecoder,Windows.Graphics,ContentType=WindowsRuntime]\n"
    "$as=[WindowsRuntimeSystemExtensions].GetMethods()|?{$_.Name -eq 'AsTask' -and $_.GetParameters().Count -eq 1}\n"
    "$go=$as|?{$_.GetParameters()[0].ParameterType.Name -eq 'IAsyncOperation`1'}\n"
    "$do=$as|?{$_.GetParameters()[0].ParameterType.Name -eq 'IAsyncAction'}\n"
    "function task($a,$t){$go.MakeGenericMethod($t).Invoke($null,@($a))}\n"
    "function get($a,$t){(task $a $t).GetAwaiter().GetResult()}\n"
    "$all=@($ocr::AvailableRecognizerLanguages)\n"
    "$tag=@($all|?{$_.LanguageTag -like 'ar*'}|select -First 1)+@($all|?{$_.LanguageTag -like 'en*'}|select -First 1)\n"
    "if($tag.Count -lt 2){$tag+=@($all|?{$_.LanguageTag -notlike 'ar*' -and $_.LanguageTag -notlike 'en*'}|select -First 1)}\n"
    "if(!$tag){say 'N';exit}\n"
    "if($tag[0].LanguageTag -like 'ar*'){say 'L'}\n"
    "$file=get ($store::GetFileFromPathAsync($env:FD_SEE_FILE)) $store\n"
    "$pdf=$null;$dec=$null;$pages=@(\"$env:FD_SEE_PAGES\".Split(' ',[StringSplitOptions]::RemoveEmptyEntries)|%{[int]$_})\n"
    "if($pages){$pdf=get ($pdfs::LoadFromFileAsync($file,\"$env:FD_SEE_PASS\")) $pdfs}\n"
    "else{$dec=get ($bits::CreateAsync((get ($file.OpenAsync(0)) ([Windows.Storage.Streams.IRandomAccessStream])))) $bits\n"
    " $pages=1..[Math]::Min(500,[int]$dec.FrameCount)}\n"
    "function shot($n,$turn,$most){\n"
    " if($pdf){$g=$pdf.GetPage($n-1);$s=New-Object $mem.FullName\n"
    "  $r=New-Object Windows.Data.Pdf.PdfPageRenderOptions\n"
    "  $k=[Math]::Min(2000/[Math]::Min($g.Size.Width,$g.Size.Height),6000/[Math]::Max($g.Size.Width,$g.Size.Height))\n"
    "  if($most){$k=$most/[Math]::Max($g.Size.Width,$g.Size.Height)}\n"
    "  $r.DestinationWidth=[uint32]($g.Size.Width*$k);$r.DestinationHeight=[uint32]($g.Size.Height*$k)\n"
    "  [void]$do.Invoke($null,@($g.RenderToStreamAsync($s,$r))).GetAwaiter().GetResult()\n"
    "  $v=get ($bits::CreateAsync($s)) $bits}\n"
    " else{$v=get ($dec.GetFrameAsync($n-1)) ([Windows.Graphics.Imaging.BitmapFrame])}\n"
    " $t=New-Object Windows.Graphics.Imaging.BitmapTransform\n"
    " $w=$v.PixelWidth;$h=$v.PixelHeight\n"
    " $k=if($pdf){1}else{[Math]::Min([Math]::Max(1,2000/[Math]::Min($w,$h)),6000/[Math]::Max($w,$h))}\n"
    " if($most -and !$pdf){$k=$most/[Math]::Max($w,$h)}\n"
    " $t.ScaledWidth=[uint32][Math]::Max(1,$w*$k);$t.ScaledHeight=[uint32][Math]::Max(1,$h*$k)\n"
    " $t.InterpolationMode='Cubic';$t.Rotation=$turn\n"
    " get ($v.GetSoftwareBitmapAsync('Bgra8','Premultiplied',$t,'RespectExifOrientation','DoNotColorManage'))"
    " ([Windows.Graphics.Imaging.SoftwareBitmap])}\n", /* PowerShell puts the two together */
    "if($env:FD_SEE_JPEG){\n"
    " $soft=[Windows.Graphics.Imaging.SoftwareBitmap];$e=[Windows.Graphics.Imaging.BitmapEncoder,Windows.Graphics,ContentType=WindowsRuntime]\n"
    " $b=$soft::Convert((shot ([int]$env:FD_SEE_JPEG) 0 1600),'Bgra8','Ignore');$s=New-Object $mem.FullName\n"
    " $e=get ($e::CreateAsync($e::JpegEncoderId,$s)) $e;$e.SetSoftwareBitmap($b)\n"
    " [void]$do.Invoke($null,@($e.FlushAsync())).GetAwaiter().GetResult();$m=New-Object IO.MemoryStream\n"
    " [IO.WindowsRuntimeStreamExtensions]::AsStreamForRead($s.GetInputStreamAt(0)).CopyTo($m)\n"
    " say ('J image/jpeg;base64,'+[Convert]::ToBase64String($m.ToArray()));exit}\n",
    "function look($b){,@($tag|%{task ($ocr::TryCreateFromLanguage($_).RecognizeAsync($b)) ([Windows.Media.Ocr.OcrResult])})}\n"
    "function good($t){$sum=0;$best=0\n" /* letters in what looks like words, and their share */
    " foreach($r in $t){$c=0;$n=0;foreach($l in $r.Result.Lines){foreach($w in $l.Words){$n+=$w.Text.Length\n"
    "   if($w.Text -cmatch '^(\\p{Lu}?\\p{Ll}{2,}|\\p{Lo}{3,})[.,:;]?$'){$c+=$w.Text.Length}}}\n"
    "  $sum+=$c;if($n -ge 20){$best=[Math]::Max($best,$c/$n)}}\n"
    " $sum;$best}\n"
    "function tell($n,$b,$t){\n"
    " $s=New-Object Text.StringBuilder;$i=0;$k=0\n"
    " [void]$s.Append(\"P $n $($b.PixelWidth) $($b.PixelHeight)`n\")\n"
    " foreach($r in $t){$a=[int]($tag[$i++].LanguageTag -like 'ar*');foreach($l in $r.Result.Lines){$k++;foreach($w in $l.Words){\n"
    "  $q=$w.BoundingRect;[void]$s.Append(\"W $a $k $([int]$q.X) $([int]$q.Y) $([int]$q.Width) $([int]$q.Height) $($w.Text)`n\")}}}\n"
    " say ($s.ToString()+'E')}\n"
    "$wait=New-Object Collections.Queue\n"
    "function done{$n,$b,$t=$wait.Dequeue();$c=good $t\n"
    " if($c[1] -lt .4){foreach($turn in 2,1,3){$b2=shot $n $turn 0;$t2=look $b2;$c2=good $t2\n"
    "  if($c2[0] -gt 1.3*$c[0]+5){$b=$b2;$t=$t2;$c=$c2;if($c[1] -ge .4){break}}}}\n"
    " tell $n $b $t}\n"
    "$side=[Math]::Min(4,[Environment]::ProcessorCount)\n"
    "foreach($n in $pages){\n"
    " try{$b=shot $n 0 0;$wait.Enqueue(@($n,$b,(look $b)))}catch{}\n" /* that page stays unread */
    " if($wait.Count -ge $side){done}}\nwhile($wait.Count){done}\n"
    "}catch{$e=$_.Exception;while($e.InnerException){$e=$e.InnerException};say ('X '+$e.Message.Replace(\"`n\",' '))}\n", NULL };
#define GET "Windows has no text recognition here. In its Settings, under Time & language, Language, add English and Arabic"
#define GET_ARABIC "Arabic in Settings, Time & language, Language"
#else
/* ponytail: pdftoppm takes the password on its command line, where other users of this
 * computer could see it for a moment; it has no other way. */
static const char *const LOOK[] = { "/bin/sh", "-c",
    "PATH=$PATH:/opt/homebrew/bin:/usr/local/bin\n"
    "if [ -n \"$FD_SEE_JPEG\" ]; then t=jpeg\n" /* ponytail: a picture file goes as it is, however large */
    " if [ -z \"$FD_SEE_PAGES\" ]; then case \"$FD_SEE_FILE\" in *.[jJ][pP][gG]|*.[jJ][pP][eE][gG]) ;; *.[pP][nN][gG]) t=png;; *) exit;; esac\n"
    "  [ $(wc -c <\"$FD_SEE_FILE\") -lt 8000000 ] || exit; fi\n"
    " [ -z \"$FD_SEE_PASS\" ] || set -- -upw \"$FD_SEE_PASS\"\n"
    " printf 'J image/%s;base64,' $t\n"
    " if [ -z \"$FD_SEE_PAGES\" ]; then base64 <\"$FD_SEE_FILE\"\n"
    " else pdftoppm -jpeg -scale-to 1600 -f $FD_SEE_JPEG -l $FD_SEE_JPEG \"$@\" \"$FD_SEE_FILE\" | base64; fi | tr -d '\\n'\n"
    " echo; exit; fi\n"
    "command -v tesseract >/dev/null && { [ -z \"$FD_SEE_PAGES\" ] || command -v pdftoppm >/dev/null; } || { echo N; exit; }\n"
    "l=eng; has=$(tesseract --list-langs 2>&1)\n"
    "case \"$has\" in *ara*) echo L; l=ara+eng;; esac\n"
    "case \"$has\" in *osd*) m=1;; *) m=3;; esac\n"
    "[ -n \"$FD_SEE_PAGES\" ] || { echo 'P 0 0 0'; tesseract \"$FD_SEE_FILE\" - -l $l --psm $m tsv; echo E; exit; }\n"
    "[ -z \"$FD_SEE_PASS\" ] || set -- -upw \"$FD_SEE_PASS\"\n"
    "for n in $FD_SEE_PAGES; do echo \"P $n 0 0\"\n"
    " pdftoppm -scale-to 3500 -gray -f $n -l $n \"$@\" \"$FD_SEE_FILE\" | tesseract - - -l $l --psm $m --dpi 300 tsv; echo E; done\n", NULL };
#ifdef __APPLE__
#define GET "to recognise text, two programs are needed: brew install tesseract tesseract-lang poppler"
#define GET_ARABIC "it with: brew install tesseract-lang"
#else
#define GET "to recognise text, two programs are needed: tesseract with its languages, and pdftoppm " \
            "(packages tesseract-ocr, tesseract-ocr-ara and poppler-utils)"
#define GET_ARABIC "the package tesseract-ocr-ara"
#endif
#endif

static bool has_arabic(const char *s) {
    while (*s) if (fd_is_arabic(fd_utf8(&s))) return true;
    return false;
}

static bool covered(const FdWord *w, const FdWord *by) { /* half of it */
    const float x = fminf(w->x + w->w, by->x + by->w) - fmaxf(w->x, by->x);
    const float y = fminf(w->y + w->h, by->y + by->h) - fmaxf(w->y, by->y);
    return x > 0 && y > 0 && x * y > 0.5f * w->w * w->h;
}

static int by_line(const void *a, const void *b) {
    const FdWord *x = (const FdWord *)a, *y = (const FdWord *)b;
    return x->line != y->line ? (x->line > y->line) - (x->line < y->line) : (x->x > y->x) - (x->x < y->x);
}

/* Common words, of letters and of desks. In print one in seven is among them; where
 * handwriting was taken for print, what comes out is no language. */
static const char COMMON[] = " the of and to in a is for on with at by from as be this that are was were it or not no an i you he she we "
    "they his her your our my have has had will can if all but so do me him out up one two new date name page total phone tel "
    "address price amount patient dr mr mrs ms st invoice number days day time "
    "في من على الى إلى أن ان إن عن مع هذا هذه التي الذي كل بعد قبل بين كان كانت ما لا أو او هو هي قد ثم حتى عند غير أي يوم تم لم به بها له لها "
    "فيه فيها منه منها ذلك تلك كما أكثر اسم الاسم رقم تاريخ التاريخ هاتف العمر سنة السيد السيدة الدكتور الطبيب المريض العيادة عيادة الأسنان "
    "الاسنان أسنان اسنان سن العلاج موعد الموعد الساعة ساعات فاتورة المجموع السعر ريال دينار جنيه درهم ليرة دولار ملغ محمد أحمد علي عبد الله "
    "حسن بن شكرا يرجى التحية الأحد الاثنين الثلاثاء الأربعاء الخميس الجمعة السبت ";

/* Did the recognition not get along with the page? To take print for it costs time only. */
static bool nonsense(const FdWord *w, size_t n) {
    size_t words = 0, common = 0, mixed = 0;
    for (size_t i = 0; i < n; i++) {
        char b[110] = " ";
        size_t k = 1;
        bool arabic = false, latin = false, digit = false;
        for (const char *p = w[i].text, *q = p; *p; p = q) {
            const uint32_t c = fd_utf8(&q);
            const bool ar = fd_is_arabic(c), la = (c | 32) >= 'a' && (c | 32) <= 'z';
            arabic = arabic || ar;
            latin = latin || la;
            digit = digit || (c >= '0' && c <= '9');
            for (; (ar || la) && p < q; p++) b[k++] = (char)(la ? *p | 32 : *p);
        }
        mixed += arabic && latin;
        if (digit || k == 1) continue;
        words++;
        b[k] = ' ';
        common += strstr(COMMON, b) != NULL;
    }
    return (mixed > 1 && mixed * 50 >= n) || (words >= 12 && common * 7 < words);
}

/* A page is complete: the words of two recognisers become those of one, and a page that
 * lies on its side is turned up. */
static void page_done(FdSheet *s) {
    FdWord *const w = (FdWord *)(void *)s->words.p;
    const size_t n = ITEMS(FdWord, s->words);
    double go[4] = { 0 }; /* where the lines run: right, down, left, up */
    size_t keep = 0;
    s->done = true;
    if (!n) return;
    /* ponytail: each against each, 20000 words at most */
    char *const what = (char *)calloc(n, 1); /* 0 = it goes */
    if (!what) return;
    bool two = false;
    for (size_t i = 0; i < n; i++) two = two || w[i].arabic != w[0].arabic;
    for (size_t i = 0; i < n; i++) if (!two || (w[i].arabic && has_arabic(w[i].text))) what[i] = 1;
    for (int pass = 0; two && pass < 2; pass++) /* the other's words, then what only the first one saw */
        for (size_t i = 0; i < n; i++) {
            if (what[i] || w[i].arabic != (pass == 1)) continue;
            what[i] = 1;
            for (size_t k = 0; what[i] && k < n; k++) {
                if (w[k].arabic == w[i].arabic || !(covered(&w[i], &w[k]) || covered(&w[k], &w[i]))) continue;
                if (what[k]) what[i] = 0;
                else if (!pass) w[i].line = w[k].line; /* both saw it: that joins their lines */
            }
        }
    for (size_t i = 0; i < n; i++) if (what[i]) w[keep++] = w[i];
    free(what);
    s->words.n = keep * sizeof(*w);
    for (size_t i = 1; i < keep; i++) {
        const bool ar = has_arabic(w[i].text);
        if (w[i].line != w[i - 1].line || ar != has_arabic(w[i - 1].text) || strlen(w[i].text) < 3) continue;
        double x = w[i].x + w[i].w / 2 - w[i - 1].x - w[i - 1].w / 2, y = w[i].y + w[i].h / 2 - w[i - 1].y - w[i - 1].h / 2;
        if (ar && !two) { x = -x; y = -y; } /* it comes in the order of reading */
        go[fabs(x) > fabs(y) ? (x > 0 ? 0 : 2) : (y > 0 ? 1 : 3)]++;
    }
    int way = 0;
    for (int i = 1; i < 4; i++) if (go[i] > go[way]) way = i;
    for (size_t i = 0; way && i < keep; i++) {
        const FdWord o = w[i];
        w[i].x = way == 1 ? o.y : way == 2 ? s->w - o.x - o.w : s->h - o.y - o.h;
        w[i].y = way == 1 ? s->w - o.x - o.w : way == 2 ? s->h - o.y - o.h : o.x;
        if (way != 2) { w[i].w = o.h; w[i].h = o.w; }
    }
    if (way & 1) { const float x = s->w; s->w = s->h; s->h = x; }
    qsort(w, keep, sizeof(*w), by_line);
    s->hand = nonsense(w, keep);
}

typedef struct { FdStr *sheets, *jpeg; FdSheet *now; int line, block[3]; bool any, arabic, none, picture; char *err; size_t cap; } Read;

static void page_new(Read *r, int no, float w, float h) {
    r->now = NULL;
    for (size_t i = 0; i < ITEMS(FdSheet, *r->sheets); i++)
        if (ITEM(FdSheet, *r->sheets, i).no == no) r->now = &ITEM(FdSheet, *r->sheets, i);
    if (!r->now && r->picture && no > 0 && no <= 500) {
        str_addn(r->sheets, (const char *)&(FdSheet){ .no = no }, sizeof(FdSheet));
        if (!r->sheets->oom) r->now = &ITEM(FdSheet, *r->sheets, ITEMS(FdSheet, *r->sheets) - 1);
    }
    if (r->now && r->now->done) r->now = NULL; /* once is enough */
    if (r->now) { r->now->w = w; r->now->h = h; r->now->words.n = 0; }
}

static void line_in(Read *r, char *s) {
    FdWord w = { 0 };
    int no, a, at = 0, level, page, k[4];
    float x, y;
    s[strcspn(s, "\r")] = '\0';
    if (strncmp(s, "J ", 2) == 0 && r->jpeg) {
        str_add(r->jpeg, s + 2);
        r->any = strchr(s, ',') && strlen(strchr(s, ',')) > 100;
    } else if (strcmp(s, "L") == 0) r->arabic = true;
    else if (strcmp(s, "N") == 0) r->none = true;
    else if (strncmp(s, "X ", 2) == 0) snprintf(r->err, r->cap, "%.200s", s + 2);
    else if (sscanf(s, "P %d %f %f", &no, &x, &y) == 3) page_new(r, no, x, y);
    else if (strcmp(s, "E") == 0) {
        if (r->now && r->now->w > 0) { page_done(r->now); r->any = true; }
        r->now = NULL;
    } else if (sscanf(s, "%d\t%d\t%d\t%d\t%d\t%d\t%f\t%f\t%f\t%f\t%f\t%n", &level, &page, &k[0], &k[1], &k[2], &k[3],
                      &w.x, &w.y, &w.w, &w.h, &x, &at) >= 11) {
        if (level == 1) {
            if (r->picture) { /* it holds several */
                if (r->now) { page_done(r->now); r->any = true; }
                page_new(r, page, w.w, w.h);
            } else if (r->now) { r->now->w = w.w; r->now->h = w.h; }
        }
        if (level != 5 || !at || x < 20) return; /* so unsure is it of specks */
        if (memcmp(k, r->block, sizeof(r->block)) != 0) { memcpy(r->block, k, sizeof(r->block)); r->line++; }
        w.line = r->line;
    } else if (sscanf(s, "W %d %d %f %f %f %f %n", &a, &w.line, &w.x, &w.y, &w.w, &w.h, &at) == 6 && at) w.arabic = a == 1;
    else return;
    if (!at || !r->now || !(w.w > 0 && w.w < 1e5f && w.h > 0 && w.h < 1e5f && fabsf(w.x) < 1e5f && fabsf(w.y) < 1e5f) ||
        !s[at + (int)strspn(s + at, " ")] || ITEMS(FdWord, r->now->words) >= MOST_WORDS) return;
    size_t n = strlen(s + at);
    if (n >= sizeof(w.text)) for (n = sizeof(w.text) - 1; n && ((unsigned char)s[at + (int)n] & 0xC0) == 0x80;) n--;
    memcpy(w.text, s + at, n);
    str_addn(&r->now->words, (const char *)&w, sizeof(w));
}

/* The words on the pages in sheets, or in jpeg the page `only` as a picture. */
static bool ask(const char *path, const char *password, FdStr *sheets, int only, FdStr *jpeg, FdTokOn on, void *ud,
                char *err, size_t cap) {
    Read r = { .sheets = sheets, .jpeg = jpeg, .picture = !sheets->n, .err = err, .cap = cap };
    FdStr pages = { 0 }, file = { 0 }, pass = { 0 }, in = { 0 };
    char b[60], one[40] = "FD_SEE_JPEG=";
    if (jpeg) snprintf(one, sizeof(one), "FD_SEE_JPEG=%d", only);
    int p[2], todo = 0, ready = 0;
    size_t n = 0;
    err[0] = '\0';
    str_add(&pages, "FD_SEE_PAGES=");
    for (size_t i = 0; i < ITEMS(FdSheet, *sheets) && todo < 2000; i++)
        if (!ITEM(FdSheet, *sheets, i).done) {
            snprintf(b, sizeof(b), " %d", ITEM(FdSheet, *sheets, i).no);
            str_add(&pages, b);
            todo++;
        }
    str_add(&file, "FD_SEE_FILE=");
    str_add(&file, path);
#ifdef __CYGWIN__
    for (char *c = file.p; c && *c; c++) if (*c == '/') *c = '\\';
#endif
    str_add(&pass, "FD_SEE_PASS=");
    str_add(&pass, password);
    while (environ[n]) n++;
    const char **const env = (const char **)malloc((n + 5) * sizeof(*env));
    if (env) {
        memcpy(env, environ, n * sizeof(*env));
        env[n] = pages.p; env[n + 1] = file.p; env[n + 2] = pass.p; env[n + 3] = one; env[n + 4] = NULL;
    }
    const bool can = env && !pages.oom && !file.oom && !pass.oom && fd_pipe(p);
    const pid_t pid = can ? fork() : -1;
    if (pid == 0) {
        const int nul = open("/dev/null", O_RDWR);
        setpgid(0, 0);
        dup2(nul, STDIN_FILENO);
        dup2(p[1], STDOUT_FILENO);
        dup2(nul, STDERR_FILENO);
        for (int i = 3; i < 64; i++) close(i);
        /* not where the user works: graphics drivers leave folders with logs behind */
        const char *const tmp = getenv("TEMP");
        if (chdir(tmp ? tmp : "/tmp") != 0) errno = 0; /* then here */
        execve(LOOK[0], (char *const *)(uintptr_t)LOOK, (char *const *)(uintptr_t)env);
        _exit(127);
    }
    if (can) close(p[1]);
    if (can && pid < 0) close(p[0]);
    bool stop = false, late = false;
    const int64_t t0 = fd_now_ms();
    int64_t heard = t0;
    if (pid > 0 && on && !jpeg) { snprintf(b, sizeof(b), "see 0 %d", todo); stop = !on(ud, FD_TOK_TOOL, b); }
    while (pid > 0 && !stop && !late) {
        struct pollfd f = { p[0], POLLIN, 0 };
        const int got = poll(&f, 1, 200);
        if (got > 0) {
            if (!str_room(&in, 65536)) break;
            const ssize_t k = read(p[0], in.p + in.n, 65535);
            if (k < 0 && errno == EINTR) continue;
            if (k <= 0) break;
            heard = fd_now_ms();
            in.n += (size_t)k;
            size_t from = 0;
            for (char *e; (e = (char *)memchr(in.p + from, '\n', in.n - from)) != NULL; from = (size_t)(e - in.p) + 1) {
                *e = '\0';
                const bool last = strcmp(in.p + from, "E") == 0;
                line_in(&r, in.p + from);
                if (!last || !on || !todo) continue;
                snprintf(b, sizeof(b), "see %d %d", ++ready, todo);
                stop = !on(ud, FD_TOK_TOOL, b) || stop;
            }
            memmove(in.p, in.p + from, in.n -= from);
            if (in.n > (jpeg ? 1u << 24 : 1u << 20)) break; /* that is no line of ours */
        } else if (on && !on(ud, FD_TOK_WAIT, "")) stop = true;
        late = fd_now_ms() - t0 > MOST_MS || fd_now_ms() - heard > QUIET_MS;
    }
    if (pid > 0) {
        close(p[0]);
        kill(-pid, SIGKILL);
        while (waitpid(pid, NULL, 0) < 0 && errno == EINTR) {}
    }
    if (stop) snprintf(err, cap, "stopped");
    else if (r.none) snprintf(err, cap, "%s", GET);
    else if (late) snprintf(err, cap, "the text recognition took too long; what was not reached is not here");
    else if (!r.any && !err[0]) snprintf(err, cap, "the text recognition of this computer could not open it");
    else if (r.any && !err[0] && !r.arabic && !jpeg) snprintf(err, cap, "Arabic writing in it is not recognised. For that, add " GET_ARABIC);
    free(pages.p); free(file.p); free(pass.p); free(in.p);
    free(env);
    return r.any && !stop;
}

bool fd_scan(const char *path, const char *password, FdStr *sheets, FdTokOn on, void *ud, char *err, size_t cap) {
    return ask(path, password, sheets, 0, NULL, on, ud, err, cap);
}

bool fd_scan_picture(const char *path, const char *password, int page, FdStr *out, FdTokOn on, void *ud,
                     char *err, size_t cap) {
    FdStr sheets = { 0 }; /* a picture file has no list of pages */
    if (!fd_doc_picture(path)) str_addn(&sheets, (const char *)&(FdSheet){ .no = page }, sizeof(FdSheet));
    const bool ok = ask(path, password, &sheets, page, out, on, ud, err, cap) && !out->oom;
    free(sheets.p);
    return ok;
}
