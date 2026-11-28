/*
 * auction.h - Bidding rules and countdown logic.
 *
 * This module knows nothing about sockets or threads: callers pass the
 * current time in, which keeps it deterministic and easy to unit-test.
 * The server protects the auction with its mutex.
 *
 * Lifecycle:
 *   IDLE --begin--> BETWEEN --tick--> RUNNING --tick--> BETWEEN ... --> FINISHED
 *   (BETWEEN is the short pause before the next item goes on sale.)
 */
#ifndef AUCTION_AUCTION_H
#define AUCTION_AUCTION_H

#include "items.h"
#include "protocol.h"

#include <stdbool.h>
#include <stddef.h>
#include <time.h>

typedef enum {
    AUCTION_IDLE,      /* waiting for the first participant          */
    AUCTION_RUNNING,   /* an item is on sale                         */
    AUCTION_BETWEEN,   /* pause before the next item                 */
    AUCTION_FINISHED   /* every item has been offered                */
} auction_state;

/* What auction_tick() changed, so the caller knows what to announce. */
typedef enum {
    TICK_NONE,
    TICK_NEW_ITEM,     /* a new item went on sale                    */
    TICK_SOLD,         /* the countdown ended with a winner          */
    TICK_UNSOLD,       /* the countdown ended without bids           */
    TICK_FINISHED      /* no items left                              */
} tick_event;

typedef struct {
    const item *items;
    size_t count;
    size_t next;                       /* index of the next item to sell  */
    const item *lot;                   /* item on sale / just closed      */
    auction_state state;
    bool has_bid;
    long highest;
    char leader[PROTO_MAX_NAME + 1];   /* highest bidder                  */
    time_t deadline;                   /* end of sale, or end of pause    */
    int extension;                     /* anti-sniping window (0 = off)   */
    int pause;                         /* seconds between items           */
} auction;

void auction_init(auction *a, const item *items, size_t count,
                  int extension, int pause);

/* Starts the auction: the first item goes on sale at the next tick. */
void auction_begin(auction *a, time_t now);

/* Applies a bid. The first bid must be at least the starting price; later
 * bids must beat the highest bid. Returns ERR_NONE, ERR_NO_ITEM or
 * ERR_BID_TOO_LOW. *extended is set if the countdown was extended. */
error_code auction_bid(auction *a, const char *bidder, long amount,
                       time_t now, bool *extended);

/* Advances the state machine; call it regularly. */
tick_event auction_tick(auction *a, time_t now);

/* The item currently on sale, or NULL. */
const item *auction_current_item(const auction *a);

/* Highest bid, or the starting price if nobody has bid yet. */
long auction_price(const auction *a);

/* Whole seconds until the current sale closes (0 if not running). */
int auction_seconds_left(const auction *a, time_t now);

#endif /* AUCTION_AUCTION_H */
