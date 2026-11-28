/*
 * client.c - Terminal client for the Live Auction Server.
 *
 * Threads:
 *   - main thread:     reads keyboard commands and sends requests
 *   - receiver thread: reads server messages and prints them
 *
 * Both share a small `client_state` (current item, price, leader, ...)
 * protected by a mutex, which also serialises output to the terminal.
 */
#include "net.h"
#include "protocol.h"

#include <ctype.h>
#include <errno.h>
#include <poll.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define DEFAULT_HOST "127.0.0.1"
#define DEFAULT_PORT "5555"
#define POLL_INTERVAL_MS 250

typedef struct {
    int fd;
    char me[PROTO_MAX_NAME + 1];
    atomic_bool done;

    pthread_mutex_t lock;              /* guards the fields below + stdout */
    bool joined;
    bool has_item;
    char item[PROTO_MAX_ITEM_NAME + 1];
    long price;
    time_t deadline;
    bool has_leader;
    char leader[PROTO_MAX_ITEM_NAME + 1];   /* same size as message.name */
} client_state;

static time_t monotonic_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

/* Prints one line above the prompt. Caller holds the state lock. */
static void say(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    fputs("\r\033[K", stdout);         /* clear the current prompt line */
    vprintf(fmt, ap);
    fputs("\n> ", stdout);
    va_end(ap);
    fflush(stdout);
}

static const char *describe_error(const char *reason)
{
    static const struct { const char *code; const char *text; } TABLE[] = {
        {"bid_too_low", "your bid must be higher than the current price"},
        {"no_item", "no item is on sale right now"},
        {"bad_amount", "bids must be positive whole numbers"},
        {"name_taken", "that name is already in use"},
        {"bad_name", "names may only use letters, digits, '_' and '-' (max 32)"},
        {"server_full", "the server is full, try again later"},
        {"line_too_long", "that message was too long"},
    };
    for (size_t i = 0; i < sizeof TABLE / sizeof TABLE[0]; ++i) {
        if (strcmp(TABLE[i].code, reason) == 0)
            return TABLE[i].text;
    }
    return reason;
}

/* ------------------------------------------------------------------ */
/* Receiving                                                           */
/* ------------------------------------------------------------------ */

/* Updates the shared state for one server message. Lock held.
 * Returns false when the session is over. */
static bool apply_server_message(client_state *s, const message *m)
{
    time_t now = monotonic_now();
    switch (m->type) {
    case MSG_WELCOME:
        s->joined = true;
        say("Welcome, %s! Type 'help' for commands.", m->name);
        return true;

    case MSG_ITEM: {
        bool same_item = s->has_item && strcmp(s->item, m->name) == 0;
        if (!same_item) {
            snprintf(s->item, sizeof s->item, "%s", m->name);
            s->has_leader = false;
        }
        s->has_item = true;
        s->price = m->amount;
        s->deadline = now + m->seconds;
        if (same_item)
            say("Late bid! Countdown for %s reset to %d s.", m->name, m->seconds);
        else
            say(">>> Now selling: %s | price %ld | %d s left", m->name, m->amount,
                m->seconds);
        return true;
    }

    case MSG_HIGHEST:
        s->price = m->amount;
        s->has_leader = true;
        snprintf(s->leader, sizeof s->leader, "%s", m->name);
        if (strcmp(m->name, s->me) == 0)
            say("You are the highest bidder at %ld.", m->amount);
        else
            say("New highest bid: %ld by %s", m->amount, m->name);
        return true;

    case MSG_SOLD:
        s->has_item = false;
        if (strcmp(m->name, s->me) == 0)
            say("*** You won %s for %ld! ***", s->item, m->amount);
        else
            say("SOLD: %s to %s for %ld.", s->item, m->name, m->amount);
        return true;

    case MSG_UNSOLD:
        s->has_item = false;
        say("%s went unsold.", s->item);
        return true;

    case MSG_ERROR:
        if (!s->joined) {
            say("Could not join: %s", describe_error(m->reason));
            return false;
        }
        say("Rejected: %s", describe_error(m->reason));
        return true;

    case MSG_END:
        say("The auction has ended. Goodbye!");
        return false;

    default:
        return true;
    }
}

static void *receiver_thread(void *arg)
{
    client_state *s = arg;
    line_reader reader;
    line_reader_init(&reader, s->fd);
    char line[PROTO_MAX_LINE];

    for (;;) {
        line_status status = line_reader_next(&reader, line, sizeof line);
        if (status == LINE_TOO_LONG)
            continue;
        if (status != LINE_OK) {
            if (!atomic_load(&s->done)) {
                pthread_mutex_lock(&s->lock);
                say("Connection to the server was closed.");
                pthread_mutex_unlock(&s->lock);
            }
            break;
        }

        message m;
        if (protocol_parse(line, &m) != ERR_NONE || protocol_is_client_message(m.type))
            continue;                      /* ignore anything unexpected */

        pthread_mutex_lock(&s->lock);
        bool keep_going = apply_server_message(s, &m);
        pthread_mutex_unlock(&s->lock);
        if (!keep_going)
            break;
    }
    atomic_store(&s->done, true);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Keyboard commands                                                   */
/* ------------------------------------------------------------------ */

static void send_or_fail(client_state *s, const message *m)
{
    if (!net_send_message(s->fd, m)) {
        pthread_mutex_lock(&s->lock);
        say("Could not reach the server.");
        pthread_mutex_unlock(&s->lock);
        atomic_store(&s->done, true);
    }
}

static void print_help(client_state *s)
{
    pthread_mutex_lock(&s->lock);
    say("Commands:\n"
        "  <amount> or bid <amount>   place a bid, e.g. 'bid 120'\n"
        "  status                     show the current item, price and time left\n"
        "  help                       show this help\n"
        "  quit                       leave the auction");
    pthread_mutex_unlock(&s->lock);
}

static void print_status(client_state *s)
{
    pthread_mutex_lock(&s->lock);
    if (!s->has_item) {
        say("No item is on sale right now.");
    } else {
        long left = (long)(s->deadline - monotonic_now());
        if (left < 0)
            left = 0;
        if (!s->has_leader)
            say("%s | starting price %ld | no bids yet | %ld s left", s->item,
                s->price, left);
        else
            say("%s | highest %ld by %s | %ld s left", s->item, s->price,
                strcmp(s->leader, s->me) == 0 ? "you" : s->leader, left);
    }
    pthread_mutex_unlock(&s->lock);
}

static char *trim(char *text)
{
    while (isspace((unsigned char)*text))
        ++text;
    char *end = text + strlen(text);
    while (end > text && isspace((unsigned char)end[-1]))
        *--end = '\0';
    return text;
}

/* Returns false when the user wants to leave. */
static bool handle_command(client_state *s, char *line)
{
    char *cmd = trim(line);
    if (*cmd == '\0')
        return true;

    char *arg = cmd;
    while (*arg != '\0' && !isspace((unsigned char)*arg))
        ++arg;
    if (*arg != '\0') {
        *arg++ = '\0';
        arg = trim(arg);
    }
    for (char *p = cmd; *p != '\0'; ++p)
        *p = (char)tolower((unsigned char)*p);

    if (strcmp(cmd, "help") == 0 || strcmp(cmd, "?") == 0) {
        print_help(s);
        return true;
    }
    if (strcmp(cmd, "status") == 0 || strcmp(cmd, "s") == 0) {
        print_status(s);
        return true;
    }
    if (strcmp(cmd, "quit") == 0 || strcmp(cmd, "q") == 0 || strcmp(cmd, "exit") == 0) {
        message m = msg_quit();
        net_send_message(s->fd, &m);
        return false;
    }

    const char *amount_text = NULL;
    bool is_bid_word = strcmp(cmd, "bid") == 0 || strcmp(cmd, "b") == 0;
    if (is_bid_word)
        amount_text = arg;
    else if (isdigit((unsigned char)cmd[0]) && *arg == '\0')
        amount_text = cmd;

    if (amount_text == NULL) {
        pthread_mutex_lock(&s->lock);
        say("Unknown command '%s'. Type 'help'.", cmd);
        pthread_mutex_unlock(&s->lock);
        return true;
    }

    long amount;
    if (!protocol_parse_amount(amount_text, &amount)) {
        pthread_mutex_lock(&s->lock);
        say("Usage: bid <amount>  (a whole number from 1 to %ld)", PROTO_MAX_AMOUNT);
        pthread_mutex_unlock(&s->lock);
        return true;
    }
    message m = msg_bid(amount);
    send_or_fail(s, &m);
    return true;
}

static void input_loop(client_state *s)
{
    line_reader input;
    line_reader_init(&input, STDIN_FILENO);
    char line[PROTO_MAX_LINE];

    while (!atomic_load(&s->done)) {
        /* Poll so we notice quickly when the receiver ends the session. */
        if (!line_reader_has_line(&input)) {
            struct pollfd p = {.fd = STDIN_FILENO, .events = POLLIN};
            int ready = poll(&p, 1, POLL_INTERVAL_MS);
            if (ready < 0 && errno != EINTR)
                break;
            if (ready <= 0)
                continue;
        }

        line_status status = line_reader_next(&input, line, sizeof line);
        if (status == LINE_TOO_LONG) {
            pthread_mutex_lock(&s->lock);
            say("That line is too long.");
            pthread_mutex_unlock(&s->lock);
            continue;
        }
        if (status != LINE_OK) {            /* end of input: leave politely */
            message m = msg_quit();
            net_send_message(s->fd, &m);
            break;
        }
        if (!handle_command(s, line))
            break;
    }
}

/* ------------------------------------------------------------------ */
/* Entry point                                                         */
/* ------------------------------------------------------------------ */

int main(int argc, char **argv)
{
    if (argc < 2 || argc > 4) {
        fprintf(stderr, "Usage: %s <name> [host] [port]   (default %s %s)\n",
                argv[0], DEFAULT_HOST, DEFAULT_PORT);
        return EXIT_FAILURE;
    }
    const char *name = argv[1];
    const char *host = argc > 2 ? argv[2] : DEFAULT_HOST;
    const char *port = argc > 3 ? argv[3] : DEFAULT_PORT;

    if (!protocol_valid_name(name)) {
        fprintf(stderr, "Invalid name '%s': use 1-%d letters, digits, '_' or '-'.\n",
                name, PROTO_MAX_NAME);
        return EXIT_FAILURE;
    }
    signal(SIGPIPE, SIG_IGN);

    static client_state s;
    snprintf(s.me, sizeof s.me, "%s", name);
    atomic_init(&s.done, false);
    pthread_mutex_init(&s.lock, NULL);

    s.fd = net_connect(host, port);
    if (s.fd < 0) {
        fprintf(stderr, "Could not connect to %s:%s\n", host, port);
        pthread_mutex_destroy(&s.lock);
        return EXIT_FAILURE;
    }
    printf("Connected to %s:%s as %s.\n", host, port, name);

    message join = msg_join(name);
    pthread_t receiver;
    if (!net_send_message(s.fd, &join) ||
        pthread_create(&receiver, NULL, receiver_thread, &s) != 0) {
        fprintf(stderr, "Could not start the session.\n");
        close(s.fd);
        pthread_mutex_destroy(&s.lock);
        return EXIT_FAILURE;
    }

    input_loop(&s);

    atomic_store(&s.done, true);
    shutdown(s.fd, SHUT_RDWR);             /* wakes the receiver thread */
    pthread_join(receiver, NULL);
    close(s.fd);
    pthread_mutex_destroy(&s.lock);
    putchar('\n');
    return EXIT_SUCCESS;
}
