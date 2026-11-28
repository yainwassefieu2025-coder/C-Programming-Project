/*
 * test_util.h - A minimal assertion helper for the unit tests.
 * Each test program returns 0 if every CHECK passed, so CTest can run it.
 */
#ifndef AUCTION_TEST_UTIL_H
#define AUCTION_TEST_UTIL_H

#include <stdio.h>
#include <string.h>

static int checks_run = 0;
static int checks_failed = 0;

#define CHECK(cond)                                                         \
    do {                                                                    \
        ++checks_run;                                                       \
        if (!(cond)) {                                                      \
            ++checks_failed;                                                \
            fprintf(stderr, "%s:%d: CHECK failed: %s\n", __FILE__, __LINE__, \
                    #cond);                                                 \
        }                                                                   \
    } while (0)

#define CHECK_STR(actual, expected) CHECK(strcmp((actual), (expected)) == 0)

static int test_summary(const char *suite)
{
    printf("%s: %d/%d checks passed\n", suite, checks_run - checks_failed, checks_run);
    return checks_failed == 0 ? 0 : 1;
}

#endif /* AUCTION_TEST_UTIL_H */
