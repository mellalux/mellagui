#include "eqfollow.h"

#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#include "eq.h"
#include "json.h"
#include "monitor.h"

#define TICK_MS 2000            /* how often the engine is looked at; the default output too when nothing tells of its changes */
#define FULL_MS 20000           /* ... and everything is looked at anyway (a restarted WirePlumber forgets the metadata) */
#define DUMP_MAX (8 << 20)

static const char *tool(const char *env, const char *dflt)
{
    const char *v = getenv(env);
    return v && *v ? v : dflt;
}

/* The output of a program into out (cut when it does not fit); false when it did not run or did not end well. */
static bool capture(const char *const argv[], char *out, size_t n)
{
    int fds[2];
    if (pipe(fds) < 0)
        return false;
    pid_t pid = fork();
    if (pid < 0) {
        close(fds[0]);
        close(fds[1]);
        return false;
    }
    if (pid == 0) {
        dup2(fds[1], 1);
        close(fds[0]);
        close(fds[1]);
        alarm(5);                                                   /* (a sound server that hangs) */
        execvp(argv[0], (char *const *)argv);
        _exit(127);
    }
    close(fds[1]);
    size_t len = 0;
    char rest[4096];
    for (;;) {
        ssize_t k = len + 1 < n ? read(fds[0], out + len, n - 1 - len) : read(fds[0], rest, sizeof(rest));
        if (k <= 0)
            break;
        if (len + 1 < n)
            len += (size_t)k;
    }
    out[len] = 0;
    close(fds[0]);
    int st = 0;
    waitpid(pid, &st, 0);
    return WIFEXITED(st) && WEXITSTATUS(st) == 0;
}

/* The value of `key` of the object `id` in `pw-metadata`'s listing: "update: id:0 key:'K' value:'V' type:'T'". */
static bool meta_value(const char *list, int id, const char *key, char *out, size_t n)
{
    char head[128];
    snprintf(head, sizeof(head), "id:%d key:'%s' value:'", id, key);
    const char *p = strstr(list, head);
    if (!p)
        return false;
    p += strlen(head);
    const char *end = strstr(p, "' type:");
    if (!end)
        return false;
    snprintf(out, n, "%.*s", (int)(end - p), p);
    return true;
}

static bool default_sink(char *out, size_t n)
{
    static char list[16384];
    const char *argv[] = { tool("MELLAGUI_PWMETADATA", "pw-metadata"), "-n", "default", NULL };
    char value[600];
    out[0] = 0;
    if (!capture(argv, list, sizeof(list)) || !meta_value(list, 0, "default.audio.sink", value, sizeof(value)))
        return false;
    struct json *j = json_parse(value);
    snprintf(out, n, "%s", json_str(j, "name", ""));
    json_free(j);
    return out[0] != 0;
}

static void meta_set(int id, const char *key, const char *value)
{
    char ids[16], sink[256];
    snprintf(ids, sizeof(ids), "%d", id);
    const char *prog = tool("MELLAGUI_PWMETADATA", "pw-metadata");
    const char *set[] = { prog, "-n", "filters", ids, key, value, "Spa:String:JSON", NULL };
    const char *del[] = { prog, "-n", "filters", "-d", ids, key, NULL };
    capture(value ? set : del, sink, sizeof(sink));
}

static struct json *node_props(struct json *obj)
{
    return strcmp(json_str(obj, "type", ""), "PipeWire:Interface:Node") ? NULL : json_get(json_get(obj, "info"), "props");
}

/* One look at the sound server, the metadata changed when it does not say what it should. False when the equalizer's node is not there (yet). */
static bool follow_once(const char *sink)
{
    static char *dump;
    static char list[16384];
    if (!dump && !(dump = malloc(DUMP_MAX)))
        return false;
    const char *argv[] = { tool("MELLAGUI_PWDUMP", "pw-dump"), NULL };
    if (!capture(argv, dump, DUMP_MAX))
        return false;
    struct json *all = json_parse(dump);
    int eq = 0, out = 0;
    char target[600] = "";
    for (struct json *o = all ? all->child : NULL; o; o = o->next) {
        struct json *p = node_props(o);
        const char *name = json_str(p, "node.name", "");
        if (!strcmp(name, "mellagui_eq"))
            eq = (int)json_num(o, "id", 0);
        else if (*sink && !strcmp(name, sink) && !strcmp(json_str(p, "media.class", ""), "Audio/Sink")) {
            struct json *smart = json_get(p, "filter.smart");
            if (smart && (smart->type == JSON_BOOL ? smart->b : !strcmp(json_str(p, "filter.smart", ""), "true"))) {
                out = (int)json_num(o, "id", 0);
                snprintf(target, sizeof(target), "%s", json_str(p, "filter.smart.target", ""));
            }
        }
    }
    json_free(all);
    if (!eq)
        return false;
    const char *lv[] = { tool("MELLAGUI_PWMETADATA", "pw-metadata"), "-n", "filters", NULL };
    if (!capture(lv, list, sizeof(list)))
        return true;
    char have[600] = "";
    bool set = meta_value(list, eq, "filter.smart.target", have, sizeof(have));
    if (out && *target) {
        static const char after[] = "[\"mellagui-eq\"]";
        char cur[600] = "";
        if (!meta_value(list, out, "filter.smart.after", cur, sizeof(cur)) || strcmp(cur, after))
            meta_set(out, "filter.smart.after", after);             /* (the order first: the equalizer is not moved twice) */
        if (!set || strcmp(have, target))
            meta_set(eq, "filter.smart.target", target);
    } else if (set) {
        meta_set(eq, "filter.smart.target", NULL);
    }
    return true;
}

int eq_follow_run(void)
{
    signal(SIGCHLD, SIG_DFL);
    int engine = eq_engine_pid();
    if (engine <= 0)
        return 0;
    const char *rt = getenv("XDG_RUNTIME_DIR");
    char lock[PATH_MAX];
    snprintf(lock, sizeof(lock), "%s/mellagui-eq-follow-%d.lock", rt && *rt ? rt : "/tmp", engine);
    int fd = open(lock, O_RDWR | O_CREAT | O_CLOEXEC, 0600);
    if (fd < 0 || flock(fd, LOCK_EX | LOCK_NB) != 0)
        return 0;                                                   /* this filter has its follower */
    char last[256] = "";
    bool done = false, heard = false;
    int mon = -1;
    const char *watch[] = { tool("MELLAGUI_PWMETADATA", "pw-metadata"), "-m", "-n", "default", NULL };
    pid_t mon_pid = monitor_start(watch, &mon);
    long long full_at = 0;
    for (int tries = 0; eq_engine_pid() == engine; tries++) {
        struct timespec ts;
        clock_gettime(CLOCK_MONOTONIC, &ts);
        long long now = (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
        bool full = now >= full_at;
        if (!done || full || heard || mon < 0) {
            char sink[256];
            default_sink(sink, sizeof(sink));
            if (!done || full || strcmp(sink, last)) {
                snprintf(last, sizeof(last), "%s", sink);
                done = follow_once(sink);
                full_at = now + FULL_MS;
            }
        }
        struct pollfd p = { .fd = mon, .events = POLLIN };          /* (a -1 is only waited out) */
        poll(&p, 1, !done && tries < 10 ? 300 : TICK_MS);           /* (the filter's node appears a moment after its process) */
        heard = monitor_heard(mon_pid, &mon);
    }
    unlink(lock);
    return 0;
}
