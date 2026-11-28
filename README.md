# Live Auction Server

A multi-user auction written in C11. Users connect over TCP with a terminal client and bid on
items in real time. The server checks every bid, tells all participants about each new highest
bid, and closes each sale when its countdown runs out.

## Features

| Feature | Status |
|---|---|
| Join with a unique name | ✅ |
| See the current item, highest bid and time left (`status`) | ✅ |
| Place bids; only bids that beat the current highest are accepted | ✅ |
| Live updates to every user on each new highest bid | ✅ |
| Timed closing; the winner is announced | ✅ |
| Items and starting prices loaded from a file | ✅ |
| Results saved to a log file (`-l`) | ✅ (optional feature) |
| Time extension: a late bid resets the countdown (`-e`) | ✅ (optional feature) |

## Requirements

Linux (or WSL on Windows) with a C11 compiler, CMake ≥ 3.16 and POSIX threads.

```bash
sudo apt install build-essential cmake     # Debian / Ubuntu / WSL
```

> **Windows users:** the project uses POSIX sockets and threads, so it does not build with
> native Windows tools (MSVC, MinGW, or CMake run from PowerShell). Open a WSL terminal and run
> every command below there. If you already ran `cmake` from PowerShell, delete the `build/`
> folder first, because CMake won't reuse a build folder created by a different toolchain.

## Build

```bash
cmake -S . -B build
cmake --build build
```

This produces `build/auction_server` and `build/auction_client`.
You can install both with `cmake --install build --prefix ~/.local`.

Build options: `-DAUCTION_WERROR=ON` (treat warnings as errors), `-DAUCTION_SANITIZE=ON`
(AddressSanitizer and UndefinedBehaviorSanitizer), `-DAUCTION_BUILD_TESTS=OFF`.

## Run

Start the server in one terminal:

```bash
./build/auction_server -i items.txt -l results.log
```

| Option | Meaning | Default |
|---|---|---|
| `-p port` | TCP port | `5555` |
| `-i file` | item file | `items.txt` |
| `-l file` | append each result to this log | off |
| `-e secs` | a bid with fewer than `secs` seconds left resets the countdown to `secs` (0 = off) | `10` |
| `-g secs` | pause between items | `3` |

Then start one client per user, each in its own terminal:

```bash
./build/auction_client alice              
# connects to 127.0.0.1:5555
./build/auction_client bob 192.168.1.20 5555
```

Client commands:

| Command | Effect |
|---|---|
| `bid 120` or just `120` | place a bid |
| `status` | show the current item, price, leader and time left |
| `help` | list the commands |
| `quit` | leave the auction |

The auction starts when the first user joins. Items are sold one at a time. When the last item
closes, the server sends `END` to everyone and shuts down. `Ctrl+C` also stops the server cleanly.

### Item file

One item per line: `<name> <starting_price> <seconds>`. The last two numbers are the price
and the countdown, and everything before them is the name. Item names can be up to 48
characters and may use letters, digits, spaces, `_`, `-`, `'` and `.`. Prices are whole numbers;
countdowns run from 1 to 3600 seconds. Lines that are blank or start with `#` are ignored.

```text
# name                   price  seconds
Moksh Hair                 275    60
Professor Suzan Heart     1000    60
```

User names (the name you join with) are still one word: letters, digits, `_` and `-`.

### Results log

Each line is CSV: `timestamp,item,SOLD,winner,price` or `timestamp,item,UNSOLD,,`.

## Protocol

Messages are short text lines that end with `\n`. You can test the server by hand with
`nc localhost 5555`.

| Message | Sent by | Meaning |
|---|---|---|
| `JOIN <name>` | client | enter the auction |
| `BID <amount>` | client | bid on the current item |
| `QUIT` | client | leave the auction |
| `WELCOME <name>` | server | the join was accepted |
| `ITEM <name> <price> <seconds>` | server | current item, price and time left (sent again if a late bid extends the countdown). The item name may contain spaces; the last two words are always the price and the seconds |
| `HIGHEST <name> <amount>` | server | new highest bid |
| `SOLD <name> <amount>` | server | winner and final price |
| `UNSOLD` | server | time ran out with no bids |
| `ERROR <reason>` | server | request rejected |
| `END` | server | every item has been offered |

Error reasons: `unknown_command`, `bad_arguments`, `bad_name`, `bad_amount`, `line_too_long`,
`not_joined`, `already_joined`, `name_taken`, `no_item`, `bid_too_low`, `server_full`.

Bidding rule: the first bid must be at least the starting price, and every later bid must be
higher than the current highest bid. Amounts are whole numbers from 1 to 999,999,999.

## Design

```
            ┌──────────────────────── server ─────────────────────────┐
 clients ───┤ accept loop (main) ──► client thread (one per client) ──┤
 (TCP)      │                                │                        │
            │      timer thread ──► auction state + client list ◄─────┤
            │                     (guarded by ONE mutex)              │
            └─────────────────────────────────────────────────────────┘
```

* **One mutex** guards the auction state and the client list. Bids are checked and applied
  under the lock, so two bids can never update the price at the same time. Messages are also
  broadcast under the lock, so every client sees announcements in the same order.
* **Timer thread** wakes every 200 ms and advances the auction state machine
  (`IDLE → BETWEEN → RUNNING → BETWEEN → … → FINISHED`).
* **Client thread** reads lines from its socket, parses them and handles them. When a client
  disconnects, its slot is freed and the auction continues. A highest bid that client placed
  stays valid.
* **Slow clients cannot stall the server**: every socket has a 2 s send timeout. If a send
  fails, that socket is shut down and its own thread cleans up.
* **The client** uses two threads: one reads the keyboard, the other receives server messages.
  They share a small state struct protected by a mutex.

### Source layout

| Path | Contents |
|---|---|
| `src/server.c` | server entry point, threads, connection handling, broadcasting |
| `src/client.c` | client entry point, keyboard and receiver threads |
| `src/auction.[ch]` | bidding rules and countdown state machine; no networking, time is passed in |
| `src/protocol.[ch]` | message structs and enums, parsing and formatting |
| `src/items.[ch]` | item file loading and validation |
| `src/net.[ch]` | socket helpers and a line reader that safely drops over-long lines |
| `tests/` | unit tests (CTest) and the integration test |
| `.github/workflows/ci.yml` | builds with gcc, clang and sanitizers and runs all tests on every push |

### Error handling

Every client message is treated as untrusted. The server rejects unknown commands, wrong
argument counts, invalid names, duplicate names, lines over 255 characters, and amounts that
are not positive whole numbers. Leading signs, decimals and overflow are all rejected. The
server checks the result of every system call it depends on. It ignores `SIGPIPE`, and on
`SIGINT` or `SIGTERM` it shuts down cleanly and joins every thread.

## Tests

```bash
ctest --test-dir build --output-on-failure
```

* `protocol`, `auction`, `items`, `net` are unit tests. They cover parsing and validation,
  bidding rules, the countdown, time extension, item loading, and line handling over pipes
  and sockets.
* `integration` starts a real server. It sends a series of invalid requests and checks each
  error. Then 8 scripted clients send 200 bids at the same time. The test checks that the
  highest bid wins and that every client and the results log report the same winner.
