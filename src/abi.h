
/* src/abi.h: the constants of src/layout.clvr for C, appended to `clever header`'s output by
   tools/dist.sh. st is CLEVER_PGWIRE_ST_WORDS words, ev CLEVER_PGWIRE_EV_WORDS, f 8, v 2;
   docs/DESIGN.md says what they hold. For every pair of a pointer and a length, the pointer
   may be null when the length is 0. pgwire_rows takes st and q as read-only memory: they are
   `const`-qualified in the prototype, and a call never changes them. */
#ifndef CLEVER_PGWIRE_ABI_H
#define CLEVER_PGWIRE_ABI_H

#define CLEVER_PGWIRE_ST_WORDS 24

/* results and error codes */
#define CLEVER_PGWIRE_ERR 0xFFFFFFFFFFFFFF00u
#define CLEVER_PGWIRE_IS_ERR(r) ((uint64_t)(r) >= CLEVER_PGWIRE_ERR)
#define CLEVER_PGWIRE_E_ARG 0xFFFFFFFFFFFFFF01u /* a bad argument */
#define CLEVER_PGWIRE_E_SPACE 0xFFFFFFFFFFFFFF02u /* the output buffer is too small */
#define CLEVER_PGWIRE_E_FULL 0xFFFFFFFFFFFFFF03u /* the reply queue is full: read replies first */
#define CLEVER_PGWIRE_E_NUL 0xFFFFFFFFFFFFFF04u /* a zero byte inside a String */
#define CLEVER_PGWIRE_E_LONG 0xFFFFFFFFFFFFFF05u /* over what a field can say or a server reads */
#define CLEVER_PGWIRE_E_SIZE 0xFFFFFFFFFFFFFF10u /* a length field below 4 or over the limit */
#define CLEVER_PGWIRE_E_MALFORMED 0xFFFFFFFFFFFFFF11u /* a body that breaks its message's format */
#define CLEVER_PGWIRE_E_UNEXPECTED 0xFFFFFFFFFFFFFF12u /* a message that does not fit here */
#define CLEVER_PGWIRE_E_UNSUPPORTED 0xFFFFFFFFFFFFFF13u /* COPY not asked for, a function call, an auth code not spoken */
#define CLEVER_PGWIRE_E_REFUSED 0xFFFFFFFFFFFFFF14u /* an ErrorResponse to SSLRequest */
#define CLEVER_PGWIRE_E_AUTH 0xFFFFFFFFFFFFFF15u /* an authentication pgwire_init does not accept */
#define CLEVER_PGWIRE_E_NULL 0xFFFFFFFFFFFFFF18u /* SQL NULL, or a field that is not there */
#define CLEVER_PGWIRE_E_WIDTH 0xFFFFFFFFFFFFFF19u /* a value whose length is not its type's */
#define CLEVER_PGWIRE_E_VALUE 0xFFFFFFFFFFFFFF1Au /* a bool that is neither 0 nor 1 */
#define CLEVER_PGWIRE_E_STATE 0xFFFFFFFFFFFFFF20u /* not a state pgwire_init made, or not yet */
#define CLEVER_PGWIRE_E_ENDED 0xFFFFFFFFFFFFFF21u /* the server ended the session */

/* limits */
#define CLEVER_PGWIRE_INT32_MAX 0x7FFFFFFFu /* the largest length an Int32 can say */
#define CLEVER_PGWIRE_LIMIT_EARLY 30000u /* the default limit up to AuthenticationOk */
#define CLEVER_PGWIRE_LIMIT_READY 0x40000000u /* the default limit after it: 1 GiB */
#define CLEVER_PGWIRE_LIMIT_MIN 1024u /* the smallest limit pgwire_init takes */
#define CLEVER_PGWIRE_PARAMS_MAX 65535u /* parameters of a statement: an Int16 count */
#define CLEVER_PGWIRE_QUEUE_MIN 2u /* entries of the reply queue */
#define CLEVER_PGWIRE_QUEUE_MAX 0x100000000u
#define CLEVER_PGWIRE_STEPS_MAX 12u /* messages with a reply in one request */

/* the greatest length field the server reads (PostgreSQL 17 sources) */
#define CLEVER_PGWIRE_SEND_STARTUP 10004u /* StartupMessage */
#define CLEVER_PGWIRE_SEND_SHORT 10000u /* Describe, Close, Execute, CopyFail */
#define CLEVER_PGWIRE_SEND_LONG 0x3FFFFFFEu /* Query, Parse, Bind, CopyData */
#define CLEVER_PGWIRE_SEND_PASSWORD 65535u /* PasswordMessage, GSSResponse */
#define CLEVER_PGWIRE_SEND_SASL 1024u /* SASLInitialResponse, SASLResponse */

/* the messages a server sends: the first word of an event */
#define CLEVER_PGWIRE_MSG_NONE 0u /* no event: the message is not complete */
#define CLEVER_PGWIRE_MSG_AUTH 82u /* R  Authentication* */
#define CLEVER_PGWIRE_MSG_KEY 75u /* K  BackendKeyData */
#define CLEVER_PGWIRE_MSG_VERSION 118u /* v  NegotiateProtocolVersion */
#define CLEVER_PGWIRE_MSG_PARAMETER 83u /* S  ParameterStatus */
#define CLEVER_PGWIRE_MSG_READY 90u /* Z  ReadyForQuery */
#define CLEVER_PGWIRE_MSG_ERROR 69u /* E  ErrorResponse */
#define CLEVER_PGWIRE_MSG_NOTICE 78u /* N  NoticeResponse */
#define CLEVER_PGWIRE_MSG_NOTIFY 65u /* A  NotificationResponse */
#define CLEVER_PGWIRE_MSG_PARSED 49u /* 1  ParseComplete */
#define CLEVER_PGWIRE_MSG_BOUND 50u /* 2  BindComplete */
#define CLEVER_PGWIRE_MSG_CLOSED 51u /* 3  CloseComplete */
#define CLEVER_PGWIRE_MSG_PARAMS 116u /* t  ParameterDescription */
#define CLEVER_PGWIRE_MSG_FIELDS 84u /* T  RowDescription */
#define CLEVER_PGWIRE_MSG_NO_DATA 110u /* n  NoData */
#define CLEVER_PGWIRE_MSG_ROW 68u /* D  DataRow */
#define CLEVER_PGWIRE_MSG_COMPLETE 67u /* C  CommandComplete */
#define CLEVER_PGWIRE_MSG_EMPTY 73u /* I  EmptyQueryResponse */
#define CLEVER_PGWIRE_MSG_SUSPENDED 115u /* s  PortalSuspended */
#define CLEVER_PGWIRE_MSG_COPY_IN 71u /* G  CopyInResponse */
#define CLEVER_PGWIRE_MSG_COPY_OUT 72u /* H  CopyOutResponse */
#define CLEVER_PGWIRE_MSG_COPY_DATA 100u /* d  CopyData */
#define CLEVER_PGWIRE_MSG_COPY_DONE 99u /* c  CopyDone */
#define CLEVER_PGWIRE_MSG_ROW_PART 0x144u /* reserved, never given: a part of a DataRow */

/* an event: EV_WORDS words */
#define CLEVER_PGWIRE_EV_WORDS 12u
#define CLEVER_PGWIRE_EV_KIND 0u /* MSG_* */
#define CLEVER_PGWIRE_EV_REQ 1u /* the request answered; 0: none */
#define CLEVER_PGWIRE_EV_DONE 2u /* 1: no reply to that request is left */
#define CLEVER_PGWIRE_EV_AT 3u /* the message's body in the buffer: offset, length */
#define CLEVER_PGWIRE_EV_LEN 4u
#define CLEVER_PGWIRE_EV_A 5u /* by kind: docs/DESIGN.md "Events" */
#define CLEVER_PGWIRE_EV_B 6u
#define CLEVER_PGWIRE_EV_C 7u
#define CLEVER_PGWIRE_EV_STEP 8u /* MSG_ERROR: the type byte of the message that failed */
#define CLEVER_PGWIRE_EV_STEP_AT 9u /* MSG_ERROR: its place among the request's, from 0 */
#define CLEVER_PGWIRE_EV_GROUP 10u /* MSG_ERROR: the first request of the failed group */
#define CLEVER_PGWIRE_NULL_LEN 0xFFFFFFFFFFFFFFFFu /* the length of a NULL column's span */
#define CLEVER_PGWIRE_NULL_SPAN 0xFFFFFFFFu /* the length word of a NULL column in pgwire_rows' spans */

/* Authentication* codes (EV_A of MSG_AUTH) */
#define CLEVER_PGWIRE_AUTH_OK 0u
#define CLEVER_PGWIRE_AUTH_CLEARTEXT 3u
#define CLEVER_PGWIRE_AUTH_MD5 5u /* EV_B, EV_C: the 4-byte salt */
#define CLEVER_PGWIRE_AUTH_GSS 7u
#define CLEVER_PGWIRE_AUTH_GSS_CONTINUE 8u
#define CLEVER_PGWIRE_AUTH_SSPI 9u
#define CLEVER_PGWIRE_AUTH_SASL 10u /* EV_B, EV_C: the mechanisms' names */
#define CLEVER_PGWIRE_AUTH_SASL_CONTINUE 11u /* EV_B, EV_C: the server's message */
#define CLEVER_PGWIRE_AUTH_SASL_FINAL 12u /* EV_B, EV_C: the server's message */

/* the authentication a caller accepts: the bits of pgwire_init's `accept` */
#define CLEVER_PGWIRE_ACCEPT_NONE 1u /* AuthenticationOk with nothing asked */
#define CLEVER_PGWIRE_ACCEPT_PASSWORD 2u /* the password in clear */
#define CLEVER_PGWIRE_ACCEPT_MD5 4u
#define CLEVER_PGWIRE_ACCEPT_GSS 8u /* GSSAPI: see your own context complete */
#define CLEVER_PGWIRE_ACCEPT_SSPI 16u /* SSPI: see your own context complete */
#define CLEVER_PGWIRE_ACCEPT_SASL 32u /* a SASL exchange up to AuthenticationSASLFinal */

/* what pgwire_wait answers */
#define CLEVER_PGWIRE_WAIT_NOTHING 0u /* no reply is owed */
#define CLEVER_PGWIRE_WAIT_REPLY 1u /* a reply is on its way: receive */
#define CLEVER_PGWIRE_WAIT_FLUSH 2u /* the server may hold replies back: send Flush or Sync */
#define CLEVER_PGWIRE_WAIT_SYNC 3u /* the server discards all but a Sync: send one */
#define CLEVER_PGWIRE_WAIT_COPY 4u /* the server reads COPY data: send it, or its end */

/* what pgwire_put_describe and pgwire_put_close name */
#define CLEVER_PGWIRE_OF_PORTAL 80u /* P */
#define CLEVER_PGWIRE_OF_STATEMENT 83u /* S */

/* a field description: 8 words, from pgwire_field */
#define CLEVER_PGWIRE_FIELD_NAME 0u /* the name in the buffer: offset, length */
#define CLEVER_PGWIRE_FIELD_NAME_LEN 1u
#define CLEVER_PGWIRE_FIELD_TABLE 2u /* the table's OID, or 0 */
#define CLEVER_PGWIRE_FIELD_COLUMN 3u /* the column's number in it, or 0 (signed) */
#define CLEVER_PGWIRE_FIELD_TYPE 4u /* the type's OID */
#define CLEVER_PGWIRE_FIELD_TYPE_LEN 5u /* pg_type.typlen (signed) */
#define CLEVER_PGWIRE_FIELD_TYPE_MOD 6u /* pg_attribute.atttypmod (signed) */
#define CLEVER_PGWIRE_FIELD_FORMAT 7u /* 0 text, 1 binary */

#endif
