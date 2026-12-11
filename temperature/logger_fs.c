#include "logger_interface.h"
#include "common.h"

#include <inttypes.h>
#include <math.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#ifdef _WIN32
#include <direct.h>
#include <io.h>
#else
#include <unistd.h>
#endif

enum { SLOT_WIDTH = 128 };

struct Log {
    FILE *stream;
    LogKind kind;
    size_t slots, head, count;
    size_t next_write;
    int64_t first_entry_time, last_time;
};

typedef struct {
    double sum;
    size_t count;
} LogAverage;

void make_log_directory(const char *path)
{
#ifdef _WIN32
    int result = _mkdir(path);
#else
    int result = mkdir(path, 0777);
#endif
    if (result != 0 && errno != EEXIST) fail("Cannot create log directory");
}

static void padded(char out[SLOT_WIDTH], const char *row, const char *suffix)
{
    size_t length = strlen(row);
    size_t suffix_length = strlen(suffix);
    if (length + suffix_length >= SLOT_WIDTH) fail("Log row exceeds slot size");
    memset(out, ' ', SLOT_WIDTH);
    memcpy(out, row, length);
    memcpy(out + length, suffix, suffix_length);
    out[SLOT_WIDTH - 1] = '\n';
}

static long offset(size_t slot)
{
    if (slot >= LONG_MAX / SLOT_WIDTH) fail("Log file is too large");
    return (long)(slot + 1) * SLOT_WIDTH;
}

static void read_slot(Log *file, size_t slot, char row[SLOT_WIDTH + 1])
{
    if (fseek(file->stream, offset(slot), SEEK_SET) ||
        fread(row, 1, SLOT_WIDTH, file->stream) != SLOT_WIDTH ||
        row[SLOT_WIDTH - 1] != '\n') fail("Cannot read log slot");
    row[SLOT_WIDTH] = '\0';
}

static void write_slot(Log *file, size_t slot, const char row[SLOT_WIDTH])
{
    if (fseek(file->stream, offset(slot), SEEK_SET) ||
        fwrite(row, 1, SLOT_WIDTH, file->stream) != SLOT_WIDTH ||
        fflush(file->stream) != 0) fail("Cannot write log slot");
}

static void write_block(FILE *stream, const char row[SLOT_WIDTH])
{
    if (fwrite(row, 1, SLOT_WIDTH, stream) != SLOT_WIDTH) fail("Cannot write log file");
}

static int64_t timestamp(const char *row);
static void restore_log(Log *log);
static void swap_file_parts(Log *log);

Log *init_log(const char *directory, const char *name, LogKind kind)
{
    Log *file = calloc(1, sizeof(*file));
    if (!file) fail("Out of memory");
    file->kind = kind;
    const char *columns = kind == LOG_RAW
        ? "unix_seconds,celsius,utc"
        : "unix_seconds,sum,count,mean_celsius,period_start_utc";
    size_t path_size = strlen(directory) + strlen(name) + 2;
    char *path = malloc(path_size);
    if (!path) fail("Out of memory");
    snprintf(path, path_size, "%s/%s", directory, name);
    char header_row[SLOT_WIDTH];
    padded(header_row, columns, ",slot_padding");
    file->stream = fopen(path, "r+b");
    if (!file->stream && errno == ENOENT) {
        file->stream = fopen(path, "w+b");
        if (file->stream) write_block(file->stream, header_row);
    }
    if (!file->stream) fail("Cannot open log file");

    free(path);
    char first[SLOT_WIDTH];
    if (fseek(file->stream, 0, SEEK_SET) ||
        fread(first, 1, SLOT_WIDTH, file->stream) != SLOT_WIDTH)
        fail("Cannot read log header");
    int update_header = memcmp(first, header_row, SLOT_WIDTH) != 0;
    if (update_header) {
        char legacy_columns[SLOT_WIDTH], legacy_header[SLOT_WIDTH];
        int length = snprintf(legacy_columns, sizeof(legacy_columns),
                              "demo_%s", columns);
        if (length < 0 || (size_t)length >= sizeof(legacy_columns))
            fail("Invalid log header length");
        padded(legacy_header, legacy_columns, ",slot_padding");
        if (memcmp(first, legacy_header, SLOT_WIDTH) != 0)
            fail("Incompatible log format. Use a new directory");
    }
    if (fseek(file->stream, 0, SEEK_END)) fail("Cannot seek in log");
    long length = ftell(file->stream);
    if (length < SLOT_WIDTH || length % SLOT_WIDTH)
        fail("Incomplete log slot");
    file->slots = (size_t)(length / SLOT_WIDTH - 1);
    restore_log(file);
    if (update_header) {
        if (fseek(file->stream, 0, SEEK_SET)) fail("Cannot seek to log header");
        write_block(file->stream, header_row);
        if (fflush(file->stream)) fail("Cannot flush log header");
    }
    if (file->count != file->slots) swap_file_parts(file);
    file->next_write = file->head ? file->head : file->slots;
    if (file->slots) {
        char row[SLOT_WIDTH + 1];
        read_slot(file, 0, row);
        file->first_entry_time = timestamp(row);
    }
    return file;
}

static int64_t timestamp(const char *row)
{
    if (row[0] == ' ') return -1;
    char *end;
    errno = 0;
    intmax_t value = strtoimax(row, &end, 10);
    if (errno || end == row || *end != ',' || value < 0 || value > INT64_MAX)
        fail("Invalid timestamp in log slot");
    return (int64_t)value;
}

static void restore_log(Log *file)
{
    if (!file->slots) return;
    int64_t *times = calloc(file->slots, sizeof(*times));
    if (!times) fail("Out of memory");
    char row[SLOT_WIDTH + 1];
    for (size_t i = 0; i < file->slots; ++i) {
        read_slot(file, i, row);
        times[i] = timestamp(row);
        if (times[i] >= 0) ++file->count;
    }
    for (size_t i = 0; i < file->slots; ++i) {
        size_t next = (i + 1) % file->slots;
        if (times[next] >= 0 && (times[i] < 0 || times[i] > times[next]))
            file->head = next;
    }
    int64_t previous = -1;
    for (size_t i = 0; i < file->slots; ++i) {
        size_t slot = (file->head + i) % file->slots;
        if (i < file->count) {
            if (times[slot] < 0 || times[slot] < previous) fail("Invalid ring order");
            previous = times[slot];
        } else if (times[slot] >= 0) {
            fail("Non-contiguous ring. Use a new log directory");
        }
    }
    file->last_time = previous;
    free(times);
}

static void write_log_row(Log *file, int64_t time, const char *row, int64_t max_period)
{
    if (file->count && time < file->last_time) fail("Clock moved backwards");
    char line[SLOT_WIDTH];
    padded(line, row, ",");

    int at_end = file->next_write == file->slots;
    if (at_end && file->slots && time - file->first_entry_time > max_period)
        file->next_write = 0;

    size_t position = file->next_write;
    write_slot(file, position, line);
    if (position == 0) file->first_entry_time = time;
    ++file->next_write;
    if (position == file->slots) {
        ++file->slots;
        ++file->count;
    }
    file->head = file->next_write == file->slots ? 0 : file->next_write;
    file->last_time = time;
}

void delete_old_entries(Log *file, int64_t now, int64_t max_period)
{
    char row[SLOT_WIDTH + 1];
    while (file->count) {
        read_slot(file, file->head, row);
        if (timestamp(row) >= now - max_period) break;
        file->head = (file->head + 1) % file->slots;
        --file->count;
    }

    swap_file_parts(file);
    if (file->count) {
        read_slot(file, 0, row);
        file->first_entry_time = timestamp(row);
    }
    file->next_write = file->slots;
}

static LogAverage get_avg_log(Log *file, int64_t now, int64_t period)
{
    LogAverage result = {0};
    for (size_t i = 0; i < file->count; ++i) {
        char row[SLOT_WIDTH + 1];
        read_slot(file, (file->head + i) % file->slots, row);
        int64_t time = timestamp(row);
        if (time < now - period || time > now) continue;

        double value;
        const char *fields = strchr(row, ',') + 1;
        if (file->kind == LOG_AVERAGE) {
            const char *count_field = strchr(fields, ',');
            const char *mean_field = count_field ? strchr(count_field + 1, ',') : NULL;
            if (!mean_field) fail("Invalid average log row");
            fields = mean_field + 1;
        }
        char *end;
        value = strtod(fields, &end);
        if (end == fields || *end != ',' || !isfinite(value))
            fail("Invalid temperature in log row");
        result.sum += value;
        ++result.count;
    }
    return result;
}

static void timestamp_text(int64_t time, char text[32])
{
    time_t value = (time_t)time;
    const struct tm *date = gmtime(&value);
    if (!date || !strftime(text, 32, "%Y-%m-%dT%H:%M:%SZ", date))
        fail("Invalid timestamp");
}

void write_log(Log *log, int64_t now, double value, int64_t max_period)
{
    char stamp[32], row[SLOT_WIDTH];
    timestamp_text(now, stamp);
    int length = snprintf(row, sizeof(row), "%" PRId64 ",%.17g,%s", now, value, stamp);
    if (length < 0 || (size_t)length >= sizeof(row)) fail("Raw row too long");
    write_log_row(log, now, row, max_period);
}

int write_log_with_avg(Log *dest, Log *source, int64_t now,
                              int64_t period, int64_t max_keep)
{
    LogAverage average = get_avg_log(source, now, period);
    if (!average.count) return 0;

    char stamp[32], row[SLOT_WIDTH];
    timestamp_text(now, stamp);
    int length = snprintf(row, sizeof(row), "%" PRId64 ",%.17g,%zu,%.17g,%s",
                          now, average.sum, average.count,
                          average.sum / average.count, stamp);
    if (length < 0 || (size_t)length >= sizeof(row)) fail("Average row too long");
    write_log_row(dest, now, row, max_keep);
    return 1;
}

static void swap_file_parts(Log *file)
{
    if (!file->head && file->count == file->slots) return;

    size_t right_count = file->slots - file->head;
    if (right_count > file->count) right_count = file->count;
    size_t left_count = file->count - right_count;
    char *left = NULL;
    if (left_count) {
        left = malloc(left_count * SLOT_WIDTH);
        if (!left) fail("Out of memory");
        if (fseek(file->stream, offset(0), SEEK_SET) ||
            fread(left, SLOT_WIDTH, left_count, file->stream) != left_count)
            fail("Cannot save the first part of the log");
    }

    // Копируем правую часть вперёд по строкам, затем дописываем левую.
    if (file->head) {
        for (size_t i = 0; i < right_count; ++i) {
            char row[SLOT_WIDTH + 1];
            read_slot(file, file->head + i, row);
            write_slot(file, i, row);
        }
    }
    if (left_count) {
        if (fseek(file->stream, offset(right_count), SEEK_SET) ||
            fwrite(left, SLOT_WIDTH, left_count, file->stream) != left_count)
            fail("Cannot restore the first part of the log");
        free(left);
    }

    if (fflush(file->stream)) fail("Cannot flush log");
    if (file->count < file->slots) {
        long length = offset(file->count);
#ifdef _WIN32
        if (_chsize_s(_fileno(file->stream), length)) fail("Cannot truncate log");
#else
        if (ftruncate(fileno(file->stream), length)) fail("Cannot truncate log");
#endif
    }
    file->head = 0;
    file->slots = file->count;
}

void deinit_log(Log *file)
{
    swap_file_parts(file);
    if (fclose(file->stream)) fail("Cannot close log");
    free(file);
}
