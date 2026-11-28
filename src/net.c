/*
 * net.c - Socket helpers and a line reader.
 */
#include "net.h"

#include <errno.h>
#include <netdb.h>
#include <netinet/in.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <unistd.h>

void line_reader_init(line_reader *reader, int fd)
{
    reader->fd = fd;
    reader->len = 0;
    reader->discarding = false;
}

bool line_reader_has_line(const line_reader *reader)
{
    return memchr(reader->buf, '\n', reader->len) != NULL;
}

line_status line_reader_next(line_reader *reader, char *out, size_t size)
{
    for (;;) {
        char *newline = memchr(reader->buf, '\n', reader->len);
        if (newline != NULL) {
            size_t line_len = (size_t)(newline - reader->buf);
            size_t consumed = line_len + 1;
            line_status status = LINE_OK;

            if (reader->discarding) {
                /* End of an over-long line: report it once. */
                reader->discarding = false;
                status = LINE_TOO_LONG;
            } else {
                if (line_len > 0 && reader->buf[line_len - 1] == '\r')
                    --line_len;
                if (line_len >= size) {
                    status = LINE_TOO_LONG;
                } else {
                    memcpy(out, reader->buf, line_len);
                    out[line_len] = '\0';
                }
            }
            memmove(reader->buf, reader->buf + consumed, reader->len - consumed);
            reader->len -= consumed;
            return status;
        }

        if (reader->len == sizeof reader->buf) {
            /* Buffer full without a newline: drop it and skip to the end. */
            reader->discarding = true;
            reader->len = 0;
        }

        ssize_t n = read(reader->fd, reader->buf + reader->len,
                         sizeof reader->buf - reader->len);
        if (n == 0)
            return LINE_EOF;
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return LINE_IO_ERROR;
        }
        reader->len += (size_t)n;
    }
}

int net_listen(uint16_t port, int backlog)
{
    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0)
        return -1;

    int yes = 1;
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof addr);
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(port);

    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &yes, sizeof yes) < 0 ||
        bind(fd, (struct sockaddr *)&addr, sizeof addr) < 0 ||
        listen(fd, backlog) < 0) {
        int saved = errno;
        close(fd);
        errno = saved;
        return -1;
    }
    return fd;
}

int net_connect(const char *host, const char *port)
{
    struct addrinfo hints;
    struct addrinfo *results = NULL;
    memset(&hints, 0, sizeof hints);
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;

    if (getaddrinfo(host, port, &hints, &results) != 0)
        return -1;

    int fd = -1;
    for (struct addrinfo *ai = results; ai != NULL; ai = ai->ai_next) {
        fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
        if (fd < 0)
            continue;
        if (connect(fd, ai->ai_addr, ai->ai_addrlen) == 0)
            break;
        close(fd);
        fd = -1;
    }
    freeaddrinfo(results);
    return fd;
}

bool net_send_all(int fd, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t n = send(fd, data, len, MSG_NOSIGNAL);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return false;
        }
        data += n;
        len -= (size_t)n;
    }
    return true;
}

bool net_send_message(int fd, const message *msg)
{
    char buf[PROTO_MAX_LINE];
    int n = protocol_format(msg, buf, sizeof buf);
    return n > 0 && net_send_all(fd, buf, (size_t)n);
}
