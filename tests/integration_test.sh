#!/usr/bin/env bash
# Integration test for the auction server.
#
# 1. A "checker" connection sends invalid requests and expects the right errors.
# 2. Several scripted bidders then bid at the same time on one item.
#    All amounts are distinct, so whatever the order the server processes them,
#    the highest amount must win and every client must see the same result.
#
# Usage: integration_test.sh <path-to-auction_server>
set -u

SERVER_BIN=${1:?usage: integration_test.sh <path-to-auction_server>}
PORT=$((20000 + RANDOM % 20000))
CLIENTS=8
BIDS_PER_CLIENT=25
WORK=$(mktemp -d)
SERVER_PID=""

cleanup() {
    if [ -n "$SERVER_PID" ]; then kill "$SERVER_PID" 2>/dev/null; fi
    rm -rf "$WORK"
}
trap cleanup EXIT

fail() {
    echo "FAIL: $*"
    echo "--- server output ---"
    cat "$WORK/server.out" 2>/dev/null
    exit 1
}

# Reads lines from fd $1 (skipping broadcasts) until one matches $2 exactly.
expect_reply() {
    local fd=$1 expected=$2 got
    while IFS= read -r -t 3 -u "$fd" got; do
        case "$got" in ITEM*|HIGHEST*) continue ;; esac
        [ "$got" = "$expected" ] || fail "expected '$expected', got '$got'"
        return 0
    done
    fail "timed out waiting for '$expected'"
}

echo "Test Lamp 10 5" > "$WORK/items.txt"      # name with a space
"$SERVER_BIN" -p "$PORT" -i "$WORK/items.txt" -l "$WORK/results.log" -e 0 -g 1 \
    > "$WORK/server.out" 2>&1 &
SERVER_PID=$!

for _ in $(seq 50); do
    if (exec 3<>"/dev/tcp/127.0.0.1/$PORT") 2>/dev/null; then break; fi
    sleep 0.1
done

# ---- 1. input validation -------------------------------------------------
exec 4<>"/dev/tcp/127.0.0.1/$PORT" || fail "cannot connect to server"
echo "BID 50" >&4;            expect_reply 4 "ERROR not_joined"
echo "JOIN b@d" >&4;          expect_reply 4 "ERROR bad_name"
echo "HELLO" >&4;             expect_reply 4 "ERROR unknown_command"
echo "SOLD x 1" >&4;          expect_reply 4 "ERROR unknown_command"
printf '%0400d\n' 0 >&4;      expect_reply 4 "ERROR line_too_long"
echo "JOIN checker" >&4;      expect_reply 4 "WELCOME checker"
echo "JOIN checker" >&4;      expect_reply 4 "ERROR already_joined"
echo "BID -3" >&4;            expect_reply 4 "ERROR bad_amount"
echo "BID 1.5" >&4;           expect_reply 4 "ERROR bad_amount"

exec 5<>"/dev/tcp/127.0.0.1/$PORT" || fail "cannot connect to server"
echo "JOIN checker" >&5;      expect_reply 5 "ERROR name_taken"
exec 5>&-
echo "input validation: ok"

cat <&4 > "$WORK/checker.out" &
CHECKER_PID=$!

# ---- 2. simultaneous bidding --------------------------------------------
bidder() {
    local id=$1 k
    exec 3<>"/dev/tcp/127.0.0.1/$PORT" || exit 1
    echo "JOIN bidder$id" >&3
    sleep 0.5
    for ((k = 0; k < BIDS_PER_CLIENT; k++)); do
        echo "BID $((10 + k * CLIENTS + id))" >&3
    done
    cat <&3 > "$WORK/bidder$id.out"
}

pids=()
for ((i = 1; i <= CLIENTS; i++)); do
    bidder "$i" &
    pids+=($!)
done

WINNER="bidder$CLIENTS"
TOP=$((10 + (BIDS_PER_CLIENT - 1) * CLIENTS + CLIENTS))

for pid in "${pids[@]}"; do wait "$pid" || fail "a bidder process failed"; done
wait "$CHECKER_PID"
wait "$SERVER_PID"; status=$?
SERVER_PID=""
[ "$status" -eq 0 ] || fail "server exited with status $status"

for ((i = 1; i <= CLIENTS; i++)); do
    out="$WORK/bidder$i.out"
    grep -qx "WELCOME bidder$i" "$out" || fail "bidder$i was not welcomed"
    grep -qx "SOLD $WINNER $TOP" "$out" || fail "bidder$i did not see 'SOLD $WINNER $TOP'"
    last=$(grep '^HIGHEST' "$out" | tail -n 1)
    [ "$last" = "HIGHEST $WINNER $TOP" ] || fail "bidder$i last HIGHEST was '$last'"
    grep -qx "END" "$out" || fail "bidder$i did not receive END"
done
grep -qx "SOLD $WINNER $TOP" "$WORK/checker.out" || fail "checker did not see the sale"
grep -qE "^ITEM Test Lamp 10 [0-9]+$" "$WORK/bidder1.out" || fail "ITEM with a spaced name was not sent"
grep -q ",Test Lamp,SOLD,$WINNER,$TOP\$" "$WORK/results.log" || fail "results log is wrong"

echo "simultaneous bidding: ok ($CLIENTS clients x $BIDS_PER_CLIENT bids, winner $WINNER at $TOP)"
echo "PASS"
