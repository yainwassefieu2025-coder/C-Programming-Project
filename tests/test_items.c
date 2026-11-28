/* Unit tests for loading the item file. */
#include "items.h"
#include "test_util.h"

static void test_parse_line(void)
{
    item it;
    CHECK(items_parse_line("Vintage_Guitar 150 45\n", &it));
    CHECK_STR(it.name, "Vintage_Guitar");
    CHECK(it.start_price == 150);
    CHECK(it.duration == 45);

    CHECK(items_parse_line("  Lamp\t10\t5  ", &it));
    CHECK_STR(it.name, "Lamp");

    /* Names may contain spaces, apostrophes and dots; extra spaces collapse. */
    CHECK(items_parse_line("Professor Suzan   Heart 1000 60", &it));
    CHECK_STR(it.name, "Professor Suzan Heart");
    CHECK(it.start_price == 1000);
    CHECK(it.duration == 60);
    CHECK(items_parse_line("Moksh's Hair 275 60", &it));
    CHECK_STR(it.name, "Moksh's Hair");

    CHECK(!items_parse_line("Lamp 10", &it));            /* missing field  */
    CHECK(!items_parse_line("10 5", &it));               /* no name        */
    CHECK(!items_parse_line("Lamp 10 5 extra", &it));    /* name must come first */
    CHECK(!items_parse_line("Caf\xc3\xa9 10 5", &it));   /* non-ASCII      */
    CHECK(!items_parse_line("Lamp, big 10 5", &it));     /* comma          */
    CHECK(!items_parse_line(
        "An extremely long item name that goes past the limit 10 5", &it));
    CHECK(!items_parse_line("Lamp ten 5", &it));         /* bad price      */
    CHECK(!items_parse_line("Lamp 0 5", &it));           /* zero price     */
    CHECK(!items_parse_line("Lamp 10 0", &it));          /* zero duration  */
    CHECK(!items_parse_line("Lamp 10 3601", &it));       /* too long       */
    CHECK(!items_parse_line("Lamp -10 5", &it));         /* negative price */
}

static void test_load_valid(void)
{
    item_list list;
    size_t line = 0;
    CHECK(items_load(TEST_DATA_DIR "/items_valid.txt", &list, &line) == ITEMS_OK);
    CHECK(list.count == 3);
    if (list.count == 3) {
        CHECK_STR(list.data[0].name, "Vintage_Guitar");
        CHECK(list.data[0].start_price == 150);
        CHECK(list.data[0].duration == 45);
        CHECK_STR(list.data[2].name, "Signed_Football");
    }
    items_free(&list);
    CHECK(list.data == NULL && list.count == 0);
}

static void test_load_errors(void)
{
    item_list list;
    size_t line = 0;
    CHECK(items_load(TEST_DATA_DIR "/does_not_exist.txt", &list, &line) == ITEMS_ERR_OPEN);
    CHECK(items_load(TEST_DATA_DIR "/items_bad.txt", &list, &line) == ITEMS_ERR_SYNTAX);
    CHECK(line == 3);
    CHECK(list.data == NULL);
    CHECK(items_load(TEST_DATA_DIR "/items_empty.txt", &list, &line) == ITEMS_ERR_EMPTY);
}

int main(void)
{
    test_parse_line();
    test_load_valid();
    test_load_errors();
    return test_summary("items");
}
