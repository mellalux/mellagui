#include "deskcard.h"

#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

void deskcard_pidfile(const char *name, char *out, size_t cap)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    snprintf(out, cap, "%s/mellagui-%s-card.pid", rt && *rt ? rt : "/tmp", name);
}

int deskcard_pid(const char *name)
{
    char path[PATH_MAX], buf[512];
    deskcard_pidfile(name, path, sizeof(path));
    FILE *f = fopen(path, "r");
    int pid = 0;
    if (f) {
        if (fscanf(f, "%d", &pid) != 1)
            pid = 0;
        fclose(f);
    }
    if (pid <= 1)
        return 0;
    snprintf(path, sizeof(path), "/proc/%d/cmdline", pid);
    int fd = open(path, O_RDONLY);
    if (fd < 0)
        return 0;
    ssize_t n = read(fd, buf, sizeof(buf) - 1);
    close(fd);
    if (n <= 0)
        return 0;
    buf[n] = 0;
    const char *arg0 = strrchr(buf, '/') ? strrchr(buf, '/') + 1 : buf;
    size_t l0 = strlen(buf);
    return !strcmp(arg0, "mellagui-gadget") && (ssize_t)l0 + 1 < n && !strcmp(buf + l0 + 1, name) ? pid : 0;
}

static int conf_path(const char *name, char *out, size_t cap)
{
    const char *dir = getenv("MELLAGUI_GADGET_DIR");
    char base[PATH_MAX];
    if (dir && *dir) {
        snprintf(base, sizeof(base), "%s", dir);
    } else {
        const char *x = getenv("XDG_CONFIG_HOME"), *h = getenv("HOME");
        if (x && *x)
            snprintf(base, sizeof(base), "%s/mellagui/gadgets", x);
        else if (h && *h)
            snprintf(base, sizeof(base), "%s/.config/mellagui/gadgets", h);
        else
            return 0;
    }
    for (char *c = base + 1; ; c++)                                     /* the folders on the way */
        if (*c == '/' || !*c) {
            char keep = *c;
            *c = 0;
            mkdir(base, 0700);
            *c = keep;
            if (!keep)
                break;
        }
    return snprintf(out, cap, "%s/%s.conf", base, name) < (int)cap;
}

int deskcard_toggle(const char *name, const char *size, const char *comment)
{
    char path[PATH_MAX];
    int pid = deskcard_pid(name);
    if (pid) {
        if (conf_path(name, path, sizeof(path)))
            unlink(path);
        kill(pid, SIGTERM);
        return 0;
    }
    FILE *f = conf_path(name, path, sizeof(path)) ? fopen(path, "w") : NULL;
    if (f) {
        fprintf(f, "# %s; deleting this file takes the card away for good.\ncommand = mellagui-gadget %s\nautostart = yes\nsize = %s\n", comment, name, size);
        fclose(f);
    }
    char self[PATH_MAX], prog[PATH_MAX + 32];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    self[n > 0 ? n : 0] = 0;
    char *slash = strrchr(self, '/');
    if (slash)
        *slash = 0;
    snprintf(prog, sizeof(prog), "%s/mellagui-gadget", self);
    pid_t child = fork();                                               /* now (the compositor reads the folder only when it starts) */
    if (child == 0) {
        if (fork() == 0) {
            setsid();
            int nul = open("/dev/null", O_RDWR);
            dup2(nul, 0);
            dup2(nul, 1);
            signal(SIGCHLD, SIG_DFL);
            if (slash && access(prog, X_OK) == 0)
                execl(prog, "mellagui-gadget", name, (char *)NULL);
            execlp("mellagui-gadget", "mellagui-gadget", name, (char *)NULL);
            _exit(127);
        }
        _exit(0);
    }
    if (child > 0)
        waitpid(child, NULL, 0);
    return f ? 1 : 2;
}
