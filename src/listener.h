/* Listening sockets of the backend, with a thread for each connection. */
#ifndef LISTENER_H
#define LISTENER_H

#include <pthread.h>

/* Listen on a port, on this console only or (any) for the whole network.
 * serve gets each connection; it is closed after that. Returns 0, or -1 with
 * errno. */
int listener_start(int port, int any, int max_connections, void (*serve)(int fd));

/* Call this now and then. Rest mode closes listening sockets, and the
 * process does not hear of it: see if they still work, else open them again. */
void listener_check(void);

/* A thread with enough stack for TLS. th NULL: it is on its own. */
int start_thread(void *(*fn)(void *), void *arg, pthread_t *th);

#endif
