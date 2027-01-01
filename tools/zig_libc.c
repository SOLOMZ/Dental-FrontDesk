/* For the Linux programs that make_dist.py builds with zig. In zig 0.16 these functions
 * read on behind the end of a text, up to the length given; printf("%.60s"), sscanf()
 * and strcat() come to them, and at the end of a page that is a crash. These come first. */
#include <stddef.h>

void *memchr(const void *p, int c, size_t n);
size_t strnlen(const char *s, size_t n);
char *strncat(char *to, const char *s, size_t n);
char *strcat(char *to, const char *s);

void *memchr(const void *p, int c, size_t n) {
    const unsigned char *b = p;
    for (; n; n--, b++) if (*b == (unsigned char)c) return (void *)(size_t)b;
    return NULL;
}
size_t strnlen(const char *s, size_t n) {
    size_t i = 0;
    while (i < n && s[i]) i++;
    return i;
}
char *strncat(char *to, const char *s, size_t n) {
    char *e = to;
    while (*e) e++;
    for (; n && *s; n--) *e++ = *s++;
    *e = '\0';
    return to;
}
char *strcat(char *to, const char *s) { return strncat(to, s, (size_t)-1); }
