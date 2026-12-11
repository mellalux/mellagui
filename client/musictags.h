#ifndef MELLAGUI_MUSICTAGS_H
#define MELLAGUI_MUSICTAGS_H

/*
 * musictags - what a sound file says about itself, read without ffmpeg (a library of thousands of songs is read in seconds; ffaudio_probe starts a
 * process a file): the title, the artists, the album, the track and disc number, the year, the genre, how long it plays and whether a picture (the
 * album's cover) is stored in it.
 *
 *   MP3   ID3v2.2 / 2.3 / 2.4 (text frames in Latin-1, UTF-16 with or without BOM, UTF-8; APIC / PIC), else ID3v1 at the end; the length from the
 *         Xing / Info or VBRI header of the first frame, else (a constant bit rate) from the size and the first frame's bit rate
 *   FLAC  STREAMINFO (the length), VORBIS_COMMENT, PICTURE (an ID3v2 tag before "fLaC" is skipped)
 *   Ogg   Vorbis and Opus: the comment packet (it may span pages), METADATA_BLOCK_PICTURE (base64 of a FLAC picture); the length from the last
 *         page's granule position (Opus: 48 kHz less the pre-skip)
 *   MP4   (.m4a .m4b .mp4 .aac in an MP4): moov/mvhd for the length, moov/udta/meta/ilst ((c)nam (c)ART aART (c)alb (c)day trkn disk (c)gen gnre covr)
 *   WAV   fmt + data for the length, LIST/INFO (INAM IART IPRD ICRD IGNR ITRK)
 *
 * Text is UTF-8 (Latin-1 is converted). A field the file does not have is empty / 0. Reads with pread: the file is never read whole.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

struct lm_image;

struct mtags {
    char title[160], artist[160], album[160], albumartist[160], genre[64];
    int track, tracks, disc, year;
    uint32_t duration_ms;
    char format[8];                 /* "mp3" "flac" "ogg" "opus" "m4a" "wav" */
    bool cover;                     /* a picture is stored in the file */
    uint64_t cover_off;             /* where its bytes are (0 = they are not in one piece: base64, ID3 unsynchronisation ...) */
    uint32_t cover_len;
};

/* False when the file cannot be read or is none of the formats (the fields are then empty). */
bool mtags_read(const char *path, struct mtags *t);
/* The stored picture decoded (XRGB); false when there is none or it cannot be decoded. */
bool mtags_cover(const char *path, struct lm_image *img);
/* The same for a file that is not a local one (a network drive's): `pread` reads n bytes at off (fewer at the end, -1 = an error), `size` is the
 * file's size, `name` its name (its extension is a hint for an MP3 without a header). */
struct mtags_io {
    ssize_t (*pread)(void *ud, void *buf, size_t n, uint64_t off);
    void *ud;
    uint64_t size;
    const char *name;
};
bool mtags_read_io(const struct mtags_io *io, struct mtags *t);
bool mtags_cover_io(const struct mtags_io *io, struct lm_image *img);

/* Is the name one of a sound file this reads (by its extension)? */
bool mtags_name_ok(const char *name);

int mtags_selftest(const char *dir);   /* writes small files of every kind into dir and reads them back */

#endif
