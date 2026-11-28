/*
 * net.h - Small helpers around POSIX sockets shared by server and client:
 * opening sockets, sending whole messages and reading newline-terminated
 * lines safely (over-long lines are detected and skipped).
 */
#ifndef AUCTION_NET_H
#define AUCTION_NET_H

#include "protocol.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef enum {
    LINE_OK,        /* a complete line was copied to the output buffer   */
    LINE_TOO_LONG,  /* a line longer than the limit was read and dropped */
    LINE_EOF,       /* the peer closed the connection                    */
    LINE_IO_ERROR   /* read() failed                                     */
} line_status;

/* Buffers bytes from a file descriptor and hands them out line by line. */
typedef struct {
    int fd;
    char buf[PROTO_MAX_LINE];
    size_t len;
    bool discarding;   /* inside an over-long line, skipping to its end */
} line_reader;

void line_reader_init(line_reader *reader, int fd);

/* Blocks until a full line is available. The newline (and a preceding
 * '\r') is removed. `out` should hold at least PROTO_MAX_LINE bytes. */
line_status line_reader_next(line_reader *reader, char *out, size_t size);

/* True if a complete line is already buffered (next() will not block). */
bool line_reader_has_line(const line_reader *reader);

/* Listens on all IPv4 interfaces. Returns the socket or -1 (errno set). */
int net_listen(uint16_t port, int backlog);

/* Connects to host:port. Returns the socket or -1. */
int net_connect(const char *host, const char *port);

/* Sends all bytes, retrying on partial writes. Never raises SIGPIPE. */
bool net_send_all(int fd, const char *data, size_t len);

/* Formats and sends one protocol message. */
bool net_send_message(int fd, const message *msg);

#endif /* AUCTION_NET_H */
