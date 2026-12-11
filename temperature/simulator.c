#include "common.h"
#include "serial.h"

#include <math.h>
#include <string.h>

int main(int argc, char **argv)
{
    int use_port = argc == 5 && strcmp(argv[1], "--port") == 0;
    if (!use_port && argc != 2) {
        fputs("Usage: temperature_sim [--port PORT BAUD] COUNT\n", stderr);
        return 2;
    }
    int count = positive(argv[use_port ? 4 : 1]);
    if (!count) fail("Expected a positive sample count");
    Serial *port = NULL;
    if (use_port) {
        int baud = positive(argv[3]);
        if (!baud) fail("Expected a positive baud rate");
        port = serial_open(argv[2], baud, SERIAL_WRITER);
        if (!port) fail("Cannot open or configure serial port");
    }

    int result = 0;
    for (int i = 0; i < count; ++i) {
        char line[32];
        int length = snprintf(line, sizeof(line), "%.2f\n", 21.0 + 2.0 * sin(i / 8.0));
        if (port ? serial_write(port, line, (size_t)length) < 0
                 : fputs(line, stdout) == EOF || fflush(stdout) == EOF) {
            fputs("Cannot send temperature\n", stderr);
            result = 1;
            break;
        }
        if (i + 1 < count) sleep_second();
    }
    serial_close(port);
    return result;
}
