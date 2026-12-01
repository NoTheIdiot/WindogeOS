#ifndef WINDOGEOS_TLS_H
#define WINDOGEOS_TLS_H

#include <stddef.h>

int tls_connect(const char *hostname);
int tls_write(const void *buffer, size_t length);
int tls_read(void *buffer, size_t capacity);
void tls_close(void);

#endif
