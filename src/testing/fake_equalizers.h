#pragma once

#include "fake_reaper.h"

// The supported EQs as REAPER 7.86 shows them right after they are inserted

FakeEffect MakeReaEq();
FakeEffect MakeProQ4();
FakeEffect MakeReEq2(); // version 2.4

// Adds the parameters that REAPER has for every effect: Bypass, Wet and Delta.
void AddReaperParameters(FakeEffect* effect);

// The number of the parameter with this name, or -1
int FindParameter(const FakeEffect& effect, const std::string& name);

FakeParameter* GetParameter(FakeEffect* effect, const std::string& name);
