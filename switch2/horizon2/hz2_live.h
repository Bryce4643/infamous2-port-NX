/* Live logs for testing over FTP while the program runs.
 *
 * Files in the log folder:
 *   <name>.log   appended about once a second; rotated to <name>.1.log past HZ2_LOG_ROTATE bytes
 *   status.txt   rewritten each second by the status callback (fps, phase, memory, ...)
 *   cmd.txt      polled each second: written over FTP, one "key=value" or "key" per line; each line
 *                goes to the command callback, the file is then deleted and the lines acknowledged
 *                in the log ("[cmd] ...")
 *
 * Each flush opens the file, appends with one write and closes it again, so an FTP client can read
 * the files between flushes and nothing stays locked. A failed open keeps the text for the next
 * flush. hz2_live_flush_now() writes synchronously (crash and exit paths).
 */
#pragma once
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define HZ2_LOG_ROTATE (16u << 20)

/* Writes status.txt: fill buf (at most cap bytes) and return the length. */
typedef size_t (*hz2_status_fn)(char *buf, size_t cap);
/* Handles one cmd.txt line; value is NULL for a bare key. Return 0 when it was understood. */
typedef int (*hz2_command_fn)(const char *key, const char *value);

/* folder: e.g. "sdmc:/switch/inf2probe/logs" (created); name: log file stem. */
int  hz2_live_start(const char *folder, const char *name, hz2_status_fn status, hz2_command_fn command);
void hz2_live_stop(void);
void hz2_log(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
void hz2_vlog(const char *fmt, va_list args);
void hz2_live_flush_now(void);
/* Seconds since hz2_live_start, as a double. */
double hz2_live_time(void);

#ifdef __cplusplus
}
#endif
