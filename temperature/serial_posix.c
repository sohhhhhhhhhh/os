#include "serial.h"

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdlib.h>
#include <termios.h>
#include <time.h>
#include <unistd.h>

struct Serial { int fd; };

Serial *serial_open(const char *port, int baud, SerialMode mode)
{
    speed_t speed;
    switch (baud) {
    case 9600: speed = B9600; break;
    case 19200: speed = B19200; break;
    case 38400: speed = B38400; break;
    case 57600: speed = B57600; break;
    case 115200: speed = B115200; break;
    default: return NULL;
    }

    int access = mode == SERIAL_READER ? O_RDONLY : O_WRONLY;
    int fd = open(port, access | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) return NULL;
    struct termios config;
    if (tcgetattr(fd, &config) < 0) {
        close(fd);
        return NULL;
    }
    cfmakeraw(&config);
    config.c_cflag &= ~(CSIZE | PARENB | CSTOPB);
#ifdef CRTSCTS
    config.c_cflag &= ~CRTSCTS;
#endif
    config.c_cflag |= CS8 | CLOCAL | CREAD;
    config.c_iflag &= ~(IXON | IXOFF | IXANY);
    if (cfsetispeed(&config, speed) || cfsetospeed(&config, speed) ||
        tcsetattr(fd, TCSANOW, &config)) {
        close(fd);
        return NULL;
    }
    Serial *serial = malloc(sizeof(*serial));
    if (serial) serial->fd = fd;
    else close(fd);
    return serial;
}

void serial_close(Serial *port)
{
    if (!port) return;
    close(port->fd);
    free(port);
}

int serial_read(Serial *port, char *bytes, size_t capacity)
{
    struct pollfd input = {port->fd, POLLIN, 0};
    int ready = poll(&input, 1, 250);
    if (ready == 0 || (ready < 0 && errno == EINTR)) return 0;
    if (ready < 0 || !(input.revents & POLLIN)) return -1;
    ssize_t count = read(port->fd, bytes, capacity);
    if (count < 0 && (errno == EAGAIN || errno == EINTR)) return 0;
    return count > 0 ? (int)count : -1;
}

int serial_write(Serial *port, const char *bytes, size_t length)
{
    size_t written = 0;
    while (written < length) {
        struct pollfd output = {port->fd, POLLOUT, 0};
        int ready = poll(&output, 1, 2000);
        if (ready < 0 && errno == EINTR) continue;
        if (ready <= 0 || !(output.revents & POLLOUT)) return -1;
        ssize_t n = write(port->fd, bytes + written, length - written);
        if (n < 0 && (errno == EINTR || errno == EAGAIN)) continue;
        if (n <= 0) return -1;
        written += (size_t)n;
    }
    int result;
    do { result = tcdrain(port->fd); } while (result < 0 && errno == EINTR);
    return result;
}

void sleep_second(void)
{
    struct timespec delay = {1, 0};
    while (nanosleep(&delay, &delay) < 0 && errno == EINTR) {}
}
