/*
 * protocol.h - Building and parsing the text messages exchanged between
 * the auction server and its clients.
 *
 * Every message is one line of ASCII text terminated by '\n'. Words are
 * separated by single spaces. User names may only contain letters, digits,
 * '_' and '-', so they never contain a space. Item names may also contain
 * single spaces, apostrophes and dots; they only appear in ITEM, where the
 * last two words are always the price and the seconds.
 */
#ifndef AUCTION_PROTOCOL_H
#define AUCTION_PROTOCOL_H

#include <stdbool.h>
#include <stddef.h>

#define PROTO_MAX_LINE 256        /* longest accepted line, incl. '\n'     */
#define PROTO_MAX_NAME 32         /* longest user name                     */
#define PROTO_MAX_ITEM_NAME 48    /* longest item name                     */
#define PROTO_MAX_AMOUNT 999999999L
#define PROTO_MAX_SECONDS 86400

/* Every message type in the protocol. */
typedef enum {
    /* client -> server */
    MSG_JOIN,      /* JOIN <name>                    */
    MSG_BID,       /* BID <amount>                   */
    MSG_QUIT,      /* QUIT                           */
    /* server -> client */
    MSG_WELCOME,   /* WELCOME <name>                 */
    MSG_ITEM,      /* ITEM <name> <price> <seconds>  */
    MSG_HIGHEST,   /* HIGHEST <name> <amount>        */
    MSG_SOLD,      /* SOLD <name> <amount>           */
    MSG_UNSOLD,    /* UNSOLD                         */
    MSG_ERROR,     /* ERROR <reason>                 */
    MSG_END        /* END                            */
} msg_type;

/* Reasons a request can be rejected. Sent to clients as "ERROR <reason>". */
typedef enum {
    ERR_NONE = 0,
    ERR_UNKNOWN_COMMAND,
    ERR_BAD_ARGUMENTS,
    ERR_BAD_NAME,
    ERR_BAD_AMOUNT,
    ERR_LINE_TOO_LONG,
    ERR_NOT_JOINED,
    ERR_ALREADY_JOINED,
    ERR_NAME_TAKEN,
    ERR_NO_ITEM,
    ERR_BID_TOO_LOW,
    ERR_SERVER_FULL,
    ERR_COUNT
} error_code;

/* A decoded message. Only the fields used by `type` are meaningful. */
typedef struct {
    msg_type type;
    char name[PROTO_MAX_ITEM_NAME + 1]; /* JOIN, WELCOME, ITEM, HIGHEST, SOLD */
    long amount;                    /* BID, ITEM (price), HIGHEST, SOLD   */
    int seconds;                    /* ITEM                               */
    char reason[PROTO_MAX_LINE];    /* ERROR                              */
} message;

/* Parses one line (with or without its trailing newline).
 * Returns ERR_NONE and fills *out on success, or the reason it was rejected. */
error_code protocol_parse(const char *line, message *out);

/* Writes `msg` as a newline-terminated line into buf.
 * Returns the number of characters written, or -1 if it does not fit. */
int protocol_format(const message *msg, char *buf, size_t size);

/* True for the message types a client is allowed to send. */
bool protocol_is_client_message(msg_type type);

/* 1..PROTO_MAX_NAME characters from [A-Za-z0-9_-]. */
bool protocol_valid_name(const char *name);

/* 1..PROTO_MAX_ITEM_NAME characters from [A-Za-z0-9_-'.] and single spaces,
 * not starting or ending with a space. */
bool protocol_valid_item_name(const char *name);

/* Joins words[0..count-1] with single spaces into dst (size bytes) and checks
 * the result is a valid item name. Used for the item file and ITEM messages. */
bool protocol_join_item_name(char *const words[], int count, char *dst, size_t size);

/* A whole number in 1..PROTO_MAX_AMOUNT written with digits only. */
bool protocol_parse_amount(const char *text, long *out);

/* Machine-readable name of an error, e.g. "bid_too_low". */
const char *error_code_str(error_code code);

/* Message constructors. Over-long names are truncated. */
message msg_join(const char *name);
message msg_bid(long amount);
message msg_quit(void);
message msg_welcome(const char *name);
message msg_item(const char *name, long price, int seconds);
message msg_highest(const char *name, long amount);
message msg_sold(const char *name, long amount);
message msg_unsold(void);
message msg_error(error_code code);
message msg_end(void);

#endif /* AUCTION_PROTOCOL_H */
