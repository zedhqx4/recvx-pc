/* MSVC C-runtime names on top of POSIX, for the Linux build. On Windows this header is not used (the files include <io.h> and <direct.h>).
 * Force-included from pc_prefix.h when _WIN32 is not defined, before pc_prefix.h redefines "long" and __attribute__. */
#pragma once
#ifndef _WIN32

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <dirent.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/types.h>

#define _stricmp strcasecmp
#define _strnicmp strncasecmp

/* MSVC 64-bit file positioning and duplication names used by the original PC layer. */
#ifndef _fseeki64
#define _fseeki64(stream, offset, origin) fseeko((stream), (off_t)(offset), (origin))
#endif
#ifndef _strdup
#define _strdup strdup
#endif

#define _stat64 stat          /* with -D_FILE_OFFSET_BITS=64, struct stat has a 64-bit st_size like MSVC's _stat64 */
#define _stat stat
#define _S_IFDIR S_IFDIR
#define _access access
#define _mkdir(path) mkdir((path), 0777)

/* _findfirst / _findnext / _findclose over opendir/readdir. Only what the port uses: a pattern "dir/name" where name may hold * and ?
 * (matched ignoring case, like Windows), and the name and the sub-directory flag of each entry. */
#define _A_SUBDIR 0x10
struct _finddata_t {
    unsigned attrib;
    char name[260];
};

struct pc_find {
    DIR* dir;
    char path[1024];
    char pattern[260];
};

static int pc_wild(const char* p, const char* s)
{
    for (; *p; p++, s++) {
        if (*p == '*') {
            while (p[1] == '*') p++;
            if (p[1] == 0) return 1;
            for (; *s; s++) if (pc_wild(p + 1, s)) return 1;
            return pc_wild(p + 1, s);
        }
        if (*s == 0) return 0;
        if (*p != '?' && tolower((unsigned char)*p) != tolower((unsigned char)*s)) return 0;
    }
    return *s == 0;
}

static int pc_find_next(struct pc_find* f, struct _finddata_t* fd)
{
    struct dirent* e;
    char full[1400];
    struct stat st;

    while ((e = readdir(f->dir)) != NULL) {
        if (!pc_wild(f->pattern, e->d_name)) continue;
        snprintf(fd->name, sizeof(fd->name), "%s", e->d_name);
        snprintf(full, sizeof(full), "%s/%s", f->path, e->d_name);
        fd->attrib = (stat(full, &st) == 0 && S_ISDIR(st.st_mode)) ? _A_SUBDIR : 0;
        return 0;
    }
    return -1;
}

static intptr_t _findfirst(const char* pattern, struct _finddata_t* fd)
{
    struct pc_find* f = (struct pc_find*)calloc(1, sizeof(*f));
    const char* slash = NULL;
    const char* c;

    if (f == NULL) return -1;
    for (c = pattern; *c; c++) if (*c == '/' || *c == '\\') slash = c;
    if (slash == NULL) {
        snprintf(f->path, sizeof(f->path), ".");
        snprintf(f->pattern, sizeof(f->pattern), "%s", pattern);
    } else {
        snprintf(f->path, sizeof(f->path), "%.*s", (int)(slash - pattern), pattern);
        snprintf(f->pattern, sizeof(f->pattern), "%s", slash + 1);
    }
    f->dir = opendir(f->path[0] ? f->path : "/");
    if (f->dir == NULL || pc_find_next(f, fd) != 0) {
        if (f->dir != NULL) closedir(f->dir);
        free(f);
        return -1;
    }
    return (intptr_t)f;
}

static int _findnext(intptr_t h, struct _finddata_t* fd) { return pc_find_next((struct pc_find*)h, fd); }

static int _findclose(intptr_t h)
{
    struct pc_find* f = (struct pc_find*)h;
    closedir(f->dir);
    free(f);
    return 0;
}

#endif
