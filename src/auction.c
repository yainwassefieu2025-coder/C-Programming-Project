/*
 * auction.c - Bidding rules and countdown logic (no networking).
 */
#include "auction.h"

#include <stdio.h>
#include <string.h>

void auction_init(auction *a, const item *items, size_t count,
                  int extension, int pause)
{
    memset(a, 0, sizeof *a);
    a->items = items;
    a->count = count;
    a->state = AUCTION_IDLE;
    a->extension = extension > 0 ? extension : 0;
    a->pause = pause > 0 ? pause : 0;
}

void auction_begin(auction *a, time_t now)
{
    if (a->state != AUCTION_IDLE)
        return;
    a->state = AUCTION_BETWEEN;
    a->deadline = now;              /* first item starts immediately */
}

static void start_next_item(auction *a, time_t now)
{
    a->lot = &a->items[a->next++];
    a->state = AUCTION_RUNNING;
    a->has_bid = false;
    a->highest = 0;
    a->leader[0] = '\0';
    a->deadline = now + a->lot->duration;
}

error_code auction_bid(auction *a, const char *bidder, long amount,
                       time_t now, bool *extended)
{
    if (extended != NULL)
        *extended = false;
    if (a->state != AUCTION_RUNNING || now >= a->deadline)
        return ERR_NO_ITEM;

    long minimum = a->has_bid ? a->highest + 1 : a->lot->start_price;
    if (amount < minimum)
        return ERR_BID_TOO_LOW;

    a->has_bid = true;
    a->highest = amount;
    snprintf(a->leader, sizeof a->leader, "%s", bidder);

    /* Anti-sniping: a late bid resets the countdown to `extension` seconds. */
    if (a->extension > 0 && a->deadline - now < a->extension) {
        a->deadline = now + a->extension;
        if (extended != NULL)
            *extended = true;
    }
    return ERR_NONE;
}

tick_event auction_tick(auction *a, time_t now)
{
    switch (a->state) {
    case AUCTION_RUNNING:
        if (now >= a->deadline) {
            a->state = AUCTION_BETWEEN;
            a->deadline = now + a->pause;
            return a->has_bid ? TICK_SOLD : TICK_UNSOLD;
        }
        break;
    case AUCTION_BETWEEN:
        if (now >= a->deadline) {
            if (a->next < a->count) {
                start_next_item(a, now);
                return TICK_NEW_ITEM;
            }
            a->state = AUCTION_FINISHED;
            return TICK_FINISHED;
        }
        break;
    case AUCTION_IDLE:
    case AUCTION_FINISHED:
        break;
    }
    return TICK_NONE;
}

const item *auction_current_item(const auction *a)
{
    return a->state == AUCTION_RUNNING ? a->lot : NULL;
}

long auction_price(const auction *a)
{
    if (a->has_bid)
        return a->highest;
    return a->lot != NULL ? a->lot->start_price : 0;
}

int auction_seconds_left(const auction *a, time_t now)
{
    if (a->state != AUCTION_RUNNING || now >= a->deadline)
        return 0;
    return (int)(a->deadline - now);
}
