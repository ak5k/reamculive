#include "wake_signal.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <dispatch/dispatch.h>
#else
#include <errno.h>
#include <semaphore.h>
#endif

#if defined(_WIN32)

bool CreateWakeSignal(WakeSignal* signal)
{
    signal->handle = CreateSemaphoreW(NULL, 0, MAXLONG, NULL);
    return signal->handle != NULL;
}

void DestroyWakeSignal(WakeSignal* signal)
{
    CloseHandle(signal->handle);
}

void PostWakeSignal(WakeSignal* signal)
{
    ReleaseSemaphore(signal->handle, 1, NULL);
}

void WaitWakeSignal(WakeSignal* signal)
{
    WaitForSingleObject(signal->handle, INFINITE);
}

#elif defined(__APPLE__)

bool CreateWakeSignal(WakeSignal* signal)
{
    signal->handle = dispatch_semaphore_create(0);
    return signal->handle != nullptr;
}

void DestroyWakeSignal(WakeSignal* signal)
{
    dispatch_release((dispatch_semaphore_t)signal->handle);
}

void PostWakeSignal(WakeSignal* signal)
{
    dispatch_semaphore_signal((dispatch_semaphore_t)signal->handle);
}

void WaitWakeSignal(WakeSignal* signal)
{
    dispatch_semaphore_wait((dispatch_semaphore_t)signal->handle, DISPATCH_TIME_FOREVER);
}

#else

bool CreateWakeSignal(WakeSignal* signal)
{
    sem_t* semaphore = new sem_t;
    if (sem_init(semaphore, 0, 0) != 0)
    {
        delete semaphore;
        return false;
    }
    signal->handle = semaphore;
    return true;
}

void DestroyWakeSignal(WakeSignal* signal)
{
    sem_destroy((sem_t*)signal->handle);
    delete (sem_t*)signal->handle;
}

void PostWakeSignal(WakeSignal* signal)
{
    sem_post((sem_t*)signal->handle);
}

void WaitWakeSignal(WakeSignal* signal)
{
    while (sem_wait((sem_t*)signal->handle) != 0 && errno == EINTR)
        ;
}

#endif
