/*
 * fplaces.h - what the file manager's Places sidebar lists from this computer: the user's folders and the disks.
 *
 *   fplaces_user_dirs(home, config_home, out, max)   Desktop, Documents, Downloads, Music, Pictures, Videos - the ones that exist.
 *                                                    $config_home/user-dirs.dirs (xdg-user-dirs) says where they are, so they carry the
 *                                                    names of the user's language; without it the English names under `home`.
 *   fplaces_disks(mounts_file, out, max)             the disks that are mounted (lines of /proc/self/mounts): devices under /dev, not the
 *                                                    loop devices of snaps, nothing under /boot, /snap or /var; a device once; with the
 *                                                    size and the free room from statvfs.
 *
 *   fplaces_app_dirs(home, out, max)                 the folders MellaGUI's programs fill, those that exist: Camera (~/Camera) and CCTV (~/CCTV);
 *                                                    where $MELLAGUI_CAM_DIR, _CAM_VIDEO_DIR, _CCTV_DIR, _SHOT_DIR or _RECORD_DIR name other
 *                                                    places, those. Clips, screenshots and recordings are listed only when they are not in the
 *                                                    folders already listed.
 *
 * All three return the number of places written.
 *
 * What the user changed in the list is in a small file of lines `add=PATH` (a place of their own) and `hide=PATH` (a place they took out):
 * struct fplaces_prefs with _load / _save, _add (a hidden place comes back, else it is added), _remove (one of their own is forgotten, any
 * other is hidden), _hidden and _restore (everything hidden comes back).
 */
#ifndef LM_FPLACES_H
#define LM_FPLACES_H

#include <limits.h>
#include <stdbool.h>

enum fplace_kind { FP_HEAD, FP_HOME, FP_DIR, FP_TRASH, FP_DISK, FP_NETWORK, FP_SERVER, FP_CAMERA, FP_CCTV, FP_USER };

struct fplace {
    int kind;                           /* enum fplace_kind */
    char label[64];
    char path[PATH_MAX];                /* where a click goes ("" for a heading) */
    long long total, avail;             /* FP_DISK: bytes */
};

int fplaces_user_dirs(const char *home, const char *config_home, struct fplace *out, int max);
int fplaces_app_dirs(const char *home, struct fplace *out, int max);
int fplaces_disks(const char *mounts_file, struct fplace *out, int max);

#define FPLACES_PREF_MAX 24

struct fplaces_prefs {
    int nadd, nhide;
    char add[FPLACES_PREF_MAX][PATH_MAX], hide[FPLACES_PREF_MAX][PATH_MAX];
};

enum fplaces_result { FPL_OK, FPL_THERE, FPL_FULL, FPL_BAD };

void fplaces_prefs_load(const char *file, struct fplaces_prefs *p);             /* (no file: nothing changed) */
int fplaces_prefs_save(const char *file, const struct fplaces_prefs *p);        /* 0, or -1; makes the folder */
enum fplaces_result fplaces_prefs_add(struct fplaces_prefs *p, const char *path);       /* FPL_THERE: it is one of the user's already */
enum fplaces_result fplaces_prefs_remove(struct fplaces_prefs *p, const char *path);
bool fplaces_prefs_hidden(const struct fplaces_prefs *p, const char *path);
void fplaces_prefs_restore(struct fplaces_prefs *p);

#endif
