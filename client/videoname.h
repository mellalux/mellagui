#ifndef MELLAGUI_VIDEONAME_H
#define MELLAGUI_VIDEONAME_H

/*
 * Which files are videos, for the file manager (what Enter does, the preview) and the viewer (what it plays). Our own reader knows only some MP4s;
 * all the others are ffmpeg's.
 *
 * ".ts" and ".mts" are videos from a television or a camera, and also TypeScript source: such a file is a video only when it begins like an MPEG
 * transport stream (lm_video_head), or, on a network drive where it is not read first, when it is bigger than any source file (LM_VIDEO_MAYBE_MIN).
 */

#include <stdbool.h>
#include <stddef.h>
#include <string.h>
#include <strings.h>

#define LM_VIDEO_MAYBE_MIN (4ll << 20)

static inline bool lm_video_ext(const char *name, const char *const *ext, size_t n)
{
    const char *dot = strrchr(name, '.');
    if (!dot || dot == name || dot[-1] == '/')
        return false;
    for (size_t i = 0; i < n; i++)
        if (!strcasecmp(dot + 1, ext[i]))
            return true;
    return false;
}

static inline bool lm_video_name(const char *name)
{
    static const char *const ext[] = { "mp4", "m4v", "mkv", "webm", "avi", "mov", "mpg", "mpeg", "m2ts", "wmv", "flv", "ogv", "3gp", "vob", "divx", "asf" };
    return lm_video_ext(name, ext, sizeof(ext) / sizeof(ext[0]));
}

static inline bool lm_video_maybe(const char *name)
{
    static const char *const ext[] = { "ts", "mts" };
    return lm_video_ext(name, ext, sizeof(ext) / sizeof(ext[0]));
}

/* The first bytes of a transport stream: packets of 188 bytes that begin with 0x47 (192 with a time in front of each, as cameras write them). */
static inline bool lm_video_head(const unsigned char *p, size_t n)
{
    return (n > 188 && p[0] == 0x47 && p[188] == 0x47) || (n > 196 && p[4] == 0x47 && p[196] == 0x47);
}

#endif
