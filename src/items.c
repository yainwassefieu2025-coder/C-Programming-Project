/*
 * items.c - Loading the item file.
 */
#include "items.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define ITEMS_LINE_MAX 256

bool items_parse_line(const char *line, item *out)
{
    char buf[ITEMS_LINE_MAX];
    size_t len = strlen(line);
    if (len >= sizeof buf)
        return false;
    memcpy(buf, line, len + 1);

    /* <name words...> <price> <seconds>: the name is everything before the
     * last two words, re-joined with single spaces. */
    char *tokens[ITEMS_LINE_MAX / 2];
    int count = 0;
    char *save = NULL;
    for (char *tok = strtok_r(buf, " \t\r\n", &save); tok != NULL;
         tok = strtok_r(NULL, " \t\r\n", &save)) {
        tokens[count++] = tok;     /* cannot overflow: tokens need 2 bytes each */
    }
    if (count < 3)
        return false;

    int name_words = count - 2;
    long price, duration;
    if (!protocol_join_item_name(tokens, name_words, out->name, sizeof out->name) ||
        !protocol_parse_amount(tokens[name_words], &price) ||
        !protocol_parse_amount(tokens[name_words + 1], &duration) ||
        duration > ITEM_MAX_DURATION)
        return false;

    out->start_price = price;
    out->duration = (int)duration;
    return true;
}

static bool is_blank_or_comment(const char *line)
{
    while (*line == ' ' || *line == '\t')
        ++line;
    return *line == '\0' || *line == '\n' || *line == '\r' || *line == '#';
}

items_status items_load(const char *path, item_list *out, size_t *line_no)
{
    out->data = NULL;
    out->count = 0;
    if (line_no != NULL)
        *line_no = 0;

    FILE *file = fopen(path, "r");
    if (file == NULL)
        return ITEMS_ERR_OPEN;

    item *data = NULL;
    size_t count = 0, capacity = 0, current_line = 0;
    items_status status = ITEMS_OK;
    char line[ITEMS_LINE_MAX];

    while (fgets(line, sizeof line, file) != NULL) {
        ++current_line;
        if (strchr(line, '\n') == NULL && !feof(file)) {
            status = ITEMS_ERR_SYNTAX;          /* line too long */
            break;
        }
        if (is_blank_or_comment(line))
            continue;
        if (count == capacity) {
            size_t new_capacity = capacity ? capacity * 2 : 8;
            item *grown = realloc(data, new_capacity * sizeof *grown);
            if (grown == NULL) {
                status = ITEMS_ERR_MEMORY;
                break;
            }
            data = grown;
            capacity = new_capacity;
        }
        if (!items_parse_line(line, &data[count])) {
            status = ITEMS_ERR_SYNTAX;
            break;
        }
        ++count;
    }
    if (status == ITEMS_OK && ferror(file))
        status = ITEMS_ERR_READ;
    fclose(file);

    if (status == ITEMS_OK && count == 0)
        status = ITEMS_ERR_EMPTY;
    if (status != ITEMS_OK) {
        free(data);
        if (line_no != NULL)
            *line_no = current_line;
        return status;
    }
    out->data = data;
    out->count = count;
    return ITEMS_OK;
}

void items_free(item_list *list)
{
    free(list->data);
    list->data = NULL;
    list->count = 0;
}

const char *items_status_str(items_status status)
{
    switch (status) {
    case ITEMS_OK:         return "ok";
    case ITEMS_ERR_OPEN:   return "cannot open file";
    case ITEMS_ERR_READ:   return "read error";
    case ITEMS_ERR_SYNTAX: return "invalid line (expected: <name> <price> <seconds>)";
    case ITEMS_ERR_EMPTY:  return "no items in file";
    case ITEMS_ERR_MEMORY: return "out of memory";
    }
    return "unknown error";
}
