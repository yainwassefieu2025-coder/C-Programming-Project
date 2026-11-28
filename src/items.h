/*
 * items.h - Loading the list of items to auction from a text file.
 *
 * File format, one item per line:   <name> <starting_price> <seconds>
 * The last two words are the price and the duration; everything before
 * them is the name, which may contain spaces. Blank lines and lines
 * starting with '#' are ignored. Example:
 *
 *     # name          price  seconds
 *     Vintage Guitar  150    45
 */
#ifndef AUCTION_ITEMS_H
#define AUCTION_ITEMS_H

#include "protocol.h"

#include <stdbool.h>
#include <stddef.h>

#define ITEM_MAX_DURATION 3600

typedef struct {
    char name[PROTO_MAX_ITEM_NAME + 1];
    long start_price;
    int duration;          /* seconds */
} item;

typedef struct {
    item *data;
    size_t count;
} item_list;

typedef enum {
    ITEMS_OK,
    ITEMS_ERR_OPEN,
    ITEMS_ERR_READ,
    ITEMS_ERR_SYNTAX,
    ITEMS_ERR_EMPTY,
    ITEMS_ERR_MEMORY
} items_status;

/* Parses one data line. Returns false if it is malformed. */
bool items_parse_line(const char *line, item *out);

/* Loads every item of `path` into *out (release with items_free).
 * On ITEMS_ERR_SYNTAX, *line_no (if not NULL) holds the bad line number. */
items_status items_load(const char *path, item_list *out, size_t *line_no);

void items_free(item_list *list);

const char *items_status_str(items_status status);

#endif /* AUCTION_ITEMS_H */
