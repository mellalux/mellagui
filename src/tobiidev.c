#include "tobiidev.h"

#include <dirent.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static int read_attr(const char *root, const char *dev, const char *name, char *out, size_t cap)
{
    char path[512];
    if (snprintf(path, sizeof(path), "%s/%s/%s", root, dev, name) >= (int)sizeof(path))
        return 0;
    FILE *f = fopen(path, "r");
    if (!f)
        return 0;
    int ok = fgets(out, (int)cap, f) != NULL;
    fclose(f);
    if (ok)
        out[strcspn(out, "\n")] = 0;
    return ok;
}

bool lm_tobii_find(char *out, size_t cap)
{
    const char *root = getenv("MELLAGUI_TOBII_SYSFS");
    if (!root || !*root)
        root = "/sys/bus/usb/devices";
    DIR *d = opendir(root);
    if (!d)
        return false;
    struct dirent *e;
    bool found = false;
    while (!found && (e = readdir(d))) {
        char v[16], p[16], bus[16], num[16];
        if (e->d_name[0] != '.' && read_attr(root, e->d_name, "idVendor", v, sizeof(v)) && !strcmp(v, "2104") &&
            read_attr(root, e->d_name, "idProduct", p, sizeof(p)) && !strcmp(p, "0127") && read_attr(root, e->d_name, "busnum", bus, sizeof(bus)) &&
            read_attr(root, e->d_name, "devnum", num, sizeof(num)))
            found = snprintf(out, cap, "/dev/bus/usb/%03d/%03d", atoi(bus), atoi(num)) < (int)cap;
    }
    closedir(d);
    return found;
}

bool lm_tobii_present(void)
{
    static uint64_t asked;
    static bool there;
    const char *replay = getenv("MELLAGUI_TOBII_REPLAY");
    if (replay && *replay)
        return true;
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    uint64_t now = (uint64_t)ts.tv_sec * 1000u + (uint64_t)ts.tv_nsec / 1000000u;
    if (!asked || now - asked >= 2000) {
        char path[64];
        there = lm_tobii_find(path, sizeof(path));
        asked = now;
    }
    return there;
}
