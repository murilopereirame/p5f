/*
 * How the app and the background part of P5F talk: messages over a TCP
 * connection on this console (127.0.0.1 only). A message is its length (4
 * bytes, little endian) and that much JSON; each gets one answer.
 *
 * The first message of a connection is "hello" with the key from KEY_PATH,
 * so that only programs that can read the app's folder get in.
 *
 *   hello    {key}                  -> {build, stamp, starting, error}
 *   state                           -> everything in q_state, and wg / wg_up
 *   push     {remote, size, install}-> {ok}
 *   toggle, cancel, next {id}; shift {id, dir}; clear; pause; status {kind, text}
 *   after    {action, item, title, name} -> {ok}: when the queue is finished
 *   quit                            -> {ok}: 0 during an install
 *   resolve  {host}                 -> {addrs} or {pass} or {error}
 *   connect  {addr, port, timeout}  -> {ok}, and from then on the connection
 *            is the one asked for, through the WireGuard tunnel
 */
#ifndef IPC_H
#define IPC_H

#include "cJSON.h"
#include "config.h"

#ifndef IPC_PORT
#define IPC_PORT 18790
#endif
#define KEY_PATH  APP_DIR "/background.key"
#define LOCK_PATH APP_DIR "/background.lock"

/* Connect to the background part. Returns a socket, or -1. */
int ipc_connect(void);

/* Connect to a port on this console. Reads and writes time out after
 * timeout_ms (0: never). */
int local_connect(int port, int timeout_ms);
void socket_timeout(int fd, int timeout_ms);
int send_bytes(int fd, const void *buf, size_t len);

int ipc_send(int fd, const cJSON *msg);
/* The next message, or NULL when the connection is lost. */
cJSON *ipc_recv(int fd);

/* Send msg (and free it) and return the answer, or NULL. */
cJSON *ipc_call(int fd, cJSON *msg);
/* A new message. */
cJSON *ipc_msg(const char *cmd);

/* Connect and say hello. The answer is in *hello if there is a socket. */
int ipc_open(cJSON **hello);

/* Fields of a message; 0 and "" when it has no such field. */
double ipc_num(const cJSON *msg, const char *name);
const char *ipc_str(const cJSON *msg, const char *name);

/* Changes with the program's source, unlike the version. */
extern const char ipc_build[];

/* Does this hello come from the same build, with the current config? */
int ipc_same(const cJSON *hello);

/* Ask the background part on fd to end, and wait until its port is closed.
 * Returns 0, or -1 when it goes on (an install runs). */
int ipc_quit(int fd);

/* Only one process may work on the queue: take that place, waiting up to
 * wait_ms for it. It is given back when the process ends, however it ends.
 * Returns 0, or -1 when another process has it. */
int queue_owner(int wait_ms);

#endif
