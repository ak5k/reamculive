#pragma once

// Counting semaphore. Posting never blocks, so realtime code can wake a worker
// thread. C++17 has no such type.
struct WakeSignal
{
    void* handle;
};

bool CreateWakeSignal(WakeSignal* signal);
void DestroyWakeSignal(WakeSignal* signal);
void PostWakeSignal(WakeSignal* signal);
void WaitWakeSignal(WakeSignal* signal);
