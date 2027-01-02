#include "wake_signal.h"

#if defined(_WIN32)
#include <windows.h>
#elif defined(__APPLE__)
#include <mach/mach.h>
#include <stdint.h>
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
    semaphore_t semaphore = 0;
    bool isCreated = semaphore_create(mach_task_self(), &semaphore, SYNC_POLICY_FIFO, 0) == KERN_SUCCESS;
    signal->handle = (void*)(uintptr_t)semaphore;
    return isCreated;
}

void DestroyWakeSignal(WakeSignal* signal)
{
    semaphore_destroy(mach_task_self(), (semaphore_t)(uintptr_t)signal->handle);
}

void PostWakeSignal(WakeSignal* signal)
{
    semaphore_signal((semaphore_t)(uintptr_t)signal->handle);
}

void WaitWakeSignal(WakeSignal* signal)
{
    while (semaphore_wait((semaphore_t)(uintptr_t)signal->handle) == KERN_ABORTED) // by a signal of the system
    {
    }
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
