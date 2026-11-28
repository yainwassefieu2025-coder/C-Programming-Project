/* Unit tests for the line reader and message sending (over pipes/sockets). */
#include "net.h"
#include "test_util.h"

#include <sys/socket.h>
#include <unistd.h>

static void write_str(int fd, const char *text)
{
    CHECK(write(fd, text, strlen(text)) == (ssize_t)strlen(text));
}

static void test_line_reader(void)
{
    int fds[2];
    CHECK(pipe(fds) == 0);

    line_reader r;
    line_reader_init(&r, fds[0]);
    char line[PROTO_MAX_LINE];

    write_str(fds[1], "JOIN alice\nBID 10\r\n");
    CHECK(line_reader_next(&r, line, sizeof line) == LINE_OK);
    CHECK_STR(line, "JOIN alice");
    CHECK(line_reader_has_line(&r));
    CHECK(line_reader_next(&r, line, sizeof line) == LINE_OK);
    CHECK_STR(line, "BID 10");                 /* '\r' stripped */
    CHECK(!line_reader_has_line(&r));

    /* An over-long line is reported once, then reading continues normally. */
    char big[600];
    memset(big, 'x', sizeof big);
    CHECK(write(fds[1], big, sizeof big) == (ssize_t)sizeof big);
    write_str(fds[1], "\nQUIT\n");
    CHECK(line_reader_next(&r, line, sizeof line) == LINE_TOO_LONG);
    CHECK(line_reader_next(&r, line, sizeof line) == LINE_OK);
    CHECK_STR(line, "QUIT");

    /* The longest allowed line still fits. */
    char max_line[PROTO_MAX_LINE];
    memset(max_line, 'y', PROTO_MAX_LINE - 1);
    max_line[PROTO_MAX_LINE - 1] = '\n';
    CHECK(write(fds[1], max_line, sizeof max_line) == (ssize_t)sizeof max_line);
    CHECK(line_reader_next(&r, line, sizeof line) == LINE_OK);
    CHECK(strlen(line) == PROTO_MAX_LINE - 1);

    write_str(fds[1], "partial");
    close(fds[1]);
    CHECK(line_reader_next(&r, line, sizeof line) == LINE_EOF);
    close(fds[0]);
}

static void test_send_message(void)
{
    int sv[2];
    CHECK(socketpair(AF_UNIX, SOCK_STREAM, 0, sv) == 0);

    message out = msg_highest("bob", 250);
    CHECK(net_send_message(sv[0], &out));

    line_reader r;
    line_reader_init(&r, sv[1]);
    char line[PROTO_MAX_LINE];
    CHECK(line_reader_next(&r, line, sizeof line) == LINE_OK);
    CHECK_STR(line, "HIGHEST bob 250");

    message in;
    CHECK(protocol_parse(line, &in) == ERR_NONE);
    CHECK(in.type == MSG_HIGHEST && in.amount == 250);

    close(sv[1]);
    CHECK(!net_send_message(sv[0], &out));     /* peer gone: no SIGPIPE */
    close(sv[0]);
}

int main(void)
{
    test_line_reader();
    test_send_message();
    return test_summary("net");
}
