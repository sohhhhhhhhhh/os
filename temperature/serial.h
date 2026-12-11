#ifndef TEMPERATURE_SERIAL_H
#define TEMPERATURE_SERIAL_H

#include <stddef.h>

typedef struct Serial Serial;

typedef enum { SERIAL_READER, SERIAL_WRITER } SerialMode;

Serial *serial_open(const char *port, int baud, SerialMode mode);
void serial_close(Serial *port);
/* -1: ошибка, 0: тайм-аут, >0: число байтов. */
int serial_read(Serial *port, char *bytes, size_t capacity);
int serial_write(Serial *port, const char *bytes, size_t length);
void sleep_second(void);

#endif
