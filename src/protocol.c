/*
 * protocol.c - Building and parsing protocol messages. No networking here.
 */
#include "protocol.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define MAX_ARGS (PROTO_MAX_LINE / 2)   /* a line cannot hold more words */

typedef struct {
    const char *word;
    msg_type type;
    int args;           /* exact number of arguments (minimum for ITEM),
                           -1 = rest of line */
} command_spec;

static const command_spec COMMANDS[] = {
    {"JOIN", MSG_JOIN, 1},       {"BID", MSG_BID, 1},
    {"QUIT", MSG_QUIT, 0},       {"WELCOME", MSG_WELCOME, 1},
    {"ITEM", MSG_ITEM, 3},       {"HIGHEST", MSG_HIGHEST, 2},
    {"SOLD", MSG_SOLD, 2},       {"UNSOLD", MSG_UNSOLD, 0},
    {"ERROR", MSG_ERROR, -1},    {"END", MSG_END, 0},
};

static const char *const ERROR_NAMES[ERR_COUNT] = {
    [ERR_NONE] = "none",
    [ERR_UNKNOWN_COMMAND] = "unknown_command",
    [ERR_BAD_ARGUMENTS] = "bad_arguments",
    [ERR_BAD_NAME] = "bad_name",
    [ERR_BAD_AMOUNT] = "bad_amount",
    [ERR_LINE_TOO_LONG] = "line_too_long",
    [ERR_NOT_JOINED] = "not_joined",
    [ERR_ALREADY_JOINED] = "already_joined",
    [ERR_NAME_TAKEN] = "name_taken",
    [ERR_NO_ITEM] = "no_item",
    [ERR_BID_TOO_LOW] = "bid_too_low",
    [ERR_SERVER_FULL] = "server_full",
};

const char *error_code_str(error_code code)
{
    if (code >= 0 && code < ERR_COUNT && ERROR_NAMES[code] != NULL)
        return ERROR_NAMES[code];
    return "unknown_error";
}

bool protocol_is_client_message(msg_type type)
{
    return type == MSG_JOIN || type == MSG_BID || type == MSG_QUIT;
}

bool protocol_valid_name(const char *name)
{
    if (name == NULL)
        return false;
    size_t len = strlen(name);
    if (len == 0 || len > PROTO_MAX_NAME)
        return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (!isalnum(ch) && ch != '_' && ch != '-')
            return false;
    }
    return true;
}

bool protocol_valid_item_name(const char *name)
{
    if (name == NULL)
        return false;
    size_t len = strlen(name);
    if (len == 0 || len > PROTO_MAX_ITEM_NAME || name[0] == ' ' || name[len - 1] == ' ')
        return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char ch = (unsigned char)name[i];
        if (ch == ' ' && name[i + 1] == ' ')
            return false;                       /* no double spaces */
        if (!isalnum(ch) && strchr(" _-'.", ch) == NULL)
            return false;
    }
    return true;
}

bool protocol_join_item_name(char *const words[], int count, char *dst, size_t size)
{
    if (size == 0)
        return false;
    size_t used = 0;
    for (int i = 0; i < count; ++i) {
        size_t len = strlen(words[i]);
        size_t needed = len + (i > 0 ? 1 : 0);
        if (used + needed >= size)
            return false;                       /* too long */
        if (i > 0)
            dst[used++] = ' ';
        memcpy(dst + used, words[i], len);
        used += len;
    }
    dst[used] = '\0';
    return protocol_valid_item_name(dst);
}

/* Digits only, value in 0..max. Rejects signs, spaces, decimals and overflow. */
static bool parse_number(const char *text, long max, long *out)
{
    if (text == NULL || *text == '\0')
        return false;
    long value = 0;
    for (const char *p = text; *p != '\0'; ++p) {
        if (!isdigit((unsigned char)*p))
            return false;
        value = value * 10 + (*p - '0');
        if (value > max)
            return false;
    }
    *out = value;
    return true;
}

bool protocol_parse_amount(const char *text, long *out)
{
    long value;
    if (!parse_number(text, PROTO_MAX_AMOUNT, &value) || value == 0)
        return false;
    *out = value;
    return true;
}

static const command_spec *find_command(const char *word)
{
    for (size_t i = 0; i < sizeof COMMANDS / sizeof COMMANDS[0]; ++i) {
        if (strcmp(COMMANDS[i].word, word) == 0)
            return &COMMANDS[i];
    }
    return NULL;
}

static error_code copy_name(char *dst, const char *src)
{
    if (!protocol_valid_name(src))
        return ERR_BAD_NAME;
    memcpy(dst, src, strlen(src) + 1);
    return ERR_NONE;
}

static bool is_blank(char ch)
{
    return ch == ' ' || ch == '\t';
}

error_code protocol_parse(const char *line, message *out)
{
    if (line == NULL || out == NULL)
        return ERR_BAD_ARGUMENTS;

    size_t len = strlen(line);
    if (len >= PROTO_MAX_LINE)
        return ERR_LINE_TOO_LONG;

    char buf[PROTO_MAX_LINE];
    memcpy(buf, line, len + 1);
    while (len > 0 && (buf[len - 1] == '\n' || buf[len - 1] == '\r'))
        buf[--len] = '\0';

    /* Split off the command word. */
    char *p = buf;
    while (is_blank(*p))
        ++p;
    if (*p == '\0')
        return ERR_UNKNOWN_COMMAND;
    char *word = p;
    while (*p != '\0' && !is_blank(*p))
        ++p;
    if (*p != '\0')
        *p++ = '\0';

    const command_spec *spec = find_command(word);
    if (spec == NULL)
        return ERR_UNKNOWN_COMMAND;

    memset(out, 0, sizeof *out);
    out->type = spec->type;

    if (spec->args < 0) {           /* ERROR <free text> */
        while (is_blank(*p))
            ++p;
        size_t n = strlen(p);
        while (n > 0 && is_blank(p[n - 1]))
            p[--n] = '\0';
        if (n == 0)
            return ERR_BAD_ARGUMENTS;
        memcpy(out->reason, p, n + 1);
        return ERR_NONE;
    }

    char *args[MAX_ARGS];
    int argc = 0;
    char *save = NULL;
    for (char *tok = strtok_r(p, " \t", &save); tok != NULL;
         tok = strtok_r(NULL, " \t", &save)) {
        if (argc == MAX_ARGS)
            return ERR_BAD_ARGUMENTS;
        args[argc++] = tok;
    }
    bool count_ok = spec->type == MSG_ITEM ? argc >= spec->args : argc == spec->args;
    if (!count_ok)
        return ERR_BAD_ARGUMENTS;

    switch (spec->type) {
    case MSG_JOIN:
    case MSG_WELCOME:
        return copy_name(out->name, args[0]);
    case MSG_BID:
        return protocol_parse_amount(args[0], &out->amount) ? ERR_NONE
                                                            : ERR_BAD_AMOUNT;
    case MSG_HIGHEST:
    case MSG_SOLD:
        if (copy_name(out->name, args[0]) != ERR_NONE)
            return ERR_BAD_NAME;
        return protocol_parse_amount(args[1], &out->amount) ? ERR_NONE
                                                            : ERR_BAD_AMOUNT;
    case MSG_ITEM: {            /* ITEM <name words...> <price> <seconds> */
        long seconds;
        int name_words = argc - 2;
        if (!protocol_join_item_name(args, name_words, out->name, sizeof out->name))
            return ERR_BAD_NAME;
        if (!protocol_parse_amount(args[name_words], &out->amount))
            return ERR_BAD_AMOUNT;
        if (!parse_number(args[name_words + 1], PROTO_MAX_SECONDS, &seconds))
            return ERR_BAD_ARGUMENTS;
        out->seconds = (int)seconds;
        return ERR_NONE;
    }
    default:
        return ERR_NONE;
    }
}

int protocol_format(const message *msg, char *buf, size_t size)
{
    int n;
    switch (msg->type) {
    case MSG_JOIN:    n = snprintf(buf, size, "JOIN %s\n", msg->name); break;
    case MSG_BID:     n = snprintf(buf, size, "BID %ld\n", msg->amount); break;
    case MSG_QUIT:    n = snprintf(buf, size, "QUIT\n"); break;
    case MSG_WELCOME: n = snprintf(buf, size, "WELCOME %s\n", msg->name); break;
    case MSG_ITEM:
        n = snprintf(buf, size, "ITEM %s %ld %d\n", msg->name, msg->amount,
                     msg->seconds);
        break;
    case MSG_HIGHEST:
        n = snprintf(buf, size, "HIGHEST %s %ld\n", msg->name, msg->amount);
        break;
    case MSG_SOLD:
        n = snprintf(buf, size, "SOLD %s %ld\n", msg->name, msg->amount);
        break;
    case MSG_UNSOLD:  n = snprintf(buf, size, "UNSOLD\n"); break;
    case MSG_ERROR:   n = snprintf(buf, size, "ERROR %s\n", msg->reason); break;
    case MSG_END:     n = snprintf(buf, size, "END\n"); break;
    default:          return -1;
    }
    if (n < 0 || (size_t)n >= size)
        return -1;
    return n;
}

/* ---- constructors ---- */

static message with_name(msg_type type, const char *name, long amount)
{
    message m;
    memset(&m, 0, sizeof m);
    m.type = type;
    m.amount = amount;
    if (name != NULL)
        snprintf(m.name, sizeof m.name, "%s", name);
    return m;
}

message msg_join(const char *name) { return with_name(MSG_JOIN, name, 0); }
message msg_bid(long amount) { return with_name(MSG_BID, NULL, amount); }
message msg_quit(void) { return with_name(MSG_QUIT, NULL, 0); }
message msg_welcome(const char *name) { return with_name(MSG_WELCOME, name, 0); }
message msg_highest(const char *name, long amount) { return with_name(MSG_HIGHEST, name, amount); }
message msg_sold(const char *name, long amount) { return with_name(MSG_SOLD, name, amount); }
message msg_unsold(void) { return with_name(MSG_UNSOLD, NULL, 0); }
message msg_end(void) { return with_name(MSG_END, NULL, 0); }

message msg_item(const char *name, long price, int seconds)
{
    message m = with_name(MSG_ITEM, name, price);
    m.seconds = seconds;
    return m;
}

message msg_error(error_code code)
{
    message m = with_name(MSG_ERROR, NULL, 0);
    snprintf(m.reason, sizeof m.reason, "%s", error_code_str(code));
    return m;
}
