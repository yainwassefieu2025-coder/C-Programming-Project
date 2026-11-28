/* Unit tests for message parsing and formatting. */
#include "protocol.h"
#include "test_util.h"

static void test_parse_client_messages(void)
{
    message m;
    CHECK(protocol_parse("JOIN alice", &m) == ERR_NONE);
    CHECK(m.type == MSG_JOIN);
    CHECK_STR(m.name, "alice");

    CHECK(protocol_parse("JOIN bob_2-x\r\n", &m) == ERR_NONE);
    CHECK_STR(m.name, "bob_2-x");

    CHECK(protocol_parse("BID 150\n", &m) == ERR_NONE);
    CHECK(m.type == MSG_BID);
    CHECK(m.amount == 150);

    CHECK(protocol_parse("  BID   7  ", &m) == ERR_NONE);
    CHECK(m.amount == 7);

    CHECK(protocol_parse("QUIT", &m) == ERR_NONE);
    CHECK(m.type == MSG_QUIT);
}

static void test_reject_bad_input(void)
{
    message m;
    CHECK(protocol_parse("", &m) == ERR_UNKNOWN_COMMAND);
    CHECK(protocol_parse("   ", &m) == ERR_UNKNOWN_COMMAND);
    CHECK(protocol_parse("HELLO", &m) == ERR_UNKNOWN_COMMAND);
    CHECK(protocol_parse("join alice", &m) == ERR_UNKNOWN_COMMAND);

    CHECK(protocol_parse("JOIN", &m) == ERR_BAD_ARGUMENTS);
    CHECK(protocol_parse("JOIN a b", &m) == ERR_BAD_ARGUMENTS);
    CHECK(protocol_parse("QUIT now", &m) == ERR_BAD_ARGUMENTS);
    CHECK(protocol_parse("BID", &m) == ERR_BAD_ARGUMENTS);

    CHECK(protocol_parse("JOIN b@d", &m) == ERR_BAD_NAME);
    CHECK(protocol_parse("JOIN abcdefghijklmnopqrstuvwxyz0123456", &m) == ERR_BAD_NAME);

    CHECK(protocol_parse("BID 0", &m) == ERR_BAD_AMOUNT);
    CHECK(protocol_parse("BID -5", &m) == ERR_BAD_AMOUNT);
    CHECK(protocol_parse("BID +5", &m) == ERR_BAD_AMOUNT);
    CHECK(protocol_parse("BID 1.5", &m) == ERR_BAD_AMOUNT);
    CHECK(protocol_parse("BID abc", &m) == ERR_BAD_AMOUNT);
    CHECK(protocol_parse("BID 12abc", &m) == ERR_BAD_AMOUNT);
    CHECK(protocol_parse("BID 99999999999999999999", &m) == ERR_BAD_AMOUNT);

    char long_line[PROTO_MAX_LINE + 10];
    memset(long_line, 'A', sizeof long_line - 1);
    long_line[sizeof long_line - 1] = '\0';
    CHECK(protocol_parse(long_line, &m) == ERR_LINE_TOO_LONG);
}

static void test_names_and_amounts(void)
{
    long v = 0;
    CHECK(protocol_valid_name("a"));
    CHECK(protocol_valid_name("abcdefghijklmnopqrstuvwxyz012345"));   /* 32 */
    CHECK(!protocol_valid_name(""));
    CHECK(!protocol_valid_name("has space"));
    CHECK(!protocol_valid_name(NULL));
    CHECK(protocol_valid_item_name("Diego Curiel Turtleneck"));
    CHECK(protocol_valid_item_name("Moksh's Hair"));
    CHECK(!protocol_valid_item_name(" leading"));
    CHECK(!protocol_valid_item_name("trailing "));
    CHECK(!protocol_valid_item_name("double  space"));
    CHECK(!protocol_valid_item_name("comma,here"));

    message m;
    CHECK(protocol_parse("ITEM David middle part 150 60", &m) == ERR_NONE);
    CHECK_STR(m.name, "David middle part");
    CHECK(m.amount == 150 && m.seconds == 60);
    CHECK(protocol_parse("ITEM 150 60", &m) == ERR_BAD_ARGUMENTS);
    CHECK(protocol_parse("JOIN Moksh Hair", &m) == ERR_BAD_ARGUMENTS);  /* users: one word */

    CHECK(protocol_parse_amount("1", &v) && v == 1);
    CHECK(protocol_parse_amount("999999999", &v) && v == PROTO_MAX_AMOUNT);
    CHECK(!protocol_parse_amount("1000000000", &v));
    CHECK(!protocol_parse_amount("", &v));
}

static void roundtrip(message original)
{
    char buf[PROTO_MAX_LINE];
    int n = protocol_format(&original, buf, sizeof buf);
    CHECK(n > 0);
    CHECK(buf[n - 1] == '\n');

    message parsed;
    CHECK(protocol_parse(buf, &parsed) == ERR_NONE);
    CHECK(parsed.type == original.type);
    CHECK_STR(parsed.name, original.name);
    CHECK(parsed.amount == original.amount);
    CHECK(parsed.seconds == original.seconds);
    CHECK_STR(parsed.reason, original.reason);
}

static void test_format_roundtrip(void)
{
    roundtrip(msg_join("alice"));
    roundtrip(msg_bid(42));
    roundtrip(msg_quit());
    roundtrip(msg_welcome("alice"));
    roundtrip(msg_item("Old_Lamp", 30, 45));
    roundtrip(msg_item("Old_Lamp", 30, 0));
    roundtrip(msg_item("Moksh's Hair", 275, 60));
    roundtrip(msg_item("Professor Suzan Heart 2", 1000, 60));  /* digit last */
    roundtrip(msg_highest("bob", 99));
    roundtrip(msg_sold("bob", 120));
    roundtrip(msg_unsold());
    roundtrip(msg_error(ERR_BID_TOO_LOW));
    roundtrip(msg_end());

    char buf[PROTO_MAX_LINE];
    message m = msg_item("Old_Lamp", 30, 45);
    CHECK(protocol_format(&m, buf, sizeof buf) > 0);
    CHECK_STR(buf, "ITEM Old_Lamp 30 45\n");

    m = msg_error(ERR_NAME_TAKEN);
    CHECK(protocol_format(&m, buf, sizeof buf) > 0);
    CHECK_STR(buf, "ERROR name_taken\n");

    CHECK(protocol_format(&m, buf, 5) == -1);      /* does not fit */
}

static void test_error_message_and_types(void)
{
    message m;
    CHECK(protocol_parse("ERROR something went wrong", &m) == ERR_NONE);
    CHECK(m.type == MSG_ERROR);
    CHECK_STR(m.reason, "something went wrong");
    CHECK(protocol_parse("ERROR", &m) == ERR_BAD_ARGUMENTS);

    CHECK(protocol_is_client_message(MSG_JOIN));
    CHECK(protocol_is_client_message(MSG_BID));
    CHECK(protocol_is_client_message(MSG_QUIT));
    CHECK(!protocol_is_client_message(MSG_ITEM));
    CHECK(!protocol_is_client_message(MSG_SOLD));

    CHECK_STR(error_code_str(ERR_BID_TOO_LOW), "bid_too_low");
    CHECK_STR(error_code_str((error_code)999), "unknown_error");
}

int main(void)
{
    test_parse_client_messages();
    test_reject_bad_input();
    test_names_and_amounts();
    test_format_roundtrip();
    test_error_message_and_types();
    return test_summary("protocol");
}
