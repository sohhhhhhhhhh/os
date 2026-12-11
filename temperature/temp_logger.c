#include "common.h"
#include "serial.h"
#include "logger_interface.h"

#include <ctype.h>
#include <float.h>
#include <math.h>
#include <signal.h>
#include <stdatomic.h>
#include <time.h>

typedef int64_t Seconds;
enum { PERIOD_LOG2 = 3, PERIOD_LOG3 = 9,
       MAX_KEEP_LOG1 = 12, MAX_KEEP_LOG2 = 18, MAX_KEEP_LOG3 = 27 };

typedef struct {
    Log *files[3];
    Seconds log2_last_write, log3_last_write;
} Logs;

_Static_assert(ATOMIC_BOOL_LOCK_FREE == 2, "A lock-free stop flag is required");
static atomic_bool stop_requested;

static void sigint_handler(int sig)
{
    (void)sig;
    atomic_store_explicit(&stop_requested, 1, memory_order_relaxed);
}

static Seconds wall_time(void)
{
    time_t now = time(NULL);
    if (now == (time_t)-1) fail("Cannot read clock");
    return (Seconds)now;
}

static void delete_old_logs_entries(Logs *logs, Seconds now)
{
    delete_old_entries(logs->files[0], now, MAX_KEEP_LOG1);
    delete_old_entries(logs->files[1], now, MAX_KEEP_LOG2);
    delete_old_entries(logs->files[2], now, MAX_KEEP_LOG3);
}

static void update_averages(Logs *logs, Seconds now)
{
    if (now - logs->log2_last_write >= PERIOD_LOG2 &&
        write_log_with_avg(logs->files[1], logs->files[0], now, PERIOD_LOG2, MAX_KEEP_LOG2))
        logs->log2_last_write = now;

    if (now - logs->log3_last_write >= PERIOD_LOG3 &&
        write_log_with_avg(logs->files[2], logs->files[1], now, PERIOD_LOG3, MAX_KEEP_LOG3))
        logs->log3_last_write = now;
}

static int parse_temperature(const char *line, double *value)
{
    char *end;
    errno = 0;
    double parsed = strtod(line, &end);
    if (end == line || errno || !isfinite(parsed) || fabs(parsed) > FLT_MAX) {
        fputs("Skipped invalid temperature line\n", stderr);
        return 0;
    }
    while (isspace((unsigned char)*end)) ++end;
    if (*end) {
        fputs("Skipped invalid temperature line\n", stderr);
        return 0;
    }
    *value = parsed;
    return 1;
}

typedef struct {
    Serial *port;
    char bytes[256];
    int next, count;
    size_t bytes_read;
} Reader;

static int read_value(Reader *reader, double *value)
{
    char line[129];
    size_t length = 0;
    int damaged = 0;

    while (!atomic_load_explicit(&stop_requested, memory_order_relaxed)) {
        if (reader->next == reader->count) {
            reader->next = 0;
            reader->count = serial_read(reader->port, reader->bytes, sizeof(reader->bytes));
            if (atomic_load_explicit(&stop_requested, memory_order_relaxed)) return 0;
            if (reader->count < 0) return -1;
            if (reader->count == 0) continue;
            reader->bytes_read += (size_t)reader->count;
        }

        char byte = reader->bytes[reader->next++];
        if (byte == '\n') {
            if (damaged) {
                fputs("Skipped damaged serial line\n", stderr);
                return 0;
            }
            line[length] = '\0';
            return parse_temperature(line, value);
        }
        if (byte == '\0' || length == sizeof(line) - 1)
            damaged = 1;
        if (!damaged) line[length++] = byte;
    }
    return 0;
}

static int run_port(Logs *logs, Serial *port)
{
    Reader reader = {.port = port};
    size_t samples = 0;
    int status = 0;
    while (!atomic_load_explicit(&stop_requested, memory_order_relaxed)) {
        double value;
        int result = read_value(&reader, &value);
        if (result < 0) {
            fputs("Serial read failed\n", stderr);
            status = 1;
            break;
        }
        if (result == 0) continue;

        Seconds now = wall_time();
        write_log(logs->files[0], now, value, MAX_KEEP_LOG1);
        ++samples;
        update_averages(logs, now);
    }
    fprintf(stderr, "Serial input: %zu bytes, %zu temperatures logged\n",
            reader.bytes_read, samples);
    return status;
}

int main(int argc, char **argv)
{
    if (argc != 3) {
        fputs("Usage: temp_logger DEVICE LOG_PATH\n", stderr);
        return 2;
    }
    if (signal(SIGINT, sigint_handler) == SIG_ERR || signal(SIGTERM, sigint_handler) == SIG_ERR)
        fail("Cannot install stop handlers");

    const int baud = 9600;
    Serial *port = serial_open(argv[1], baud, SERIAL_READER);
    if (!port) fail("Cannot open or configure serial port");

    Logs logs = {0};
    const char *directory = argv[2];
    make_log_directory(directory);
    logs.files[0] = init_log(directory, "raw.csv", LOG_RAW);
    logs.files[1] = init_log(directory, "hourly.csv", LOG_AVERAGE);
    logs.files[2] = init_log(directory, "daily.csv", LOG_AVERAGE);

    Seconds now = wall_time();
    delete_old_logs_entries(&logs, now);
    logs.log2_last_write = logs.log3_last_write = now;

    int result = run_port(&logs, port);

    for (size_t i = 0; i < 3; ++i) deinit_log(logs.files[i]);
    serial_close(port);
    return result;
}
