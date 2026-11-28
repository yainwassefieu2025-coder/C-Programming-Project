/* Unit tests for the bidding rules and countdown (time is simulated). */
#include "auction.h"
#include "test_util.h"

static const item ITEMS[] = {
    {"Lamp", 100, 30},
    {"Chair", 50, 20},
};

static void start(auction *a, int extension)
{
    auction_init(a, ITEMS, 2, extension, 2);
    CHECK(a->state == AUCTION_IDLE);
    CHECK(auction_tick(a, 0) == TICK_NONE);       /* idle until begin() */
    auction_begin(a, 0);
    CHECK(auction_tick(a, 0) == TICK_NEW_ITEM);
}

static void test_start_and_state(void)
{
    auction a;
    start(&a, 0);
    CHECK(a.state == AUCTION_RUNNING);
    CHECK(auction_current_item(&a) == &ITEMS[0]);
    CHECK(auction_price(&a) == 100);
    CHECK(auction_seconds_left(&a, 0) == 30);
    CHECK(auction_seconds_left(&a, 10) == 20);
}

static void test_bid_rules(void)
{
    auction a;
    auction_init(&a, ITEMS, 2, 0, 2);
    CHECK(auction_bid(&a, "alice", 500, 0, NULL) == ERR_NO_ITEM);   /* not started */

    start(&a, 0);
    CHECK(auction_bid(&a, "alice", 99, 1, NULL) == ERR_BID_TOO_LOW);
    CHECK(auction_bid(&a, "alice", 100, 1, NULL) == ERR_NONE);     /* = start price */
    CHECK(a.has_bid && a.highest == 100);
    CHECK_STR(a.leader, "alice");

    CHECK(auction_bid(&a, "bob", 100, 2, NULL) == ERR_BID_TOO_LOW); /* must beat it */
    CHECK(auction_bid(&a, "bob", 101, 2, NULL) == ERR_NONE);
    CHECK_STR(a.leader, "bob");
    CHECK(auction_price(&a) == 101);

    CHECK(auction_bid(&a, "carol", 50, 3, NULL) == ERR_BID_TOO_LOW);
    CHECK_STR(a.leader, "bob");                                    /* unchanged */

    CHECK(auction_bid(&a, "carol", 500, 30, NULL) == ERR_NO_ITEM); /* time is up */
}

static void test_sold_unsold_and_finish(void)
{
    auction a;
    start(&a, 0);
    CHECK(auction_bid(&a, "alice", 120, 5, NULL) == ERR_NONE);
    CHECK(auction_tick(&a, 29) == TICK_NONE);
    CHECK(auction_tick(&a, 30) == TICK_SOLD);
    CHECK(a.state == AUCTION_BETWEEN);
    CHECK_STR(a.leader, "alice");               /* still readable after close */
    CHECK(a.highest == 120);
    CHECK(a.lot == &ITEMS[0]);

    CHECK(auction_tick(&a, 31) == TICK_NONE);   /* 2 s pause */
    CHECK(auction_tick(&a, 32) == TICK_NEW_ITEM);
    CHECK(auction_current_item(&a) == &ITEMS[1]);
    CHECK(!a.has_bid);
    CHECK(auction_price(&a) == 50);

    CHECK(auction_tick(&a, 52) == TICK_UNSOLD);
    CHECK(auction_tick(&a, 54) == TICK_FINISHED);
    CHECK(a.state == AUCTION_FINISHED);
    CHECK(auction_current_item(&a) == NULL);
    CHECK(auction_tick(&a, 100) == TICK_NONE);
}

static void test_time_extension(void)
{
    auction a;
    bool extended = true;
    start(&a, 10);

    CHECK(auction_bid(&a, "alice", 100, 5, &extended) == ERR_NONE);
    CHECK(!extended);                           /* 25 s left: no extension */
    CHECK(auction_seconds_left(&a, 5) == 25);

    CHECK(auction_bid(&a, "bob", 110, 25, &extended) == ERR_NONE);
    CHECK(extended);                            /* 5 s left -> reset to 10 */
    CHECK(auction_seconds_left(&a, 25) == 10);
    CHECK(auction_tick(&a, 30) == TICK_NONE);   /* original deadline passed */
    CHECK(auction_tick(&a, 35) == TICK_SOLD);
    CHECK_STR(a.leader, "bob");
}

int main(void)
{
    test_start_and_state();
    test_bid_rules();
    test_sold_unsold_and_finish();
    test_time_extension();
    return test_summary("auction");
}
