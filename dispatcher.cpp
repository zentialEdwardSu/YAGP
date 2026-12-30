#include "dispatcher.h"
#include <windows.h>
#include <algorithm>
#include <new>
#pragma warning(push, 0)
#include <concurrentqueue/concurrentqueue.h>
#pragma warning(pop)

struct Work {
    YagpTask task;
    YagpCompletion done;
};

struct Dispatcher {
    explicit Dispatcher(HANDLE event, unsigned capacity)
        : queue(capacity, 1, 0), producer(queue), wakeup(event), limit(capacity)
    {
    }
    moodycamel::ConcurrentQueue<Work> queue;
    // A single synchronized producer stream preserves order across host threads.
    moodycamel::ProducerToken producer;
    HANDLE wakeup;
    unsigned limit, pending = 0;
    SRWLOCK gate = SRWLOCK_INIT;
    bool closing = false;
};

Dispatcher *dispatcher_create(void *wakeup, unsigned limit)
{
    try {
        auto *d = new Dispatcher(wakeup, limit ? limit : 1024);
        if (d->producer.valid()) return d;
        delete d;
    } catch (...) {
    }
    return nullptr;
}

void dispatcher_destroy(Dispatcher *d)
{
    delete d;
}

YagpResult dispatcher_submit(Dispatcher *d, YagpTask task, YagpCompletion done)
{
    if (!task.run) return YAGP_INVALID;
    AcquireSRWLockExclusive(&d->gate);
    YagpResult r = YAGP_OK;
    if (d->closing)
        r = YAGP_CLOSED;
    else if (d->pending >= d->limit || !d->queue.try_enqueue(d->producer, Work{task, done}))
        r = YAGP_FULL;
    else if (d->pending++ == 0)
        SetEvent(d->wakeup);
    ReleaseSRWLockExclusive(&d->gate);
    return r;
}

void dispatcher_close(Dispatcher *d)
{
    AcquireSRWLockExclusive(&d->gate);
    if (!d->closing) {
        d->closing = true;
        SetEvent(d->wakeup);
    }
    ReleaseSRWLockExclusive(&d->gate);
}

int dispatcher_closing(Dispatcher *d)
{
    AcquireSRWLockShared(&d->gate);
    const bool closing = d->closing;
    ReleaseSRWLockShared(&d->gate);
    return closing;
}

void dispatcher_drain(Dispatcher *d, Yagp *engine)
{
    // Snapshot the batch before calling out. Reentrant posts run next update.
    AcquireSRWLockShared(&d->gate);
    unsigned count = d->closing ? d->pending : (std::min)(d->pending, 64u);
    ReleaseSRWLockShared(&d->gate);
    while (count--) {
        Work work{};
        AcquireSRWLockExclusive(&d->gate);
        const bool found = d->queue.try_dequeue_from_producer(d->producer, work);
        if (found) --d->pending;
        const bool cancel = d->closing;
        ReleaseSRWLockExclusive(&d->gate);
        if (!found) break;
        YagpResult result = YAGP_CANCELLED;
        if (!cancel) {
            try {
                result = work.task.run(engine, work.task.user);
            } catch (...) {
                result = YAGP_FAILED;
            }
        }
        if (work.done) work.done(work.task.user, result);
        if (work.task.release) work.task.release(work.task.user);
    }
    AcquireSRWLockShared(&d->gate);
    if (d->pending) SetEvent(d->wakeup);
    ReleaseSRWLockShared(&d->gate);
}
