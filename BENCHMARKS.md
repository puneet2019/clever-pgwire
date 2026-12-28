# Benchmarks

The figures in the tables below were measured on one core of a shared virtual machine (Intel Haswell) with CleverLang 0.4.2, `clever build --release`, `taskset`
to one core, the best of 35 runs of each figure, and the range over five processes. Rows are 200,000 in one
buffer; no socket. Those that read columns read every one with its accessor and check the sum. 23 and 24
December 2026. They are the figures of 0.4.2 and are kept as they were.

## CleverLang 0.4.3

On 0.4.3 a program is built in several modules by default, and no longer with ThinLTO, so a loop that calls `pgwire_next` across modules can be slower than before. `bench/rows` on an ARM64 Mac (Apple silicon, a
container, `clever build --release`, five rounds each, medians, 0.4.2 and 0.4.3 in turn), 15-byte rows and 63-byte rows with every column read:

| Row | 0.4.2 | 0.4.3, default build | 0.4.3, `--cgu 1` |
|---|---:|---:|---:|
| 15 bytes, 1 column | 5.4 ns | 7.1 ns | 5.4 ns |
| 63 bytes, 5 columns | 11.3 ns | 12.6 ns | 10.9 ns |

So **a program that loops `pgwire_next` itself builds with `clever build --cgu 1` if that loop matters**: with one codegen unit 0.4.3 gives what 0.4.2 gave, on ARM64 (not measured on x86-64). It is a speed switch, not a need.
`pgwire_rows` is 3 to 6 per cent faster on 0.4.3 in the default build. The client `pgclient`, which calls pgwire from one module of its own, loses nothing (its own benchmark, `tests/run.sh --suite bench`, 0.277 s against 0.281 s for the cursor over 5 million rows).

## pgwire_next, one call a row

`bench/rows/`: each row read with `pgwire_next` (framing, every check, the reply queue, the column spans) and
every column with its accessor.

| Row | Time a row | Rows a second | Bytes |
|---|---:|---:|---:|
| 15 bytes: int4 | 17.4 to 17.6 ns | 57 million | 851 to 861 MB/s |
| 63 bytes: int4, int8, text of 16, NULL, float8 | 35.3 to 36.9 ns | 27 to 28 million | 1707 to 1785 MB/s |

(Measured on 23 December, before `pgwire_rows`.) These are upper bounds for a client: a real one also pays for
the socket. No other client was measured this way, so they compare with nothing.

### Does pgwire_rows change it?

`src/backend.clvr` is the file of before, byte for byte, and `pgwire_next`'s callees are the same functions;
`pgwire_rows` has its own copies of the two it would have shared (`valueNext`, the reply step). The same
`bench/rows` program built against the sources before (`work/pgwire-r2`) and after, alternating, five runs
each, on 24 December:

| Row | Before | After | After, a call of `pgwire_rows` that never runs added | Before, a call of `pgwire_put_bind` that never runs added |
|---|---:|---:|---:|---:|
| 15 bytes | 15.9 to 18.4 ns (mean 16.8) | 16.5 to 18.7 ns (mean 17.5) | 18.7 to 19.9 ns (mean 19.5) | 17.8 to 18.6 ns (mean 18.3) |
| 63 bytes | 31.9 to 37.0 ns (mean 34.3) | 32.6 to 36.3 ns (mean 34.8) | 34.3 to 37.3 ns (mean 36.0) | 31.3 to 33.6 ns (mean 32.7) |

Before and after are within the noise of the machine (the ranges of the five runs overlap). With a call that
never runs added to the program, the time of `pgwire_next` moves by 4 to 9% for 15-byte rows, one way or the
other: a control that adds a call to another export of the library (`pgwire_put_bind`, which has nothing to
do with rows) moved it by 4%, and the 63-byte rows by 5% the other way. That is the layout of the code in the
binary, not a cost of the new function; but the 9% of the 15-byte rows with `pgwire_rows` linked in is the
largest figure. (`bench/rows` is built against the library in the
directory above it: `cd bench/rows && clever build --release --no-lock -o /tmp/r && /tmp/r/rowsbench`.)

### Does COPY change it?

Both programs built against the sources before and after COPY, alternating, nine processes each, on another
machine (a container on an Apple silicon Mac, CleverLang 0.4.3, 29 December; compare only within this table).
Median, and the range:

| Row, read with `pgwire_next` (`bench/rows`) | Before | After |
|---|---:|---:|
| 15 bytes, 1 column | 6.83 ns (6.74 to 7.08) | 6.84 ns (6.73 to 7.10) |
| 63 bytes, 5 columns | 12.63 ns (12.59 to 12.78) | 12.66 ns (12.48 to 12.79) |

The medians of `bench/many` for rows moved by -2.6 to +1.0%, inside their ranges.

## pgwire_rows, many rows a call

`bench/many/`: the same rows, read with `pgwire_next` (one call a row) and with `pgwire_rows` taking 16, 64 or
256 rows a call, columns read from the spans. The width is a number the compiler cannot see, as a client's is.
Times a row, range of five processes, in this program, whose `pgwire_next` is slower than `bench/rows`' (the
state is not known to the compiler here; compare within a table, not across):

| Row | `pgwire_next` | `pgwire_rows`, 16 a call | 64 a call | 256 a call |
|---|---:|---:|---:|---:|
| 15 bytes, 1 column | 23.8 to 26.7 ns | 14.7 to 16.8 ns | 13.9 to 15.5 ns | 13.6 to 15.1 ns |
| 63 bytes, 5 columns | 41.2 to 44.0 ns | 39.2 to 43.7 ns | 36.5 to 41.3 ns | 37.2 to 40.8 ns |

Without reading a column, so that only the call is measured:

| Row | `pgwire_next` | `pgwire_rows`, 64 a call |
|---|---:|---:|
| 15 bytes | 19.9 to 24.9 ns | 10.7 to 12.4 ns |
| 63 bytes | 36.8 to 38.8 ns | 32.3 to 34.5 ns |

These two tables are those of the first measurement. They do not hold in general for five columns; the next
section replaces the claim.

### Call sites, and why the figures differed

Whether `pgwire_rows` is faster than `pgwire_next` for five columns depends on the compiler inlining it, so on
the number of places the program calls it from. The independent review (docs/review/pgwire-verify.md, "Third
round", section 4) measured it so, 400 alternating runs in two processes, one span of each row read,
ns a row:

| | `pgwire_next` | `pgwire_rows`, called from two places | called from one place (inlined) |
|---|---:|---:|---:|
| 15 bytes, 1 column | 19.4 to 21.7 | 12.9 to 13.5 | 10.2 to 11.0 |
| 63 bytes, 5 columns | 32.9 to 34.8 | 34.0 to 36.5 | 28.7 to 29.0 |

For one column the call is faster in both cases (35 to 40%, and 45 to 50% from one call site). For five
columns it is 16 to 20% faster from one call site and not faster from two or more: the third case measured,
three calls told apart by the width, lost the gain (33 to 35 ns). A width known at compile time gained little
more (24 to 27 ns). The caller should therefore call it from one place, its refill function. Through the C in
`dist/` it is never inlined, unless compiled with the caller. The review read the machine code of the first
case only.

Why the first figures of this file differed from each other, 18 ns and 43 ns a 63-byte row for the same function:
- 18 ns came from a caller that called it from one place and only looked at `EV_B`: the writes to its local
  `spans` were dead, and the compiler deleted the whole second pass. That is half of the work, not a speed of
  the function. (The review saw this in the disassembly.)
- 43 ns is partly the machine: one compiled function called again and again moves between 32 and 45 ns in phases
  of a few tenths of a second, so a "best of 35" of 8 ms runs can lie wholly in a slow phase, and figures taken
  one after the other do not compare. Variants have to alternate within one process.

The figures of this file taken before that (the tables above, U32 against U64 below) came from one process each
with variants one after the other; read them as indications, and the table of this section as the measurement.
The comparison of U32 and U64 below was made inside one program with the same call-site structure for both, and
stands as far as it goes: no difference outside the noise.

### U32 against U64 spans

A copy of the function with U64 spans (`work/pgwire-rows/bench`, not in the library), in the same program, five
runs, 64 rows a call (the others agree):

| Row | U32 spans | U64 spans |
|---|---:|---:|
| 15 bytes | 13.9 to 15.5 ns | 13.6 to 14.7 ns |
| 63 bytes | 36.5 to 41.3 ns | 36.8 to 42.8 ns |

The ranges overlap: U64 is not faster, apart from maybe half a nanosecond on narrow rows, and takes twice the
memory. U32 it is.

### When it takes nothing

A call 10 million times on a connection at an Execute, ns a call (range of five processes), `spans` of 64 words:

| What is next | Time a call |
|---|---:|
| a CommandComplete | 5.0 to 5.4 ns |
| no room in `spans` for a row | 5.3 to 5.7 ns |
| not a connection | 5.6 to 5.7 ns |
| a row of another width | 13.1 to 13.4 ns |
| a row with a byte left over (read once, then refused) | 17.6 to 17.9 ns |

The checks are ordered so that the refusals a client meets most, a message that is not a DataRow and a
`spans` that is full, come first and cost the call. A first version asked the reply queue before looking at
the message, and its refusal of a CommandComplete took 12.8 ns.

### A result of one row

A row and a CommandComplete, the connection put back before each pair (that costs the same in both), 5 million
pairs: `pgwire_next` twice 84.4 to 87.7 ns, `pgwire_rows` then `pgwire_next` 76.8 to 79.8 ns. A client that
tries `pgwire_rows` first after every receive loses nothing when the answer is one row.

```sh
cd bench/many && clever build --release --no-lock -o /tmp/m && taskset -c 2 /tmp/m/manybench
```
