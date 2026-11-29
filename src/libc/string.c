/* newlib string routines as linked into the game (plain byte loops). */
#include "gdl_libc.h"

/* 0x8011C110 */
uint32_t gdl_strlen(const char *s)
{
    const char *start = s;
    while (*s != 0)
        s++;
    return (uint32_t)(s - start);
}

/* 0x8011BE04 */
char *gdl_strcpy(char *dst, const char *src)
{
    char *d = dst;
    while ((*d++ = *src++) != 0)
        ;
    return dst;
}

/* 0x8011BD2C */
char *gdl_strcat(char *dst, const char *src)
{
    char *d = dst;
    while (*d != 0)
        d++;
    while ((*d++ = *src++) != 0)
        ;
    return dst;
}

/* 0x8011BD6C  Returns the terminator's address when c is 0. */
char *gdl_strchr(const char *s, int c)
{
    char ch = (char)c;
    while (*s != 0) {
        if (*s == ch)
            return (char *)s;
        s++;
    }
    return (*s == ch) ? (char *)s : 0;
}

/* 0x8011BDE4  (0x8011BDC4 is a jump to this body.)
 * The result is the difference of the two bytes as unsigned values. */
int32_t gdl_strcmp(const char *s1, const char *s2)
{
    while (*s1 != 0 && *s1 == *s2) {
        s1++;
        s2++;
    }
    return (int32_t)(uint8_t)*s1 - (int32_t)(uint8_t)*s2;
}

/* The C library's character class table (_ctype_ + 1) lives in the game's
 * data at 0x80150D41; bit 1 marks lower-case letters.  The original indexes
 * it with a sign-extended char inside the loop, so characters 0x80..0xFF read
 * the 128 bytes before the table.  That is reproduced, not corrected. */
#define GDL_CTYPE 0x80150D41u
#define GDL_CTYPE_LOWER 0x02
static int is_lower(int c) { return GPTR(const uint8_t, GDL_CTYPE)[c] & GDL_CTYPE_LOWER; }

/* 0x8011BC6C  Compares after folding lower case to upper case. */
int32_t gdl_strcasecmp(const char *s1, const char *s2)
{
    while (*s1 != 0) {
        int c1 = (signed char)*s1;
        int c2 = (signed char)*s2;
        if (is_lower(c1))
            c1 -= 0x20;
        if (is_lower(c2))
            c2 -= 0x20;
        if (c1 != c2)
            break;
        s1++;
        s2++;
    }
    {
        int c1 = (uint8_t)*s1;
        int c2 = (uint8_t)*s2;
        if (is_lower(c1))
            c1 -= 0x20;
        if (is_lower(c2))
            c2 -= 0x20;
        return c1 - c2;
    }
}

/* 0x8011C134 */
char *gdl_strncat(char *dst, const char *src, uint32_t n)
{
    char *d = dst;
    while (*d != 0)
        d++;
    while (n-- != 0 && (*d++ = *src++) != 0) {
        if (n == 0)
            *d = 0;
    }
    return dst;
}

/* 0x8011C198 */
int32_t gdl_strncmp(const char *s1, const char *s2, uint32_t n)
{
    if (n == 0)
        return 0;
    while (n-- != 0 && *s1 == *s2) {
        if (n == 0 || *s1 == 0)
            break;
        s1++;
        s2++;
    }
    return (int32_t)(uint8_t)*s1 - (int32_t)(uint8_t)*s2;
}

/* 0x8011C1F0  Pads the remainder of dst with zeros, as the standard requires. */
char *gdl_strncpy(char *dst, const char *src, uint32_t n)
{
    char *d = dst;
    while (n != 0) {
        n--;
        if ((*d++ = *src++) == 0)
            break;
    }
    while (n-- != 0)
        *d++ = 0;
    return dst;
}

/* 0x8011C240  Quadratic search.  An empty haystack matches only an empty needle. */
char *gdl_strstr(const char *haystack, const char *needle)
{
    if (*haystack == 0)
        return (*needle != 0) ? 0 : (char *)haystack;
    while (*haystack != 0) {
        uint32_t i = 0;
        for (;;) {
            if (needle[i] == 0)
                return (char *)haystack;
            if (needle[i] != haystack[i])
                break;
            i++;
        }
        haystack++;
    }
    return 0;
}

/* 0x8011A590  Copies backwards when the destination overlaps the source from above. */
void *gdl_memmove(void *dst, const void *src, uint32_t n)
{
    uint8_t *d = (uint8_t *)dst;
    const uint8_t *s = (const uint8_t *)src;
    if (s < d && d < s + n) {
        d += n;
        s += n;
        while (n-- != 0)
            *--d = *--s;
    } else {
        while (n-- != 0)
            *d++ = *s++;
    }
    return dst;
}

/* 0x80117AEC  abs(INT_MIN) wraps to INT_MIN, as on the original. */
int32_t gdl_abs(int32_t x)
{
    return (x < 0) ? (int32_t)(0u - (uint32_t)x) : x;
}
