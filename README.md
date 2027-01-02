# clever-pgwire

The client's side of the PostgreSQL frontend/backend protocol 3.0 as a sans-I/O engine in pure
CleverLang 0.5.0 or later (0 C implementation files, 0 `unsafe` in `src/`).

You own the socket and every buffer. The engine reads the server's messages where they lie in
your receive buffer and gives offsets and lengths, copies nothing, and says which of your
requests each reply answers, with any number of requests in flight. A message that is too long,
breaks its format or answers nothing you asked is an error that ends the connection. The 50
exports are `@noabort(strict)`: no input makes them trap. The C and Wasm in `dist/` are generated
from `src/`.

It holds what a query needs: the start, authentication messages, simple and extended queries,
pipelines, COPY, the common binary values. It has no TLS, no password hashing (clever-sasl
does SCRAM) and no socket.

Version 0.1.0 is new code. Its tests and proofs are described below; nobody outside the project has
audited it yet.

## Send a query, read its rows

Create a `demo/` directory in this checkout with these two files. The server's bytes are written
out here; in your program they come from the socket.

`demo/clever.toml`

```toml
[package]
name = "demo"

[deps]
pgwire = { path = ".." }

[[bin]]
name = "demo"
entry = "main.clvr"
```

`demo/main.clvr`

```clever
package demo

import pgwire.*

// SELECT $1::int4 with 7, by an unnamed statement; the messages' length, or an error.
fun request(out: &mut Bytes): U64 {
  val int4: Array<U32, 1> = [23u32]
  val binary: Array<U16, 1> = [1u16]
  var values = [0u8; 8]
  val n = pgwire_param_int4(values, 0u64, 7i32)
  // every writer takes the offset the one before returned; an error passes through
  var p = pgwire_put_parse(out, 0u64, b"", b"SELECT $1", int4)
  p = pgwire_put_bind(out, p, b"", b"", binary, values.sub(0u64, n), 1u64, binary)
  p = pgwire_put_execute(out, p, b"", 0u64)
  pgwire_put_sync(out, p)
}

fun main(io: Io): U8 {
  var st: Array<U64, 24> = [0; 24]
  var q: Array<U64, 64> = [0; 64]                  // up to 64 requests in flight
  var ev: Array<U64, 12> = [0; 12]
  var cols: Array<U64, 32> = [0; 32]               // the spans of up to 16 columns
  var v: Array<I64, 1> = [0; 1]
  // this server may let us in without a password; ACCEPT_SASL would refuse it
  if (pgwire_init(st, q, ACCEPT_NONE, 0u64, 0u64) != 0u64) { return 1u8 }

  // AuthenticationOk and ReadyForQuery, then the answers to the request below
  val buf = b"R\x00\x00\x00\x08\x00\x00\x00\x00Z\x00\x00\x00\x05I1\x00\x00\x00\x042\x00\x00\x00\x04D\x00\x00\x00\x0E\x00\x01\x00\x00\x00\x04\x00\x00\x00\x07C\x00\x00\x00\x0DSELECT 1\x00Z\x00\x00\x00\x05I"
  var at = 0u64
  var row = 0i64
  for (i in 0u64 until 100u64) {
    val r = pgwire_next(st, q, buf, at, buf.len, ev, cols)
    if (r >= PGWIRE_ERR) { return 2u8 }            // close the connection
    if (r == 0u64) { break }                       // receive more, at least up to at + ev[EV_A]
    at = at + r
    if (ev[EV_KIND] == MSG_READY && ev[EV_REQ] == 0u64) {
      var out = [0u8; 256]
      val n = request(out)
      if (n >= PGWIRE_ERR) { return 3u8 }
      // announce it, then send out[0, n)
      if (pgwire_track(st, q, out, 0u64, n) != 1u64) { return 4u8 }
    }
    if (ev[EV_KIND] == MSG_ROW && ev[EV_REQ] == 1u64) {
      if (pgwire_int4(buf, cols[0], cols[1], v) != 0u64) { return 5u8 }
      row = v[0]
    }
  }
  if (row == 7i64 && pgwire_pending(st) == 0u64) { 0u8 } else { 6u8 }
}
```

Build and run it from `demo/`. Success exits silently with status `0`.

```sh
CLEVER_ENGINE=lean clever build --no-lock -o build
build/demo
```

**Always build with `CLEVER_ENGINE=lean`.** Without it CleverLang 0.5.0 and 0.5.1 take their other
engine, `native`, and say nothing. This package is tested with `lean` and does not support `native`:
do not rely on the results of such a build.

The rest is in the comments of [src/api.clvr](src/api.clvr) and in
[docs/DESIGN.md](docs/DESIGN.md) ("Events" says what every message puts in `ev`). What to keep
in mind:

- **Many rows in one call.** `pgwire_rows` takes the DataRows of one width that follow each other, as
  many as your `spans` array has room for, and stops before anything else without judging it; the
  next `pgwire_next` says what that was. It is the same as calling `pgwire_next` once for each of
  those rows, with half the memory for spans and no lookup in the reply queue between rows. Call
  it first after every receive, also when one row is all there is: when it takes nothing it costs
  a few nanoseconds. Details in [docs/DESIGN.md](docs/DESIGN.md) ("Many rows").
  - **Call it from one place in your program**, your refill function, and let every read go
    through that. Its speed depends on the compiler inlining it, so on the number of call sites:
    for five columns it is faster than `pgwire_next` from one call site and not faster from two
    or more; for one column it is faster either way (BENCHMARKS.md has the table).
  - **Spans are offsets from `at`, and a NULL is `NULL_SPAN`.** Column c of row r is the two words
    from `spans[2 * (r * width + c)]`: the offset of its value from the `at` you gave, then its
    length, which is `NULL_SPAN` (0xFFFFFFFF, a public constant; `CLEVER_PGWIRE_NULL_SPAN` in C)
    for NULL. Test for it before you give a length to an accessor: the accessors know NULL as
    `NULL_LEN`, and `pgwire_int4` given `NULL_SPAN` says `E_WIDTH`, not `E_NULL`. And add `at`
    when you index the buffer: an offset used as it is is right only when `at` is 0.
    Read `ev[EV_B]` only when the result is above 0.

```clever
// the sum of the int4 columns of the rows of two columns that were taken, and the NULLs
var v: Array<I64, 1> = [0; 1]
val n = pgwire_rows(st, q, buf, at, buf.len, ev, spans, 2u64)
for (r in 0u64 until (if (n > 0u64) { ev[EV_B] } else { 0u64 })) {
  for (c in 0u64 until 2u64) {
    val k = 2u64 * (r * 2u64 + c)
    if (spans[k + 1u64] == NULL_SPAN) {
      nulls = nulls + 1i64
    } else if (pgwire_int4(buf, at + spans[k].toU64(), spans[k + 1u64].toU64(), v) == 0u64) {
      sum = sum + v[0]
    }
  }
}
```

  The same loop is `sumRows` in `tests/vectors/main.clvr`, compiled and run there with `at` 3.
- **Announce, then send.** `pgwire_track` reads the bytes you are about to send, so the queue
  cannot disagree with them. When it returns an error, do not send them.
- **`pipeline` or `batch`.** With a Sync in every request each one succeeds or fails alone. With
  one Sync for many, the server skips everything between an error and the Sync: the
  ReadyForQuery that ends it names the skipped requests (`ev[EV_B]` the first, `ev[EV_C]` how
  many), and they get no reply of their own. An error can also come at the Sync itself, when the
  batch commits: then nothing in the batch was kept, though its requests had been answered.
- **Know when to wait.** `pgwire_wait` tells "a reply will come" from "nothing will come until you
  send a Sync" (a request failed and none is on its way) and from "send a Flush or a Sync".
  `pgwire_pending` counts the requests still owed a reply.
- **COPY.** Announce its Execute and a Flush, and no Sync, by `pgwire_track_copy`; read the answer.
  - `MSG_COPY_IN`: send your data with `pgwire_put_copy_data`, without announcing it, and look for
    an error now and then. Then announce and send `pgwire_put_copy_done` and a Sync together. To
    give up, `pgwire_put_copy_fail` instead.
  - A CopyData that has begun is sent to its end before anything else, also when an error has come
    meanwhile and a Sync is due: the server would read the Sync as data and never answer. With
    `pgwire_put_copy_head` that is up to you, since the data is yours to send.
  - An error at the commit, and a FATAL there, carry the number of the request with the Sync. They
    decide about the COPY all the same.
  - `MSG_COPY_OUT`: `MSG_COPY_DATA` follow; send the Sync.
  - `MSG_COMPLETE` at once: a COPY of a file on the server.
  - Announce only a COPY so. Another statement that answers with rows ends the connection
    (`E_UNEXPECTED`).
  - The rows are kept when the ReadyForQuery of that Sync is there, not before. As long as something
    else would break the COPY, `pgwire_track` refuses it with `E_STATE`, and `pgwire_wait` says when a
    Sync is due.
- **An error says what failed**: the message (`ev[EV_STEP]`, `ev[EV_STEP_AT]`) and the first request
  of the group it undoes (`ev[EV_GROUP]`). With `ev[EV_C]` 1 the session is over.
- **Read while you write.** A server that cannot send stops reading. Do not send a long pipeline
  without receiving.
- **You decide what authentication is enough.** `pgwire_init` takes the ways you accept and has no
  default; a server that asks for another, or for none, is refused (`E_AUTH`). With `ACCEPT_SASL`
  you must still check that clever-sasl's `sasl_scram_verified` is true before you go on. With
  `ACCEPT_GSS` or `ACCEPT_SSPI` you must see your own context complete, with mutual authentication:
  a server can ask for it and then say AuthenticationOk with no token exchanged, and is let in.
  `ACCEPT_PASSWORD` sends the password as it is: use it only inside TLS.
- **Give `pgwire_ssl_answer` everything you received.** Bytes behind the server's `S` are an
  attack, and it can refuse only what it sees.
- **Spans are only as old as your buffer.** They are offsets: read them before you move or reuse
  the bytes.
- **Text is the server's.** Names, errors and values can hold any byte but, in strings, zero.
  The engine does not check that they are UTF-8.

From C, compile `dist/clever_pgwire.c` as its own translation unit and include
`dist/clever_pgwire.h`, which has the constants as `CLEVER_PGWIRE_*`. A slice is a pointer and a
`uint64_t` length; the pointer may be null when the length is 0.

## Architecture and verified invariants

**59 laws in [src/laws.clvr](src/laws.clvr); 58 proven by Clever's kernel**, 1 tested, and the
contracts of two loops proven where they stand. Every export is proven not to trap, so none reads
or writes outside your buffers. Three laws are about exports; the others are about the functions
the exports are made of.

| Boundary | What is proven |
|---|---|
| `pgwire_track` | it repeats the error that ended the connection, and takes no request unless a ReadyForQuery opened the session |
| COPY | only a request that asked for it takes COPY messages; no CommandComplete fits before the data is ended; the check `pgwire_track` makes first lets nothing but the end of the data through while the server reads, and a Sync whenever one is due |
| `pgwire_int4` | a value only for 4 bytes inside the buffer |
| Frames | the size computed for a message is an error, "more", or between 5 and the bytes received |
| Columns | the span computed for a column lies in what was left of the message |
| Authentication | the function that decides takes AuthenticationOk only after a way whose bit is set, and after SASL only when it was finished; that `pgwire_next` asks it is tested |
| `pgwire_rows` | the size of a row it takes is the frame check's and its count is the width asked for; a span's offset is not cut by the U32 it is written in, nor is NULL's length, provided the row ends within 2^32 bytes of `at` (that the loop makes that check is only tested, by `tests/limits.c`); `st` and `q` are read-only, so a call cannot change them |
| Queue words | a reply changes only the oldest step of a request; slots do not collide; if a request without a Sync had room, a Sync after it has |
| Skipping | the count is within the requests between the error and the Sync |

That the parts together give every reply to its own request, after errors too, that
`pgwire_next` repeats its error, that `pgwire_rows` gives what a loop on `pgwire_next` gives, and
what the writers write, is **tested, not proven**: against bytes from the documentation, a model
of the server, a loop on `pgwire_next` as the model of `pgwire_rows`, and PostgreSQL 17.

[docs/DESIGN.md](docs/DESIGN.md) lists what is proven, what is only tested, and what is neither.
[BENCHMARKS.md](BENCHMARKS.md) has the speed of reading rows. A program that loops `pgwire_next` itself builds with `clever build --cgu 1` if that loop matters (BENCHMARKS.md, "CleverLang 0.4.3").

## Build and verify

`tests/run.sh` is the gate. Set `CLEVER_BIN` to the compiler or put `clever` on PATH; it also needs
a C compiler and PostgreSQL 17 (`initdb` and `postgres` on PATH).

```sh
tests/run.sh
```

It checks the sources (`clever check`, `clever fmt --check`), proves every law or tests the ones
`tests/tested_laws.txt` lists, compares the exports' @noabort obligations with
`tests/noabort.expect`, runs the test programs, one of them against a PostgreSQL 17 server, and
checks that `dist/` and `tests/unit/clever.lock` are current.

## License

[Apache License 2.0 with LLVM Exceptions](LICENSE) (`Apache-2.0 WITH LLVM-exception`). See also [NOTICE](NOTICE).
