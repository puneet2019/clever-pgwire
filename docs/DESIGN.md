# Design

## Shape

The client's side of PostgreSQL's frontend/backend protocol 3.0 (PostgreSQL 17 documentation,
chapter 53) as a sans-I/O engine, written in CleverLang with no `unsafe`. The host owns the
state (`st`, 24 U64 words, and `q`, the reply queue) and every buffer, and moves the bytes.
Nothing allocates, recurses, or calls out; there is no socket, clock or random source.

| File | What |
|---|---|
| `src/layout.clvr` | results and error codes, message and event constants, the state's words, guarded byte access (from clever-x509) |
| `src/reply.clvr` | the reply queue: request words, steps, slots, what was skipped |
| `src/backend.clvr` | the server's messages: framing, checks, events |
| `src/rows.clvr` | many DataRows in one call: `pgwire_rows` |
| `src/value.clvr` | columns: int2, int4, int8, bool, float4, float8, text |
| `src/frontend.clvr` | the client's messages and parameter values |
| `src/api.clvr` | the exports |
| `src/laws.clvr` | the laws |
| `src/abi.h` | the constants for C, appended to the generated header |

One connection is one `st` and one `q`:

1. `pgwire_init` with the ways to log in you accept, then send `pgwire_put_startup` (for TLS first `pgwire_put_ssl_request`, one
   `pgwire_ssl_answer`, the handshake).
2. Give what arrives to `pgwire_next`, one message a call, and advance by its result; where rows
   come, `pgwire_rows` first, for many of them in one call ("Many rows"). Answer the
   SASL events with `pgwire_put_sasl_initial` and `pgwire_put_sasl_response`, a request for a
   password with `pgwire_put_password`.
3. After the first ReadyForQuery: write messages, announce them with `pgwire_track`, send them,
   and read events, which carry the request's number.

## Results

A function that returns a length, an offset or a request number returns an error as a value at
or above `PGWIRE_ERR` (2^64 - 256); the low byte is the code. A reader that has too few bytes to
make progress returns 0, "give more".

| Code | Name | Meaning | Ends the connection |
|---|---|---|---|
| `0x..01` | `E_ARG` | a bad argument | no |
| `0x..02` | `E_SPACE` | the output buffer is too small; nothing was written | no |
| `0x..03` | `E_FULL` | the reply queue has no room; nothing was queued | no |
| `0x..04` | `E_NUL` | a zero byte inside a name, a query or a user | no |
| `0x..05` | `E_LONG` | more than a field or a request can hold, or than the server reads | no |
| `0x..10` | `E_SIZE` | a length field below 4 or over the limit | yes |
| `0x..11` | `E_MALFORMED` | a body that breaks its message's format | yes |
| `0x..12` | `E_UNEXPECTED` | a message that fits no request, or not this phase | yes |
| `0x..13` | `E_UNSUPPORTED` | COPY that `pgwire_track_copy` did not announce, or in the wrong place; a function call, an authentication code not spoken | yes |
| `0x..14` | `E_REFUSED` | an ErrorResponse to SSLRequest | (close) |
| `0x..15` | `E_AUTH` | an authentication `pgwire_init` was not told to accept | yes |
| `0x..18` | `E_NULL` | the column is NULL, or the field is not there | no |
| `0x..19` | `E_WIDTH` | the value's length is not its type's | no |
| `0x..1A` | `E_VALUE` | a bool that is neither 0 nor 1 | no |
| `0x..20` | `E_STATE` | not a state `pgwire_init` made, or no request may be sent yet, or a COPY stands in the way | no |
| `0x..21` | `E_ENDED` | the server ended the session; its last message was read before | yes |

An error that ends the connection is kept: every later `pgwire_next` and `pgwire_track` returns
it (`pgwire_error` too). After one of them the position in the stream, or whose replies follow,
is not known, so there is nothing safe to go on with.

## Framing

`pgwire_next(st, q, buf, at, end, ev, cols)` reads the message at `buf[at, end)` where it lies.
The caller keeps the buffer, moves what is left to its front when it likes, and passes offsets,
so nothing is copied and no pointer is kept between calls.

The type and the length field are judged as soon as the five bytes are there, before the body is
buffered: a length over the limit is `E_SIZE`, a type that cannot come now is `E_UNEXPECTED`, a
length its type cannot have is `E_MALFORMED`. Otherwise 0 asks for more and `ev[EV_A]` says how
many bytes the message has in all.

The limit has two values. Up to AuthenticationOk the peer may be anybody, and it is 30000 bytes
unless `pgwire_init` is given another. libpq takes 30000 for an error and 2000 for an
authentication request at that stage; one limit is enough here, because a caller's buffer is the
only thing at stake. From AuthenticationOk on, the messages before the first ReadyForQuery
included (a login trigger can send a long notice there), the default is 2^30, the server's own
limit on a value; a caller that knows its rows are small should set less.

The answer to SSLRequest is one byte outside the framing, so it has a function of its own. Bytes
that came with an `S` were sent in the clear and are refused (CVE-2021-23222); the text of an
ErrorResponse there comes from nobody known and is not offered (CVE-2024-10977). The first check
is only as good as `end`: it must be the end of everything received. A caller that passes one
byte and drops or keeps the rest has switched it off.

## Authentication

Who the server is and what it may ask for is decided by whoever answers it, and a server in the
middle asks for the least. So `pgwire_init` takes the ways the caller accepts, as bits, and has
no default: 0 is `E_ARG`.

| Bit | The server may | libpq's `require_auth` |
|---|---|---|
| `ACCEPT_NONE` | say AuthenticationOk at once | `none` |
| `ACCEPT_PASSWORD` | ask for the password in clear | `password` |
| `ACCEPT_MD5` | ask for its MD5 answer | `md5` |
| `ACCEPT_GSS`, `ACCEPT_SSPI` | start a GSSAPI or SSPI exchange, and end it when it likes (below) | `gss`, `sspi` |
| `ACCEPT_SASL` | start a SASL exchange | `scram-sha-256` |

A request that is not in the set is `E_AUTH` when it arrives, before a password could be sent;
so is an AuthenticationOk that ends nothing in the set. Three differences from libpq (documentation
32.1.2, `check_expected_areq` in its source): libpq without `require_auth` accepts every way,
this library accepts none; and libpq with both `none` and `scram-sha-256` lets a server stop
SCRAM half way, here an AuthenticationOk after AuthenticationSASL is taken only when
AuthenticationSASLFinal came before it, whatever the set is. That fits SCRAM, the only SASL
mechanism of PostgreSQL 17; a mechanism that ends without a final message would be refused. The
third is a duty that libpq does itself and this library leaves to the caller:

**With `ACCEPT_GSS` or `ACCEPT_SSPI` the caller must see its own security context complete**, with
mutual authentication, before it sends anything after `AUTH_OK`. The engine carries tokens and
cannot judge them, so a server that asks for GSS and then says AuthenticationOk, with no token
exchanged, is let in; only the caller's context knows that nothing was proven. libpq refuses there
unless its context is complete (`client_finished_auth`). `EV_B` of `AUTH_OK` gives half an answer
at no cost: `AUTH_GSS` or `AUTH_SSPI` means that no token came from the server, so there was no
mutual authentication, and the connection should be closed. `AUTH_GSS_CONTINUE` means that one
came, not that it was good.

What else the engine cannot see: whether the server's signature in SASL's final message is right.
The caller must check it (clever-sasl's `sasl_scram_verified`) before it sends anything else. Nor
does it know whether the connection is encrypted: `ACCEPT_PASSWORD` without TLS shows the
password to everybody on the way. `ACCEPT_NONE` says nothing about a client certificate, which
the server checks in TLS. The engine reports the method that led to `AUTH_OK` in `EV_B`.

## Events

`ev` is 12 words: `EV_KIND`, the message's type byte (`MSG_*`); `EV_REQ`, the request it answers,
0 for none; `EV_DONE`, 1 when no reply to that request is left; `EV_AT` and `EV_LEN`, the body;
three words by kind; and three that only `MSG_ERROR` sets. The last word is not used. A word that
the table does not give for a kind keeps what it held. Offsets are into `buf`.

| Kind | Message | `EV_A` | `EV_B` | `EV_C` |
|---|---|---|---|---|
| `MSG_AUTH` | Authentication* | the code, `AUTH_*` | offset of its data; for `AUTH_OK` the last code before it, 0 if none | length of its data |
| `MSG_VERSION` | NegotiateProtocolVersion | the minor version | options not recognized | |
| `MSG_KEY` | BackendKeyData | process ID | offset of the key | 4 |
| `MSG_PARAMETER` | ParameterStatus | length of the name at `EV_AT` | offset of the value | its length |
| `MSG_READY` | ReadyForQuery | status: `I`, `T`, `E` | the first request skipped | how many |
| `MSG_ERROR` | ErrorResponse | offset of the SQLSTATE | its length | 1: the session is over, 0: it goes on |
| `MSG_NOTICE` | NoticeResponse | offset of the SQLSTATE | its length | |
| `MSG_NOTIFY` | NotificationResponse | process ID | offset of the payload | its length |
| `MSG_FIELDS` | RowDescription | fields (`pgwire_field`) | | |
| `MSG_PARAMS` | ParameterDescription | parameters (`pgwire_param_type`) | | |
| `MSG_ROW` | DataRow | columns; their spans are in `cols` (`pgwire_rows` sets the event otherwise: "Many rows") | | |
| `MSG_COMPLETE` | CommandComplete | length of the tag at `EV_AT` | | |
| `MSG_COPY_IN`, `MSG_COPY_OUT` | CopyInResponse, CopyOutResponse | the format of the whole: 0 text, 1 binary | columns | |
| `MSG_COPY_DATA` | CopyData: the bytes at `EV_AT`, `EV_LEN` | | | |
| `MSG_COPY_DONE` | CopyDone, the server's | | | |
| `MSG_PARSED`, `MSG_BOUND`, `MSG_CLOSED`, `MSG_NO_DATA`, `MSG_EMPTY`, `MSG_SUSPENDED` | the ones without a body | | | |

The channel of a NotificationResponse is at `EV_AT` + 4 and ends one byte before `EV_B`. Each
body is checked whole before the event is given: every string has its zero byte, every count its
fields, and nothing is left over. A row's `cols` gets as many spans as it has room for; `EV_A` is
the row's own count. That count is not compared with the RowDescription's: the statement may have
been described long before.

**An error says what failed.** `EV_STEP` is the type byte of the message whose reply the error is
(`P`, `B`, `D`, `E`, `C`, `S` or `Q`) and `EV_STEP_AT` its place, from 0, among the messages of
the request that have a reply; Flush has none and is not counted. A statement cache sees so
whether the Parse failed or the Execute. `EV_GROUP` is the first request since the last
ReadyForQuery: an error undoes the work of the requests from there to `EV_REQ` as well, although
they were answered, unless a transaction block was open before (then all of the block is lost) or
they committed by themselves. It costs one word for the connection, none for a request.

**An error that ends the session** has `EV_C` 1, and every later call gives `E_ENDED`. That is an
ErrorResponse with severity FATAL or PANIC (field `V`, or `S` when there is no `V`), and any
ErrorResponse before the first ReadyForQuery. It names in `EV_REQ`, `EV_STEP` and `EV_STEP_AT` the
oldest request, and its oldest message, still without a reply: the one the server may have been
at, not certainly the cause. A request already reported over (`EV_DONE` 1) is never named again;
when no other is left, `EV_REQ` is 0. Whether the named request, and those after it, took effect
is not known.

## The reply queue

The server answers in order, but a reply does not say what it answers. `q` holds a word for every
request in flight, oldest first, and the engine moves through them as replies arrive.

A request is what one `pgwire_track` call announced: at most 12 messages with a reply, a Sync or
a Query only as the last. Its word holds a 5-bit step for each reply it waits for, the next one
lowest, and in the top 4 bits how many there were, which gives a message's place:

| Sent | Waits for |
|---|---|
| Parse, Bind, Close | ParseComplete, BindComplete, CloseComplete |
| Describe (statement) | ParameterDescription, then as a portal |
| Describe (portal) | RowDescription or NoData |
| Execute | DataRow*, then CommandComplete, EmptyQueryResponse or PortalSuspended |
| Execute, announced by `pgwire_track_copy` | one of three: CopyInResponse, and after the caller's CopyDone CommandComplete; CopyOutResponse, CopyData*, CopyDone, CommandComplete; CommandComplete at once |
| Query | results in turn, then ReadyForQuery; a result is RowDescription, DataRow*, CommandComplete, or without rows only the last, or EmptyQueryResponse |
| Sync | ReadyForQuery |

Rules make the exception: an INSERT into a table with rules that add SELECTs gives a
RowDescription and rows for each of them and then one CommandComplete, so a RowDescription may
follow rows. Every step also takes an ErrorResponse. The word is made by reading the bytes about to
be sent, not from what the caller says they are, so the two cannot disagree. A notice, a
parameter change and a notification may come at any time and belong to no request.

**After an error** in an extended-query message the server discards everything up to the next
Sync (53.2.3), a Query included. The failed request keeps the head of the queue; the only replies
that fit now are the ReadyForQuery of the next request that has a Sync, or an error of that Sync.
When it comes, the requests between are gone, and the event says so: `EV_B` is the first skipped
request, `EV_C` how many. The request that holds the Sync is counted if it had other messages,
since those were discarded too.

- `pipeline`, a Sync in every request: a failed request's own ReadyForQuery ends it and nothing
  is skipped.
- `batch`, one Sync for many: the rest of the batch is skipped, and its implicit transaction is
  rolled back, the requests that were answered included.

**An error at the Sync**, for example a deferred constraint, is the Sync's request's, not the last
query's.

**Room for a Sync.** The last free word of `q` takes only a request that ends in a Sync. So after
a request without one, a Sync still fits. If it did not, a failed batch would never end: the
server answers nothing until a Sync, and that could not be announced. A queue can be full, also
for a Sync, but then the newest request has one, and replies are coming: `E_FULL` means "read",
or, for a request without a Sync, "send one, or read".

**COPY** is a sub-protocol under Execute, and a caller asks for it: only a request announced by
`pgwire_track_copy` may get COPY messages. To every other one, and to a Query, they are
`E_UNSUPPORTED` as before, so a caller that knows nothing of COPY never meets them.

While the server reads data it takes only CopyData, CopyDone and CopyFail. It ignores a Sync, whose
answer a client would then wait for in vain, and at any other message it ends the session. Whether
a statement reads is known only when its answer is there. So:

| The COPY | `pgwire_wait` | What `pgwire_track` takes |
|---|---|---|
| has no answer yet | `WAIT_REPLY` | nothing: `E_STATE` |
| is answered by CopyInResponse | `WAIT_COPY` | the end of the data, CopyDone or CopyFail, with what follows it in the same buffer, a Sync as a rule |
| its end is announced | `WAIT_REPLY` when a Sync or Flush is behind it | everything |
| is answered by CopyOutResponse or CommandComplete | as for any request | everything |
| failed, or is skipped after an earlier error | `WAIT_SYNC` until a Sync is announced | everything; no end of data |

That gives each COPY exactly one Sync, in each of the three moments an error can come: before the
answer and while data is sent none is out, and `WAIT_SYNC` asks for it; after the end it is out
already, and `WAIT_REPLY` says so. An end that was sent before its sender saw the error does no
harm: the server drops it.

- CopyData is not announced. It has no reply, and a look at each piece would cost time for nothing.
  So nobody here sees whether one was sent to its end, and the caller has to: after a CopyData that
  was cut short, the server takes the next bytes, a Sync too, for the rest of the data. This holds
  after an error as well, when the server only drops what it reads.
- A statement that is no COPY can be announced as one, for its text is not looked at. When it ends
  without a row it passes; a DataRow, EmptyQueryResponse or PortalSuspended is `E_UNEXPECTED`.
- `pgwire_track` looks for an end of data first: bytes that begin with a whole CopyDone or CopyFail
  are `E_STATE` when the server does not read, whatever follows them (before COPY was spoken here, `E_ARG`).
- An error at the Sync, and a FATAL behind CommandComplete, have the Sync's request in `EV_REQ`.
- The Flush behind the Execute is asked for (`E_ARG`), because none can follow.
- CommandComplete before the end of the data is `E_UNEXPECTED`, in both directions.
- `MSG_COMPLETE` does not say that the rows are kept: a deferred constraint fails at the Sync, and
  so does the commit. ReadyForQuery says it.
- A COPY can only be the last message of its request, and only in the extended protocol. CopyBoth
  (replication) stays unsupported.

**What is still to come** has three answers.

- `pgwire_pending`: the requests still owed a reply. A request leaves when an event says
  `EV_DONE` 1, or when the first reply to the Sync that ended its skipping is read.
- `pgwire_queued`: the words of `q` in use. It is one more than `pgwire_pending` between the error
  of a request that has no Sync and the next ReadyForQuery: that request is over, but its word
  marks where the skipping began.
- `pgwire_wait`: what to do for the next reply.

| | Meaning | Do |
|---|---|---|
| `WAIT_NOTHING` | nothing is owed, or the connection has ended | |
| `WAIT_REPLY` | the server will answer | receive |
| `WAIT_FLUSH` | neither Sync, Query nor Flush was announced after the oldest message without its reply, and the server may keep that reply until one is sent (53.2.3) | send Flush or Sync |
| `WAIT_SYNC` | a request failed and no Sync was announced after it: the server discards everything else, a Flush and a Query too | send Sync |
| `WAIT_COPY` | the server reads COPY data | send CopyData, or announce and send the end; look for an error now and then |

A Flush counts where it stands: alone (`pgwire_track` returns 0 for it), or between the messages of
a request, for those before it. This takes three words of the state, none per request.

A reply that fits no step, with an empty queue or in the wrong place, is `E_UNEXPECTED` and ends
the connection. So does an ErrorResponse that is not fatal while nothing is in flight.

A step has 5 bits and 19 of its 32 values are used. COPY took six of them and two words of the
state: the newest COPY without an answer, and whether the server reads its data.

### What other clients do

From their sources, read in December 2026 (libpq of PostgreSQL 17, the others' main branches).

| | How a reply finds its request | A reply that does not fit |
|---|---|---|
| libpq | a command queue with a class for each entry; a pipeline's skipped commands give `PGRES_PIPELINE_ABORTED`, one by one | while idle a notice, and the message is dropped; while busy an error result, and the message is dropped. The connection goes on |
| pgx (pipeline mode) | a queue of request types; after an error it drops entries up to the Sync | an error, the connection is closed |
| tokio-postgres | a channel for each request, released by ReadyForQuery, so every request has its own Sync | an error of the request that reads it, and the connection goes on; when no request waits, the connection ends |
| pgjdbc | five queues, one for each message type, and a Sync forced before the replies could fill a buffer | an exception, the connection is marked broken |

This library takes one queue, as libpq, pgx and tokio-postgres do: five have to be kept in step.
It differs in three places. Requests may share a Sync, which tokio-postgres cannot express, and
which pays when many small queries go together. What was skipped is one range in one event, not an
event for each. And a reply that does not fit always ends the connection, as in pgx and pgjdbc:
going on after it is how a client gives one query's rows to another.

## Writing

Each `pgwire_put_*` writes one message at `out[at ..]` and returns the next offset. Room and
arguments are checked before the first byte is written, and an error given as `at` is returned,
so a chain is checked once, at its end. A zero byte in a name or a query is refused: the server
would read would read the rest as other fields (libpq cannot be given one, its strings end there).

The server reads no message over a length that depends on its type; it closes the connection,
with a line in its own log only. The writers refuse such a message with `E_LONG`. The limits are
from the sources of PostgreSQL 17 (`libpq/libpq.h`, `libpq/pqcomm.h`, `libpq/auth.c`,
`libpq/auth-sasl.c`, `tcop/postgres.c`, `tcop/backend_startup.c`):

| Message | Greatest length field | In the server | Tested |
|---|---|---|---|
| StartupMessage | 10004 | `MAX_STARTUP_PACKET_LENGTH` | live, and one more |
| Describe, Close, Execute, CopyFail | 10000 | `PQ_SMALL_MESSAGE_LIMIT` | live, and one more |
| Query, Parse, Bind, CopyData | 0x3FFFFFFE | `PQ_LARGE_MESSAGE_LIMIT` | the refusal, `tests/limits.c`; not against a server |
| PasswordMessage | 65535 | `PG_MAX_AUTH_TOKEN_LENGTH` | live, and one more |
| GSSResponse | 65535 | `PG_MAX_AUTH_TOKEN_LENGTH` | the refusal; not against a server |
| SASLInitialResponse, SASLResponse | 1024 | `PG_MAX_SASL_MESSAGE_LENGTH` | the first live, and one more, which is answered with 28P01 |

The server compares the startup message without the length field itself, so its 10000 is 10004
here. CancelRequest, SSLRequest, Sync, Flush, CopyDone and Terminate have one length.
PostgreSQL 18 gives every SASL mechanism a limit of its own.

An option of the startup message may not be named `user` or `database`: the server takes the last
of two, so an option that came from elsewhere would replace the argument (`E_ARG`). An empty
password is `E_ARG` as well: the server refuses it whatever the role's password is.

Bind takes the parameters in the form they have in the message, a length and the bytes, which
`pgwire_param_*` write one after the other into a buffer of the caller. The writer checks that
they are exactly the count given. This keeps one Bind call for any number and type of parameters
without a list of pointers. Formats are given as in the protocol: none (text), one for all, or
one for each.

## Values

The accessors read the binary format and check the length against the type, as pgx and
tokio-postgres do: reading an int8 column as int4 is `E_WIDTH`, never half a number. NULL is
`E_NULL`, apart from every value. int2, int4 and int8 give an I64. They do not look at the
column's type OID; that belongs to the layer that keeps statements. Floats cross the C ABI as
their IEEE 754 bits (`pgwire_float4_bits` and the three like it), because `clever header` 0.5.0
has no C type for them; for CleverLang callers `pgwire_float4` and the like convert. A column in text format is
the span itself.

A NaN is the exception to "exactly": CleverLang has one NaN (SPEC-v3 5.7), so `pgwire_float4`,
`pgwire_float8` and the writers of the same names lose a NaN's sign and payload. It stays a NaN.
The `_bits` functions, which are all the C ABI has, keep every bit.

## What the caller decides

- **Authentication.** Which ways are accepted, whether TLS is needed for them, and that the
  server's signature is right (see "Authentication").
- **Deadlock.** A caller that only writes stops the server when the socket buffers fill. Read
  while writing.
- **Overlap.** Buffers that are written must not overlap buffers that are read.
- **Null in C.** A pointer may be null where its length is 0: an empty name, no formats, no
  options. The state, the event and the other arrays without a length must be there.

## What is proven

By Clever's kernel, in `src/laws.clvr` (58 laws, one more tested) and at two loops. Three laws
are about exports, that is about the function an export does nothing but call; the two about
`pgwire_track` are stated for a queue of 2 words:

- `track_keeps_error`: `pgwire_track` returns the error that ended the connection, whatever it is
  given (`poison_example` is a concrete call that shows the law is not empty; it is tested).
- `track_needs_ready`: with no error kept, `pgwire_track` is `E_STATE` in every phase but the one
  the first ReadyForQuery starts.
- `int4_inside`: `pgwire_int4` gives a value only for a span of 4 bytes inside the buffer
  (`int4_example`: for one such span it does).

Besides, the `@noabort(strict)` obligation of all 50 exports is proven: on any bytes, any state and any
arguments they do not trap, and every loop ends. A read or write outside a buffer would be a trap,
so there is none.

The other laws are about the functions the exports are built from. Read them as "this part is
right"; that the exports put the parts together as this document says is **tested**.

- **results**: every code is an error, no smaller value is, and the codes differ.
- **frames** (`frame_inside`, `frame_verdict_early`, `frame_needs_more`): the size of a message is
  an error, 0, or 5 to the bytes received, and always the length field plus one; whether a length
  is refused does not depend on how much has arrived; 0 is given only when bytes are missing.
- **values** (`value_inside`, `span_inside`, `signed_fields`, `signed_wide_fields`): one column
  moves the position on by at least 4 and not past the message's end, and its span lies between;
  the check of a span takes only one inside the buffer with its type's width; the sign of an
  Int16 and an Int32 is extended.
- **phases** (`ready_needs_auth`, `starting_needs_ok`, `next_gate`): the phase becomes READY only
  by a ReadyForQuery after AuthenticationOk; the check at the start of `pgwire_next` gives a kept
  error first.
- **authentication** (`auth_*`): AuthenticationOk is accepted only after a method whose bit is
  set; after SASL only when AuthenticationSASLFinal came; without any request only with
  `ACCEPT_NONE`; and a request for the password in clear only with `ACCEPT_PASSWORD`.
- **steps** (`step_*`, `async_no_step`): only a Sync or a Query ends with ReadyForQuery, only an
  Execute or a Query in its rows takes a row and it stays where it is, an error in an
  extended-query step makes the request skip, an asynchronous message moves no step.
- **COPY** (`copy_*`): only the steps that `pgwire_track_copy` makes take a COPY message; while the
  server reads, no reply but an error fits, and nothing can be announced but the end of the data;
  an end is taken only then; nothing goes behind a COPY without an answer, unless the server skips
  it; and whenever `WAIT_SYNC` asks for a Sync, no COPY stands in its way. These are laws about
  `copyGate`. That `pgwire_track` asks it, with the right words of the state, is tested, not
  proven: `simp` does not get through the whole function.
- **the queue** (`word_*`, `place_inside`, `row_keeps_word`, `slot*`, `room_inside`,
  `sync_has_room`): a reply changes only the lowest step of a request's word and keeps the later
  ones and the number of messages; a message's place is below that number; a slot is inside `q`
  and two requests in flight never share one; the test for room says no when `q` is full; if a
  request without a Sync had room, a Sync after it has.
- **waiting** (`oldest_is_not_over`, `wait_for_sync`, `wait_for_flush`): the request a FATAL names is one in the
  queue that is not reported over; `WAIT_SYNC` is answered exactly when the oldest is over and no
  Sync was announced after it, `WAIT_FLUSH` exactly when it is not over and the newest Sync, Query
  or Flush stands before its oldest message without a reply.
- **skipping** (`skipped_*`, `sync_inside`): the number skipped is at most the requests between the
  failed one and the Sync, and 0 when the Sync is the failed request's own; the search for the
  Sync stays between head and tail.
- **strings** (`string_end_inside`, the contract of `stringEnd`): the end found is inside the
  message and is a zero byte, or is the message's end.
- **many rows** (`row_size_is_next`, `row_size_value`, `rows_step_is_next`, `col_next_is_value_next`,
  `col_skip_is_value_next`, `row_room_inside`, `span_offset_exact`, `span_null_word`): the size
  `pgwire_rows` takes a row at is non-zero exactly when `pgwire_next`'s frame check, its test of
  a DataRow's length and the count against the width allow it, and then it is the frame check's;
  the step it needs of the oldest request is the one `pgwire_next` needs for a DataRow; the
  column functions it has of its own, written so that `valueNext` stays called once, are
  `valueNext`'s; the room test keeps the words it writes inside `spans`; an offset from `at` and
  a NULL's length are not cut by the U32 they are written in, given that the row ends within 2^32 bytes of `at`: that the loop makes that check is only tested (`tests/limits.c`). That `st` and `q` are not changed is
  the type (`&`, not `&mut`). The export itself is proven not to trap.

**Only tested**, by the programs below:

- a reply is never attributed to another request, also after an error, and an error names the
  right message and group.
- the number of skipped requests is the right one; the laws give only its bounds.
- every column span of a row lies in its message. One step of the loop is proven
  (`value_inside`), and that all of them together end exactly at the message's end is checked at
  run time, but the statement for the whole loop is not proven. The same goes for the offsets of
  the other events.
- the result of `pgwire_next` is an error, 0, or at least 5 and at most what was received.
- every later `pgwire_next` repeats the error that ended the connection. The check that does it
  is proven (`next_gate`); for the whole function the prover did not finish in 350 seconds.
- `pgwire_track` takes nothing when the queue is full. The prover does not close the goal, though
  the test for room it calls is proven (`room_inside`).
- an empty queue refuses a reply, so the head never passes the tail (the prover did not finish).
- `pgwire_track` asks `copyGate` first, and an end of COPY data it takes is taken whole, together
  with what follows it, or not at all.
- the accessors other than `pgwire_int4` give no value for a span outside the buffer.
- the writers: their bytes, their limits, and that nothing is written on an error.
- `pgwire_rows` gives what a loop on `pgwire_next` gives: the same bytes, the same rows with the
  same spans and request, the event of "Many rows", no word of `spans` written but those of the
  rows taken, and then the same answer from the next `pgwire_next`. The loop is the model
  (`tests/rows/`), over every state of a connection it can be in, every end of the bytes, and
  hostile streams; the two row loops are not proven equal.

**Not claimed**: that the checks are those of PostgreSQL's own client, or that a server that
follows the documentation is always understood. That rests on the tests.

## Tests

`tests/run.sh` (its head lists the steps). Expected values come from the documentation or the
server.

- `tests/vectors/`: every message written and read, against bytes assembled by hand from 53.7;
  every writer at four offsets in every buffer that is too small, and with an earlier error;
  every limit below 1 GiB at its edge; every way to log in with and without its bit; what an
  error names, and what is pending, queued and awaited around it; the refusals, and that they
  last.
- `tests/pipeline/`: a model of the server, written from 53.2, answers random requests in both
  modes with errors at random steps, also at the Sync, asynchronous messages between, COPY in all
  its three forms, and in one round of four the end of the session at a random message. While a
  COPY stands in the way, the next requests and a Flush are offered and must be refused,
  with nothing changed. The bytes arrive in random pieces.
  Every event must be the one the model says, and before every call `pgwire_pending`,
  `pgwire_queued` and `pgwire_wait` too. Then the same
  streams with bytes changed or cut: no trap, no span outside, no request number that goes back
  or was never given.
- `tests/live/`: a PostgreSQL 17 server: simple and extended queries, a portal read in parts,
  500 rows of five columns (a NULL, an empty text, text, int8) read with `pgwire_rows`,
  Flush, 200 requests in flight in each mode with errors, a deferred constraint at the Sync,
  every binary value both ways, a notice, a notification, also from a login trigger, a cancel, a
  table with two rules, the limits marked live above, COPY in both directions, in binary and of
  a file, with every way it can fail and with two in one transaction, a login with a password in clear, the
  refusal of a server that asks for another way, SCRAM's first two messages and a refused proof,
  and a session the server ends, also after a failed request.
- `tests/rows/`: `pgwire_rows` against a loop on `pgwire_next` (the loop takes a DataRow of the
  width asked for while a call on a copy of the connection says it is one, then reads it for
  real, and stops before anything else). Random connections: a request at a step that takes
  rows, or not, more requests behind it, before AuthenticationOk, before the first
  ReadyForQuery, ended, not a connection, a smaller limit. Random streams: rows of the width, of
  another width, with a wrong length, count or column, other messages, bytes changed; every end
  of the bytes; widths 0, 1, many; spans of every length; a queue that is not the connection's.
  The result, the state, the event, the spans (and that the others are untouched), and what
  `pgwire_next` then says must be the same. Then whole conversations are read in random pieces
  with `pgwire_rows` first and with `pgwire_next` alone: the same events, rows and state.
- `tests/limits.c`: the 1 GiB limits, through the C in `dist/`; and the end of a U32 offset
  for `pgwire_rows`, with two rows of 2^31 bytes in 4 GiB of address space.

## Many rows

`pgwire_next` gives one row a call, with 12 event words and 16 bytes of span a column.

`pgwire_rows(st, q, buf, at, end, ev, spans, width)` gives many. From `buf[at]` on it takes
DataRows as long as they are whole, have exactly `width` columns, `pgwire_next` would give
them as DataRows now, and `spans` has room for them; it stops before anything else and does not
judge it, so an error, a CommandComplete, a row of another width, a row that breaks its format and
a message that is not all there are left to the `pgwire_next` that follows, at the offset it
returns. That is the whole contract, and what each part means:

- **The result** is the bytes of the rows, 0 for none. It is never an error, whatever it was
  given: a bad `at`, `end` or queue, an ended connection and a state that is not a connection give
  0, and `pgwire_next` says why. So a caller that tries it first after every receive and then goes
  on with `pgwire_next` needs no case of its own.
- **Equal to the loop.** n rows by one call and n calls of `pgwire_next` give the same state
  (`st` and `q`: a DataRow never changes a request's word, law `row_keeps_word`, and so the call
  takes them read-only), the same request, the same spans, and the same answer to the next call.
  Each row is judged as `pgwire_next` judges it: the phase must be ready, the oldest request must
  be at a step that takes a row (an Execute, or a Query after its RowDescription), the length field
  must be 6 or more and at most the limit, the body must be whole, its count must be `width`, and
  its columns must fill it to the last byte (`E_MALFORMED` in `pgwire_next`). The limit is the
  connection's own, after the first ReadyForQuery.
- **Width 0** (`SELECT FROM t`) has no spans. The rows are counted, any number of them.
- **Room.** A row takes 2 * `width` words of `spans`, and the call takes as many rows as fit; a
  `spans` shorter than one row gives 0. No other word of `spans` is written, also not those of a
  row that is refused: each row is read once to see that it is whole, and only then written.
  (Written as it was read, the row after the last good one would have been scribbled on; the
  caller keeps its own data behind the slice it passes.) A width over 65535 has no row.
- **Spans** are U32 offsets from `at` and lengths: column c of row r is at `spans[2 * (r * width +
  c)]` and the word after it. A NULL has the length `NULL_SPAN`, 0xFFFFFFFF, which no value has: a
  message is below 2^31 bytes, and an empty value has length 0. A value that begins 2^32 or more
  bytes from `at` could not be written, so the call stops before a row that ends that far; the
  first row never does, as a message has at most 2^31 bytes.
  A caller tests a length for `NULL_SPAN` before it gives it to an accessor, which knows NULL
  as `NULL_LEN`: `pgwire_int4` given `NULL_SPAN` says `E_WIDTH`, not `E_NULL`. The offsets count
  from `at`, so they index `buf` as `at + spans[k]`; used as they are they are right only when
  `at` is 0. (README.md has an example, run by `tests/vectors` with `at` 3.)
- **The event** is set only for a result above 0, and in the words of a row event: `EV_KIND`
  `MSG_ROW`, `EV_REQ` the request, `EV_DONE` 0, `EV_AT` and `EV_LEN` the bytes taken, `EV_A` the
  width, `EV_B` the number of rows, `EV_C` 0; the other words are kept. After 0 it is as it was.

**Why this signature.** It is the one the sketch had, with three differences. `st` and `q` are
read-only, which the type states for the caller and the compiler checks, where a loop on
`pgwire_next` needs a test to show it. The result is a byte count and nothing else, because the
caller's next step is `pgwire_next` in every case; a result that could be an error would make
every call site read two kinds of answer for one it would read anyway. And `spans` is a slice of
U32: the span of a column is 8 bytes where `pgwire_next`'s is 16, which halves the memory the
caller reads back, and the measurements in BENCHMARKS.md (U32 against U64) are the reason it is not
U64. A call with a row limit is a call with a shorter `spans` (`spans.sub(0, 2 * width * n)`).
Nothing is kept between calls.

**Cost.** BENCHMARKS.md has it. The speed depends on the number of places the program calls it from, for the
compiler inlines it from one and not from two or more. Measured by the independent review, ns a row: one
column, 15-byte rows: 19.4 to 21.7 for `pgwire_next`, 12.9 to 13.5 for `pgwire_rows` from two places, 10.2 to
11.0 from one; five columns, 63-byte rows: 32.9 to 34.8, 34.0 to 36.5 and 28.7 to 29.0. So a caller calls it
from one place, its refill function; then it is 16 to 20% faster for five columns, and from two places it is
not faster there. When it takes nothing it costs about 5 ns, a message that is not a DataRow being the
cheapest refusal. `pgwire_next` is the same source, byte for byte (`src/backend.clvr` did not change), and
measured the same before and after, within the noise of the machine; added to a program, any call that never
runs moves it by a few percent. A row is read twice, which costs for wide rows; a variant that wrote spans
while reading was faster, and was not taken for the reason under "Room".

## Part of a row

A row must be in the buffer whole, up to the limit. `MSG_ROW_PART` (324, no type byte) is reserved
for an event that gives a part of one, for values too large to hold. The engine never gives it now,
and a caller should treat an unknown kind as an error.

## Limits

The function call, CopyBoth, and COPY in a Query end the connection with `E_UNSUPPORTED`, and so
does a request for Kerberos V5 (code 2), which no supported server sends. The MD5 answer (`md5` and the hex digits)
and a GSS or SSPI token are written, not computed. Protocol 3.2 and its longer cancel keys are
not requested; a BackendKeyData whose key is not 4 bytes is refused. A CommandComplete's tag is
given as text, its row count is not parsed. A request has at most 12 messages with a reply and a
queue at most 2^32 words. `pgwire_rows` offers no row limit apart from the room in `spans`, and
no part of a row. A completed SCRAM login is not part of the tests here: it needs the
hashes of another package. The library has not been audited, and fuzzed only as described above.
