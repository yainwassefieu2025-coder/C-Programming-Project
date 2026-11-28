/*
 * server.c - Live Auction Server: entry point and connection handling.
 *
 * Threads:
 *   - main thread:   accepts connections (accept loop)
 *   - client thread: one per connection, reads and handles its requests
 *   - timer thread:  advances the countdown and announces results
 *
 * All threads share one `server` struct protected by a single mutex, so two
 * bids can never update the price at the same time and every client sees
 * announcements in the same order.
 */
#include "auction.h"
#include "items.h"
#include "net.h"
#include "protocol.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define MAX_CLIENTS 64
#define LISTEN_BACKLOG 16
#define TICK_INTERVAL_MS 200
#define SEND_TIMEOUT_SEC 2

#define DEFAULT_PORT 5555
#define DEFAULT_ITEMS "items.txt"
#define DEFAULT_EXTENSION 10
#define DEFAULT_PAUSE 3

typedef struct server server;

typedef struct {
    server *srv;
    int fd;
    bool in_use;          /* slot holds a live connection        */
    bool joined;          /* sent a valid JOIN                   */
    bool has_thread;      /* only touched by the accept thread   */
    pthread_t thread;
    char name[PROTO_MAX_NAME + 1];
} client_slot;

struct server {
    pthread_mutex_t lock;            /* guards every field below */
    auction auction;
    client_slot clients[MAX_CLIENTS];
    FILE *results;                   /* optional results log     */
    int listen_fd;
};

typedef struct {
    int port;
    const char *items_path;
    const char *results_path;
    int extension;
    int pause;
} server_config;

static atomic_int stop_requested = 0;

/* ------------------------------------------------------------------ */
/* Utilities                                                           */
/* ------------------------------------------------------------------ */

static time_t monotonic_now(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return ts.tv_sec;
}

static void sleep_ms(long ms)
{
    struct timespec ts = {ms / 1000, (ms % 1000) * 1000000L};
    while (nanosleep(&ts, &ts) != 0 && errno == EINTR) {
    }
}

static void log_event(const char *fmt, ...)
{
    char stamp[16];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(stamp, sizeof stamp, "%H:%M:%S", &tm);

    va_list ap;
    va_start(ap, fmt);
    printf("[%s] ", stamp);
    vprintf(fmt, ap);
    putchar('\n');
    va_end(ap);
    fflush(stdout);
}

/* Appends one line per closed sale to the results log. Lock held. */
static void record_result(server *srv, const char *item_name,
                          const char *winner, long price)
{
    if (srv->results == NULL)
        return;
    char stamp[32];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(stamp, sizeof stamp, "%Y-%m-%d %H:%M:%S", &tm);
    if (winner != NULL)
        fprintf(srv->results, "%s,%s,SOLD,%s,%ld\n", stamp, item_name, winner, price);
    else
        fprintf(srv->results, "%s,%s,UNSOLD,,\n", stamp, item_name);
    fflush(srv->results);
}

/* ------------------------------------------------------------------ */
/* Sending (caller holds srv->lock)                                    */
/* ------------------------------------------------------------------ */

/* A failed send means the client vanished or stopped reading. Shutting the
 * socket down wakes that client's thread, which then frees the slot. */
static void send_to(client_slot *c, const message *msg)
{
    if (c->fd >= 0 && !net_send_message(c->fd, msg))
        shutdown(c->fd, SHUT_RDWR);
}

static void broadcast(server *srv, const message *msg)
{
    for (size_t i = 0; i < MAX_CLIENTS; ++i) {
        client_slot *c = &srv->clients[i];
        if (c->in_use && c->joined)
            send_to(c, msg);
    }
}

static message current_item_message(const auction *a, time_t now)
{
    const item *it = auction_current_item(a);
    return msg_item(it->name, auction_price(a), auction_seconds_left(a, now));
}

/* ------------------------------------------------------------------ */
/* Request handling (caller holds srv->lock)                           */
/* ------------------------------------------------------------------ */

static bool name_taken(const server *srv, const char *name)
{
    for (size_t i = 0; i < MAX_CLIENTS; ++i) {
        const client_slot *c = &srv->clients[i];
        if (c->in_use && c->joined && strcmp(c->name, name) == 0)
            return true;
    }
    return false;
}

static error_code handle_join(server *srv, client_slot *c, const char *name)
{
    if (c->joined)
        return ERR_ALREADY_JOINED;
    if (name_taken(srv, name))
        return ERR_NAME_TAKEN;

    snprintf(c->name, sizeof c->name, "%s", name);
    c->joined = true;
    message m = msg_welcome(name);
    send_to(c, &m);
    log_event("%s joined", name);

    auction *a = &srv->auction;
    time_t now = monotonic_now();
    switch (a->state) {
    case AUCTION_IDLE:              /* first participant starts the auction */
        auction_begin(a, now);
        break;
    case AUCTION_RUNNING:           /* late joiner: show the current state */
        m = current_item_message(a, now);
        send_to(c, &m);
        if (a->has_bid) {
            m = msg_highest(a->leader, a->highest);
            send_to(c, &m);
        }
        break;
    case AUCTION_FINISHED:
        m = msg_end();
        send_to(c, &m);
        break;
    case AUCTION_BETWEEN:           /* the next ITEM is broadcast to everyone */
        break;
    }
    return ERR_NONE;
}

static error_code handle_bid(server *srv, client_slot *c, long amount)
{
    if (!c->joined)
        return ERR_NOT_JOINED;

    auction *a = &srv->auction;
    time_t now = monotonic_now();
    bool extended = false;
    error_code err = auction_bid(a, c->name, amount, now, &extended);
    if (err != ERR_NONE)
        return err;

    log_event("%s bids %ld on %s", c->name, amount, a->lot->name);
    message m = msg_highest(c->name, amount);
    broadcast(srv, &m);
    if (extended) {
        m = current_item_message(a, now);
        broadcast(srv, &m);
        log_event("late bid: countdown reset to %d s", a->extension);
    }
    return ERR_NONE;
}

static void reply_error(server *srv, client_slot *c, error_code err)
{
    message m = msg_error(err);
    pthread_mutex_lock(&srv->lock);
    send_to(c, &m);
    pthread_mutex_unlock(&srv->lock);
}

/* Handles one request line. Returns false when the client should be closed. */
static bool handle_line(server *srv, client_slot *c, const char *line)
{
    if (line[0] == '\0')
        return true;                       /* ignore empty lines */

    message msg;
    error_code err = protocol_parse(line, &msg);
    if (err == ERR_NONE && !protocol_is_client_message(msg.type))
        err = ERR_UNKNOWN_COMMAND;         /* clients cannot send ITEM etc. */
    if (err != ERR_NONE) {
        reply_error(srv, c, err);
        return true;
    }
    if (msg.type == MSG_QUIT)
        return false;

    pthread_mutex_lock(&srv->lock);
    err = msg.type == MSG_JOIN ? handle_join(srv, c, msg.name)
                               : handle_bid(srv, c, msg.amount);
    if (err != ERR_NONE) {
        message reply = msg_error(err);
        send_to(c, &reply);
    }
    pthread_mutex_unlock(&srv->lock);
    return true;
}

/* ------------------------------------------------------------------ */
/* Threads                                                             */
/* ------------------------------------------------------------------ */

static void *client_thread(void *arg)
{
    client_slot *c = arg;
    server *srv = c->srv;
    line_reader reader;
    line_reader_init(&reader, c->fd);   /* fd only changes in this thread */

    char line[PROTO_MAX_LINE];
    bool running = true;
    while (running) {
        switch (line_reader_next(&reader, line, sizeof line)) {
        case LINE_OK:
            running = handle_line(srv, c, line);
            break;
        case LINE_TOO_LONG:
            reply_error(srv, c, ERR_LINE_TOO_LONG);
            break;
        case LINE_EOF:
        case LINE_IO_ERROR:
            running = false;
            break;
        }
    }

    /* Free the slot. Any highest bid this client placed stays valid. */
    pthread_mutex_lock(&srv->lock);
    if (c->joined)
        log_event("%s left", c->name);
    close(c->fd);
    c->fd = -1;
    c->joined = false;
    c->name[0] = '\0';
    c->in_use = false;
    pthread_mutex_unlock(&srv->lock);
    return NULL;
}

static void *timer_thread(void *arg)
{
    server *srv = arg;
    while (!atomic_load(&stop_requested)) {
        sleep_ms(TICK_INTERVAL_MS);

        pthread_mutex_lock(&srv->lock);
        auction *a = &srv->auction;
        time_t now = monotonic_now();
        message m;
        switch (auction_tick(a, now)) {
        case TICK_NEW_ITEM:
            m = current_item_message(a, now);
            broadcast(srv, &m);
            log_event("now selling %s, starting at %ld, %d s",
                      a->lot->name, a->lot->start_price, a->lot->duration);
            break;
        case TICK_SOLD:
            m = msg_sold(a->leader, a->highest);
            broadcast(srv, &m);
            record_result(srv, a->lot->name, a->leader, a->highest);
            log_event("%s SOLD to %s for %ld", a->lot->name, a->leader, a->highest);
            break;
        case TICK_UNSOLD:
            m = msg_unsold();
            broadcast(srv, &m);
            record_result(srv, a->lot->name, NULL, 0);
            log_event("%s UNSOLD", a->lot->name);
            break;
        case TICK_FINISHED:
            m = msg_end();
            broadcast(srv, &m);
            log_event("all items offered, auction finished");
            atomic_store(&stop_requested, 1);
            break;
        case TICK_NONE:
            break;
        }
        pthread_mutex_unlock(&srv->lock);
    }
    /* Wake the accept loop: accept() fails once the socket is shut down. */
    shutdown(srv->listen_fd, SHUT_RDWR);
    return NULL;
}

/* ------------------------------------------------------------------ */
/* Accepting connections                                               */
/* ------------------------------------------------------------------ */

static client_slot *reserve_slot(server *srv, int fd)
{
    client_slot *found = NULL;
    pthread_mutex_lock(&srv->lock);
    for (size_t i = 0; i < MAX_CLIENTS && found == NULL; ++i) {
        client_slot *c = &srv->clients[i];
        if (!c->in_use) {
            c->in_use = true;
            c->joined = false;
            c->fd = fd;
            found = c;
        }
    }
    pthread_mutex_unlock(&srv->lock);
    return found;
}

static void accept_loop(server *srv)
{
    while (!atomic_load(&stop_requested)) {
        int fd = accept(srv->listen_fd, NULL, NULL);
        if (fd < 0) {
            if (atomic_load(&stop_requested))
                break;
            if (errno != EINTR && errno != ECONNABORTED) {
                perror("accept");
                sleep_ms(100);
            }
            continue;
        }

        /* A client that stops reading must not block the server forever. */
        struct timeval timeout = {SEND_TIMEOUT_SEC, 0};
        setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof timeout);

        client_slot *slot = reserve_slot(srv, fd);
        if (slot == NULL) {
            message m = msg_error(ERR_SERVER_FULL);
            net_send_message(fd, &m);
            close(fd);
            continue;
        }
        if (slot->has_thread)               /* reap the slot's previous thread */
            pthread_join(slot->thread, NULL);
        slot->has_thread = false;

        if (pthread_create(&slot->thread, NULL, client_thread, slot) != 0) {
            perror("pthread_create");
            pthread_mutex_lock(&srv->lock);
            close(slot->fd);
            slot->fd = -1;
            slot->in_use = false;
            pthread_mutex_unlock(&srv->lock);
            continue;
        }
        slot->has_thread = true;
    }
}

/* ------------------------------------------------------------------ */
/* Startup and shutdown                                                */
/* ------------------------------------------------------------------ */

static void on_signal(int sig)
{
    (void)sig;
    atomic_store(&stop_requested, 1);
}

static void install_signal_handlers(void)
{
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);
    signal(SIGPIPE, SIG_IGN);
}

static void usage(const char *prog)
{
    fprintf(stderr,
            "Usage: %s [-p port] [-i items_file] [-l results_log] [-e seconds] [-g seconds]\n"
            "  -p  TCP port to listen on              (default %d)\n"
            "  -i  item file: <name> <price> <seconds> (default %s)\n"
            "  -l  append sale results to this file   (default: off)\n"
            "  -e  late-bid extension in seconds, 0=off (default %d)\n"
            "  -g  pause between items in seconds     (default %d)\n",
            prog, DEFAULT_PORT, DEFAULT_ITEMS, DEFAULT_EXTENSION, DEFAULT_PAUSE);
}

static bool parse_int(const char *text, int min, int max, int *out)
{
    char *end = NULL;
    errno = 0;
    long value = strtol(text, &end, 10);
    if (errno != 0 || end == text || *end != '\0' || value < min || value > max)
        return false;
    *out = (int)value;
    return true;
}

static bool parse_args(int argc, char **argv, server_config *cfg)
{
    int opt;
    while ((opt = getopt(argc, argv, "p:i:l:e:g:h")) != -1) {
        bool ok = true;
        switch (opt) {
        case 'p': ok = parse_int(optarg, 1, 65535, &cfg->port); break;
        case 'i': cfg->items_path = optarg; break;
        case 'l': cfg->results_path = optarg; break;
        case 'e': ok = parse_int(optarg, 0, 3600, &cfg->extension); break;
        case 'g': ok = parse_int(optarg, 0, 3600, &cfg->pause); break;
        default:  ok = false; break;
        }
        if (!ok) {
            usage(argv[0]);
            return false;
        }
    }
    if (optind != argc) {
        usage(argv[0]);
        return false;
    }
    return true;
}

int main(int argc, char **argv)
{
    server_config cfg = {DEFAULT_PORT, DEFAULT_ITEMS, NULL, DEFAULT_EXTENSION,
                         DEFAULT_PAUSE};
    if (!parse_args(argc, argv, &cfg))
        return EXIT_FAILURE;

    item_list items;
    size_t bad_line = 0;
    items_status status = items_load(cfg.items_path, &items, &bad_line);
    if (status == ITEMS_ERR_SYNTAX) {
        fprintf(stderr, "%s:%zu: %s\n", cfg.items_path, bad_line,
                items_status_str(status));
        return EXIT_FAILURE;
    }
    if (status != ITEMS_OK) {
        fprintf(stderr, "%s: %s\n", cfg.items_path, items_status_str(status));
        return EXIT_FAILURE;
    }

    static server srv;     /* static: large, zero-initialised, lives forever */
    pthread_mutex_init(&srv.lock, NULL);
    auction_init(&srv.auction, items.data, items.count, cfg.extension, cfg.pause);
    for (size_t i = 0; i < MAX_CLIENTS; ++i) {
        srv.clients[i].srv = &srv;
        srv.clients[i].fd = -1;
    }

    int exit_code = EXIT_FAILURE;
    if (cfg.results_path != NULL) {
        srv.results = fopen(cfg.results_path, "a");
        if (srv.results == NULL) {
            perror(cfg.results_path);
            goto cleanup_items;
        }
    }

    install_signal_handlers();
    srv.listen_fd = net_listen((uint16_t)cfg.port, LISTEN_BACKLOG);
    if (srv.listen_fd < 0) {
        perror("listen");
        goto cleanup_results;
    }
    log_event("listening on port %d with %zu items (extension %d s, pause %d s)",
              cfg.port, items.count, cfg.extension, cfg.pause);

    pthread_t timer;
    if (pthread_create(&timer, NULL, timer_thread, &srv) != 0) {
        perror("pthread_create");
        close(srv.listen_fd);
        goto cleanup_results;
    }

    accept_loop(&srv);

    /* Orderly shutdown: stop the timer, disconnect clients, join threads. */
    atomic_store(&stop_requested, 1);
    pthread_join(timer, NULL);
    pthread_mutex_lock(&srv.lock);
    for (size_t i = 0; i < MAX_CLIENTS; ++i) {
        if (srv.clients[i].in_use)
            shutdown(srv.clients[i].fd, SHUT_RDWR);
    }
    pthread_mutex_unlock(&srv.lock);
    for (size_t i = 0; i < MAX_CLIENTS; ++i) {
        if (srv.clients[i].has_thread)
            pthread_join(srv.clients[i].thread, NULL);
    }
    close(srv.listen_fd);
    log_event("server stopped");
    exit_code = EXIT_SUCCESS;

cleanup_results:
    if (srv.results != NULL)
        fclose(srv.results);
cleanup_items:
    items_free(&items);
    pthread_mutex_destroy(&srv.lock);
    return exit_code;
}
