/* The greatest Query, Parse, Bind, CopyData and value, too long for the other tests: a length field of
   0x3FFFFFFE is taken and one more is E_LONG (tests/run.sh, against dist/). The sources are
   1 GiB of zero pages that are never written, so this needs address space, not memory: up to
   the limit the refusal is another one, for a zero byte (E_NUL) or for room (E_SPACE).
   And pgwire_rows against the end of what a U32 offset says: two DataRows of 2^31 bytes (the
   greatest message) in 4 GiB of zero pages, of which the second ends 2^32 bytes from `at` and
   is left to pgwire_next, and one that is a byte shorter and is taken. */
#define _DEFAULT_SOURCE
#include <stdio.h>
#include <sys/mman.h>
#include "clever_pgwire.h"

static int bad;

static void is(const char *what, uint64_t got, uint64_t want) {
  if (got != want) { printf("FAIL  %s: %llx\n", what, (unsigned long long)got); bad = 1; }
}

static void put32(uint8_t *p, uint32_t v) {
  p[0] = (uint8_t)(v >> 24); p[1] = (uint8_t)(v >> 16); p[2] = (uint8_t)(v >> 8); p[3] = (uint8_t)v;
}

/* a DataRow of one column at p, n + 1 bytes in all, the column filling it */
static void row(uint8_t *p, uint32_t n) {
  p[0] = 'D'; put32(p + 1, n); p[5] = 0; p[6] = 1; put32(p + 7, n - 10);
}

static void rows(void) {
  const uint64_t two32 = 0x100000000ull;
  const uint8_t auth[9] = {'R', 0, 0, 0, 8, 0, 0, 0, 0}, ready[6] = {'Z', 0, 0, 0, 5, 'I'};
  const uint8_t request[15] = {'E', 0, 0, 0, 9, 0, 0, 0, 0, 0, 'S', 0, 0, 0, 4};
  uint64_t st[CLEVER_PGWIRE_ST_WORDS], q[4], ev[CLEVER_PGWIRE_EV_WORDS], cols[4] = {0};
  uint32_t sp[4] = {0xA5A5A5A5u, 0xA5A5A5A5u, 0xA5A5A5A5u, 0xA5A5A5A5u};
  uint8_t *z = mmap(0, two32 + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (z == MAP_FAILED) { puts("FAIL  mmap"); bad = 1; return; }
  is("init", pgwire_init(st, q, 4, CLEVER_PGWIRE_ACCEPT_NONE, 0, CLEVER_PGWIRE_INT32_MAX), 0);
  is("AuthenticationOk", pgwire_next(st, q, 4, auth, 9, 0, 9, ev, cols, 4), 9);
  is("ReadyForQuery", pgwire_next(st, q, 4, ready, 6, 0, 6, ev, cols, 4), 6);
  is("Execute, Sync", pgwire_track(st, q, 4, request, 15, 0, 15), 1);
  row(z, 0x7FFFFFFF);
  row(z + 0x80000000ull, 0x7FFFFFFF);
  is("two rows of 2^31 bytes: the first", pgwire_rows(st, q, 4, z, two32 + 4096, 0, two32, ev, sp, 4, 1), 0x80000000ull);
  is("  one row", ev[CLEVER_PGWIRE_EV_B], 1);
  is("  its offset", sp[0], 11);
  is("  its length", sp[1], 0x7FFFFFF5);
  is("  the words behind are not written", sp[2], 0xA5A5A5A5u);
  is("  nor the last", sp[3], 0xA5A5A5A5u);
  row(z + 0x80000000ull, 0x7FFFFFFE);
  is("a second row that ends at 2^32 - 1", pgwire_rows(st, q, 4, z, two32 + 4096, 0, two32, ev, sp, 4, 1), 0xFFFFFFFFull);
  is("  two rows", ev[CLEVER_PGWIRE_EV_B], 2);
  is("  the offset of the second", sp[2], 0x8000000Bu);
  is("  its length", sp[3], 0x7FFFFFF4);
  is("  and pgwire_next reads the first", pgwire_next(st, q, 4, z, two32 + 4096, 0, two32, ev, cols, 4), 0x80000000ull);
  munmap(z, two32 + 4096);
  if (!bad) puts("pgwire_rows: a row that ends 2^32 bytes from `at` is left to pgwire_next, one byte less is taken");
}

int main(void) {
  const uint64_t max = 0x3FFFFFFE; /* PQ_LARGE_MESSAGE_LIMIT: MaxAllocSize - 1 */
  uint8_t out[64], n[1] = {0};
  uint16_t f[1] = {0};
  uint32_t ty[1] = {23};
  uint8_t *z = mmap(0, max + 4096, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (z == MAP_FAILED) { puts("FAIL  mmap"); return 1; }
  /* Query: length 4, text, zero byte */
  is("Query", pgwire_put_query(out, 64, 0, z, max - 5), CLEVER_PGWIRE_E_NUL);
  is("Query, one more", pgwire_put_query(out, 64, 0, z, max - 4), CLEVER_PGWIRE_E_LONG);
  /* Parse: length 4, two Strings, Int16, an Int32 for each type */
  is("Parse", pgwire_put_parse(out, 64, 0, n, 0, z, max - 12, ty, 1), CLEVER_PGWIRE_E_NUL);
  is("Parse, one more", pgwire_put_parse(out, 64, 0, n, 0, z, max - 11, ty, 1), CLEVER_PGWIRE_E_LONG);
  /* Bind: length 4, two Strings, Int16, a format, Int16, the values, Int16, a format */
  for (uint64_t more = 0; more < 2; more++) {
    uint64_t v = max - 16 + more, d = v - 4;
    z[0] = (uint8_t)(d >> 24); z[1] = (uint8_t)(d >> 16); z[2] = (uint8_t)(d >> 8); z[3] = (uint8_t)d;
    is(more ? "Bind, one more" : "Bind", pgwire_put_bind(out, 64, 0, n, 0, n, 0, f, 1, z, v, 1, f, 1),
       more ? CLEVER_PGWIRE_E_LONG : CLEVER_PGWIRE_E_SPACE);
  }
  is("a value", pgwire_param_bytes(out, 64, 0, z, max), CLEVER_PGWIRE_E_SPACE);
  is("a value, one more", pgwire_param_bytes(out, 64, 0, z, max + 1), CLEVER_PGWIRE_E_LONG);
  /* CopyData: length 4, the data */
  is("CopyData", pgwire_put_copy_data(out, 64, 0, z, max - 4), CLEVER_PGWIRE_E_SPACE);
  is("CopyData, one more", pgwire_put_copy_data(out, 64, 0, z, max - 3), CLEVER_PGWIRE_E_LONG);
  if (!bad) puts("Query, Parse, Bind, CopyData: 0x3FFFFFFE is the greatest length field");
  rows();
  return bad;
}
