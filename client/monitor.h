/* A tool that goes on and says when something changes (`nmcli monitor`, `pw-metadata -m`): its caller asks again only then, instead of starting
 * a program every few seconds to hear that nothing is new. When the tool ends (or there is none) *fd becomes -1 and the caller polls as before. */
#ifndef MELLAGUI_MONITOR_H
#define MELLAGUI_MONITOR_H

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdbool.h>
#include <stdlib.h>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <unistd.h>

#define MONITOR_ARGS 8

/* argv[0] is looked up in PATH; returns the pid, and the pipe of its output (non-blocking) in *fd. The tool ends with the caller. */
static inline pid_t monitor_start(const char *const argv[], int *fd)
{
    int p[2];
    *fd = -1;
    if (pipe2(p, O_CLOEXEC) < 0)
        return -1;
    pid_t parent = getpid(), pid = fork();
    if (pid < 0) {
        close(p[0]);
        close(p[1]);
        return -1;
    }
    if (pid == 0) {
        prctl(PR_SET_PDEATHSIG, SIGTERM);
        if (getppid() != parent)
            _exit(0);
        int null = open("/dev/null", O_RDWR);
        if (null >= 0) {
            dup2(null, 0);
            dup2(null, 2);
        }
        dup2(p[1], 1);
        setenv("LC_ALL", "C", 1);
        char *line[MONITOR_ARGS + 3] = { "stdbuf", "-oL" };       /* a tool that writes to a pipe keeps its lines to itself otherwise */
        for (int i = 0; i < MONITOR_ARGS && argv[i]; i++)
            line[i + 2] = (char *)argv[i];
        execvp(line[0], line);
        execvp(line[2], line + 2);
        _exit(127);
    }
    close(p[1]);
    fcntl(p[0], F_SETFL, O_NONBLOCK);
    *fd = p[0];
    return pid;
}

/* Takes what the tool has said; true when it said something. */
static inline bool monitor_heard(pid_t pid, int *fd)
{
    bool heard = false;
    while (*fd >= 0) {
        char buf[1024];
        ssize_t k = read(*fd, buf, sizeof(buf));
        if (k > 0) {
            heard = true;
        } else if (k < 0 && errno == EINTR) {
            continue;
        } else if (k < 0 && errno == EAGAIN) {
            break;
        } else {
            close(*fd);
            *fd = -1;
            waitpid(pid, NULL, WNOHANG);
        }
    }
    return heard;
}

#endif
