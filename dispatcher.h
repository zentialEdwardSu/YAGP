#pragma once
#include "yagp.h"
#ifdef __cplusplus
extern "C" {
#endif
typedef struct Dispatcher Dispatcher;
Dispatcher *dispatcher_create(void *wakeup, unsigned limit);
void dispatcher_destroy(Dispatcher *d);
YagpResult dispatcher_submit(Dispatcher *d, YagpTask task, YagpCompletion done);
void dispatcher_close(Dispatcher *d);
int dispatcher_closing(Dispatcher *d);
void dispatcher_drain(Dispatcher *d, Yagp *engine);
#ifdef __cplusplus
}
#endif
