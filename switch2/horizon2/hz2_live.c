/* Live logs for testing over FTP: see hz2_live.h. */
#include "hz2_live.h"
#include <switch.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

#define HZ2_BUF (1u << 20)        /* text waiting for the next flush; more is counted as dropped */
#define HZ2_STATUS_CAP 4096

static Mutex s_lock;
static char *s_buf;
static size_t s_used;
static uint64_t s_dropped, s_write_failures;
static char s_log_path[256], s_old_path[256], s_status_path[256], s_cmd_path[256];
static hz2_status_fn s_status;
static hz2_command_fn s_command;
static Thread s_thread;
static volatile int s_running;
static struct timespec s_t0;
static uint64_t s_log_bytes;

double hz2_live_time(void)
{
    struct timespec t;
    clock_gettime(CLOCK_MONOTONIC, &t);
    return (double)(t.tv_sec - s_t0.tv_sec) + (double)(t.tv_nsec - s_t0.tv_nsec) / 1e9;
}

void hz2_vlog(const char *fmt, va_list args)
{
    char line[1024];
    int n = snprintf(line, sizeof line, "[%9.3f] ", hz2_live_time());
    int m = vsnprintf(line + n, sizeof line - (size_t)n - 1, fmt, args);
    if (m < 0) return;
    size_t len = (size_t)n + ((size_t)m < sizeof line - (size_t)n - 1 ? (size_t)m : sizeof line - (size_t)n - 2);
    if (len == 0 || line[len - 1] != '\n') line[len++] = '\n';
    mutexLock(&s_lock);
    if (s_buf && s_used + len <= HZ2_BUF) {
        memcpy(s_buf + s_used, line, len);
        s_used += len;
    } else {
        s_dropped += len;
    }
    mutexUnlock(&s_lock);
}

void hz2_log(const char *fmt, ...)
{
    va_list args;
    va_start(args, fmt);
    hz2_vlog(fmt, args);
    va_end(args);
}

/* Appends the buffered text with one fopen/fwrite/fclose. The buffer is swapped out under the lock
 * so loggers never wait on the SD card. */
static void flush_log(void)
{
    static char *out;
    size_t n;
    if (!out) out = malloc(HZ2_BUF);
    if (!out) return;
    mutexLock(&s_lock);
    n = s_used;
    if (n) memcpy(out, s_buf, n);
    s_used = 0;
    mutexUnlock(&s_lock);
    if (!n) return;

    if (s_log_bytes + n > HZ2_LOG_ROTATE) {
        remove(s_old_path);                  /* rename over an existing file fails on Horizon */
        rename(s_log_path, s_old_path);
        s_log_bytes = 0;
    }
    FILE *f = fopen(s_log_path, "ab");
    if (f && fwrite(out, 1, n, f) == n) {
        s_log_bytes += n;
        fclose(f);
        return;
    }
    if (f) fclose(f);
    ++s_write_failures;
    /* Put the text back in front of anything logged since, if it fits; else it is dropped. */
    mutexLock(&s_lock);
    if (n + s_used <= HZ2_BUF) {
        memmove(s_buf + n, s_buf, s_used);
        memcpy(s_buf, out, n);
        s_used += n;
    } else {
        s_dropped += n;
    }
    mutexUnlock(&s_lock);
}

static void write_status(void)
{
    static char buf[HZ2_STATUS_CAP];
    if (!s_status) return;
    int head = snprintf(buf, sizeof buf, "t=%.1f s\nlog_dropped_bytes=%llu\nlog_write_failures=%llu\n",
                        hz2_live_time(), (unsigned long long)s_dropped, (unsigned long long)s_write_failures);
    size_t n = (size_t)head + s_status(buf + head, sizeof buf - (size_t)head);
    FILE *f = fopen(s_status_path, "wb");
    if (!f) return;
    fwrite(buf, 1, n, f);
    fclose(f);
}

static void poll_commands(void)
{
    char text[4096];
    FILE *f = fopen(s_cmd_path, "rb");
    if (!f) return;
    size_t n = fread(text, 1, sizeof text - 1, f);
    fclose(f);
    remove(s_cmd_path);
    text[n] = 0;
    for (char *line = strtok(text, "\r\n"); line; line = strtok(NULL, "\r\n")) {
        while (*line == ' ' || *line == '\t') ++line;
        if (!*line || *line == '#') continue;
        char *eq = strchr(line, '=');
        const char *value = NULL;
        if (eq) { *eq = 0; value = eq + 1; }
        int rc = s_command ? s_command(line, value) : -1;
        hz2_log("[cmd] %s%s%s -> %s", line, value ? "=" : "", value ? value : "", rc == 0 ? "ok" : "not understood");
    }
}

static void live_thread(void *arg)
{
    (void)arg;
    while (s_running) {
        svcSleepThread(1000000000ull);
        poll_commands();
        flush_log();
        write_status();
    }
}

void hz2_live_flush_now(void)
{
    flush_log();
    write_status();
}

static void make_dirs(const char *path)
{
    char tmp[256];
    snprintf(tmp, sizeof tmp, "%s", path);
    for (char *p = tmp + 6; *p; ++p)           /* past "sdmc:/" */
        if (*p == '/') { *p = 0; mkdir(tmp, 0777); *p = '/'; }
    mkdir(tmp, 0777);
}

int hz2_live_start(const char *folder, const char *name, hz2_status_fn status, hz2_command_fn command)
{
    clock_gettime(CLOCK_MONOTONIC, &s_t0);
    mutexInit(&s_lock);
    s_buf = malloc(HZ2_BUF);
    if (!s_buf) return -1;
    s_status = status;
    s_command = command;
    make_dirs(folder);
    snprintf(s_log_path, sizeof s_log_path, "%s/%s.log", folder, name);
    snprintf(s_old_path, sizeof s_old_path, "%s/%s.1.log", folder, name);
    snprintf(s_status_path, sizeof s_status_path, "%s/status.txt", folder);
    snprintf(s_cmd_path, sizeof s_cmd_path, "%s/cmd.txt", folder);
    /* A fresh log per session; the previous one is kept as <name>.1.log. */
    remove(s_old_path);
    rename(s_log_path, s_old_path);
    remove(s_cmd_path);                        /* a stale command must not run at start */
    s_log_bytes = 0;
    s_running = 1;
    if (R_FAILED(threadCreate(&s_thread, live_thread, NULL, NULL, 0x10000, 0x2C, -2))) return -1;
    if (R_FAILED(threadStart(&s_thread))) { threadClose(&s_thread); return -1; }
    return 0;
}

void hz2_live_stop(void)
{
    if (!s_running) return;
    s_running = 0;
    threadWaitForExit(&s_thread);
    threadClose(&s_thread);
    hz2_live_flush_now();
}
