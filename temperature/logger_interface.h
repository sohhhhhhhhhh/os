#ifndef TEMPERATURE_LOGGER_INTERFACE_H
#define TEMPERATURE_LOGGER_INTERFACE_H

#include <stdint.h>

typedef struct Log Log;
typedef enum { LOG_RAW, LOG_AVERAGE } LogKind;

void make_log_directory(const char *path);
Log *init_log(const char *directory, const char *name, LogKind kind);
void write_log(Log *log, int64_t now, double value, int64_t max_period);
int write_log_with_avg(Log *dest, Log *source, int64_t now,
                       int64_t period, int64_t max_keep);
void delete_old_entries(Log *log, int64_t now, int64_t max_period);
void deinit_log(Log *log);

#endif
