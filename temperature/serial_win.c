#include "serial.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

struct Serial { HANDLE handle; };

Serial *serial_open(const char *port, int baud, SerialMode mode)
{
    const char prefix[] = "\\\\.\\";
    char path[256];
    int length = snprintf(path, sizeof(path), "%s%s",
                          strncmp(port, prefix, sizeof(prefix) - 1) == 0 ? "" : prefix, port);
    if (length < 0 || (size_t)length >= sizeof(path)) return NULL;
    DWORD access = mode == SERIAL_READER ? GENERIC_READ : GENERIC_WRITE;
    HANDLE handle = CreateFileA(path, access, 0, NULL,
                                OPEN_EXISTING, 0, NULL);
    if (handle == INVALID_HANDLE_VALUE) return NULL;
    DCB config = {0};
    config.DCBlength = sizeof(config);
    if (!GetCommState(handle, &config)) {
        CloseHandle(handle);
        return NULL;
    }
    config.BaudRate = (DWORD)baud;
    config.ByteSize = 8;
    config.Parity = NOPARITY;
    config.StopBits = ONESTOPBIT;
    config.fBinary = TRUE;
    config.fParity = FALSE;
    config.fOutxCtsFlow = config.fOutxDsrFlow = config.fDsrSensitivity = FALSE;
    config.fInX = config.fOutX = FALSE;
    config.fDtrControl = DTR_CONTROL_ENABLE;
    config.fRtsControl = RTS_CONTROL_ENABLE;
    COMMTIMEOUTS timeouts = {0};
    timeouts.ReadIntervalTimeout = MAXDWORD;
    timeouts.ReadTotalTimeoutMultiplier = MAXDWORD;
    timeouts.ReadTotalTimeoutConstant = 250;
    timeouts.WriteTotalTimeoutConstant = 2000;
    if (!SetCommState(handle, &config) || !SetCommTimeouts(handle, &timeouts)) {
        CloseHandle(handle);
        return NULL;
    }
    Serial *serial = malloc(sizeof(*serial));
    if (serial) serial->handle = handle;
    else CloseHandle(handle);
    return serial;
}

void serial_close(Serial *port)
{
    if (!port) return;
    CloseHandle(port->handle);
    free(port);
}

int serial_read(Serial *port, char *bytes, size_t capacity)
{
    DWORD count = 0;
    if (!ReadFile(port->handle, bytes, (DWORD)capacity, &count, NULL)) return -1;
    return (int)count;
}

int serial_write(Serial *port, const char *bytes, size_t length)
{
    size_t written = 0;
    while (written < length) {
        DWORD n = 0;
        if (!WriteFile(port->handle, bytes + written, (DWORD)(length - written), &n, NULL)
            || n == 0) return -1;
        written += n;
    }
    return 0;
}

void sleep_second(void) { Sleep(1000); }
