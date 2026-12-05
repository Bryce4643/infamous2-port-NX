#pragma once
#include <stddef.h>
#include <stdint.h>
enum { HZ_LOG_CAPACITY = 128 * 1024 };
typedef struct hz_log_sink hz_log_sink;
/* The caller owns the descriptor for the lifetime of the sink. */
hz_log_sink *hz_log_create(int fd);
/* Switch 2 live logs: the sink keeps only the path; each flush opens the file for append, writes and closes it,
 * so another program (an FTP server) can read the file between flushes. The file is truncated once here. */
hz_log_sink *hz_log_create_path(const char *path);
void hz_log_destroy(hz_log_sink *sink);
void hz_log_append(hz_log_sink *sink, const void *bytes, size_t length);
void hz_log_flush(hz_log_sink *sink);
uint64_t hz_log_dropped(const hz_log_sink *sink);
uint64_t hz_log_errors(const hz_log_sink *sink);
