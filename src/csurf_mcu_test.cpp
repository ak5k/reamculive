#include "testing/fake_equalizers.h"
//
#include "csurf.h"
#include "parameter_mapping.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <chrono>
#include <math.h>
#include <string.h>
#include <thread>

#include <reaper_plugin_functions.h>

#define PRESS   0x7f
#define RELEASE 0
#define TOUCH   0x70  // the button of a finger on the master fader
#define UNITY   13653 // fader position of 0 dB on the fake's volume curve

// The registered script functions
struct ScriptApi
{
    int (*getButtonValue)(int, int);
    int (*getDevice)(int, int);
    int (*getDisplay)(int, char*, int);
    int (*getEffectName)(int, char*, int);
    double (*getEncoderValue)(int, int, int);
    int (*getFxMapping)(const char*, int, int);
    int (*getFaderName)(int, int, char*, int);
    int (*getFaderText)(int, int, char*, int);
    double (*getFaderValue)(int, int, int);
    int (*getMidiMessage)(int, int, int*, int*, int*, int*, char*, int);
    int (*getMode)(int, bool*, int*);
    int (*map)(int, int, int, bool);
    int (*reset)(int);
    int (*sendMidiMessage)(int, int, int, int, const char*, int);
    int (*setButtonPassthrough)(int, int, bool);
    int (*setButtonPressOnly)(int, int, bool);
    int (*setButtonValue)(int, int, int);
    void (*setDefault)(int, bool);
    void (*setDisplay)(int, int, const char*, int);
    int (*setEncoderValue)(int, int, double, int);
    bool (*setFxMapping)(const char*, int, int, int);
    int (*setFaderValue)(int, int, double, int);
    int (*setMeterValue)(int, int, double, int);
    void (*setOption)(int, int);
};

template <typename Function>
static void Import(Function** function, const char* name)
{
    *function = (Function*)fakeReaper.registered[name];
    ASSERT_NE(nullptr, *function) << name;
}

static ScriptApi ImportApi()
{
    ScriptApi api = {};
    Import(&api.getButtonValue, "API_MCULive_GetButtonValue");
    Import(&api.getDevice, "API_MCULive_GetDevice");
    Import(&api.getDisplay, "API_MCULive_GetDisplay");
    Import(&api.getEffectName, "API_MCULive_GetEffectName");
    Import(&api.getEncoderValue, "API_MCULive_GetEncoderValue");
    Import(&api.getFxMapping, "API_MCULive_GetFXMapping");
    Import(&api.getFaderName, "API_MCULive_GetFaderName");
    Import(&api.getFaderText, "API_MCULive_GetFaderText");
    Import(&api.getFaderValue, "API_MCULive_GetFaderValue");
    Import(&api.getMidiMessage, "API_MCULive_GetMIDIMessage");
    Import(&api.getMode, "API_MCULive_GetMode");
    Import(&api.map, "API_MCULive_Map");
    Import(&api.reset, "API_MCULive_Reset");
    Import(&api.sendMidiMessage, "API_MCULive_SendMIDIMessage");
    Import(&api.setButtonPassthrough, "API_MCULive_SetButtonPassthrough");
    Import(&api.setButtonPressOnly, "API_MCULive_SetButtonPressOnly");
    Import(&api.setButtonValue, "API_MCULive_SetButtonValue");
    Import(&api.setDefault, "API_MCULive_SetDefault");
    Import(&api.setDisplay, "API_MCULive_SetDisplay");
    Import(&api.setEncoderValue, "API_MCULive_SetEncoderValue");
    Import(&api.setFxMapping, "API_MCULive_SetFXMapping");
    Import(&api.setFaderValue, "API_MCULive_SetFaderValue");
    Import(&api.setMeterValue, "API_MCULive_SetMeterValue");
    Import(&api.setOption, "API_MCULive_SetOption");
    return api;
}

struct InputMessage
{
    int result;
    int status;
    int data1;
    int data2;
    int frameOffset;
    char bytes[2048];
};

// Units have the same number as their MIDI devices.
class Surface : public ::testing::Test
{
protected:
    ScriptApi api = {};
    std::vector<IReaperControlSurface*> units;

    void AddUnit(const reaper_csurf_reg_t* type, const std::string& config)
    {
        int errors = 0;
        units.push_back(type->create(type->type_string, config.c_str(), &errors));
        EXPECT_EQ(0, errors);
        fakeReaper.surfaces = units;
    }

    // The first unit has a master fader, and the others are extenders.
    void Start(const std::vector<std::string>& configs, int trackCount = 64)
    {
        ResetFakeReaper(trackCount);
        api = ImportApi();
        for (const std::string& config : configs)
        {
            AddUnit(units.empty() ? &ReaMCULive::csurf_mcu_reg : &ReaMCULive::csurf_mcuex_reg, config);
        }
        ShowTracks();
    }

    void ShowTracks()
    {
        TrackList_UpdateAllExternalSurfaces();
        RunUnits();
        for (int i = 0; i < (int)units.size(); i++)
        {
            TakeOutput(i);
        }
    }

    void StartOneUnit(int trackCount = 64)
    {
        Start({"0 9 0 0 0"}, trackCount);
    }

    void StartTwoUnits(int trackCount = 64)
    {
        Start({"0 9 0 0 0", "8 9 1 1 0"}, trackCount);
    }

    void StartWithoutOutput(int trackCount = 64)
    {
        ResetFakeReaper(trackCount);
        api = ImportApi();
        units.push_back(ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 -1 0", nullptr));
        fakeReaper.surfaces = units;
        TrackList_UpdateAllExternalSurfaces();
        RunUnits();
    }

    void TearDown() override
    {
        fakeReaper.surfaces.clear();
        for (IReaperControlSurface* unit : units)
        {
            delete unit;
        }
        units.clear();
    }

    void RunUnits()
    {
        for (IReaperControlSurface* unit : units)
        {
            RunRealtime(unit);
        }
    }

    void Receive(int unit, const Bytes& bytes)
    {
        fakeReaper.pendingInput[unit].push_back(bytes);
        fakeReaper.now += 1.; // too slow for a double click
        RunUnits();
    }

    void Button(int unit, int button, int velocity = PRESS)
    {
        Receive(unit, {0x90, (unsigned char)button, (unsigned char)velocity});
    }

    void DoubleClick(int unit, int button)
    {
        Button(unit, button);
        fakeReaper.now -= 0.9;
        Button(unit, button);
    }

    void Fader(int unit, int fader, int value)
    {
        Receive(unit, {(unsigned char)(0xe0 + fader), (unsigned char)(value & 0x7f), (unsigned char)(value >> 7)});
    }

    // Returns everything sent since the last call. A marker behind it tells when
    // the unit's thread has caught up.
    std::vector<Bytes> TakeOutput(int unit) const
    {
        const Bytes marker = {0x90, 0x7f, 0x55};
        while (api.setButtonValue(unit, 0x7f, 0x55) == -1) // the queue is full
        {
            std::this_thread::yield();
        }
        FakeWire* wire = fakeReaper.wires[unit].get();
        std::unique_lock<std::mutex> lock(wire->mutex);
        bool isDone = wire->changed.wait_for(
            lock,
            std::chrono::seconds(20),
            [wire, &marker] { return !wire->messages.empty() && wire->messages.back() == marker; }
        );
        EXPECT_TRUE(isDone) << "the output thread did not send the marker";
        std::vector<Bytes> messages = wire->messages;
        wire->messages.clear();
        if (isDone)
        {
            messages.pop_back();
        }
        return messages;
    }

    InputMessage GetMessage(int device, int index) const
    {
        InputMessage message = {};
        message.result = api.getMidiMessage(
            device,
            index,
            &message.status,
            &message.data1,
            &message.data2,
            &message.frameOffset,
            message.bytes,
            sizeof(message.bytes)
        );
        return message;
    }

    std::string GetDisplay(int device) const
    {
        char text[1024] = "";
        EXPECT_EQ(112, api.getDisplay(device, text, sizeof(text)));
        EXPECT_EQ(112u, strlen(text));
        return text;
    }

    std::string GetFaderText(int device, int fader) const
    {
        char text[1024] = "";
        int length = api.getFaderText(device, fader, text, sizeof(text));
        EXPECT_EQ((int)strlen(text), length);
        return text;
    }

    std::string GetFaderName(int device, int fader) const
    {
        char text[1024] = "";
        int length = api.getFaderName(device, fader, text, sizeof(text));
        EXPECT_EQ((int)strlen(text), length);
        return text;
    }

    std::string GetEffectName(int device) const
    {
        char text[1024] = "";
        int length = api.getEffectName(device, text, sizeof(text));
        EXPECT_EQ((int)strlen(text), length);
        return text;
    }

    int GetMode(int device) const
    {
        bool isFlip = false;
        int band = 0;
        return api.getMode(device, &isFlip, &band);
    }

    int GetEqBand(int device) const
    {
        bool isFlip = false;
        int band = 0;
        api.getMode(device, &isFlip, &band);
        return band;
    }

    bool IsFlipped(int device) const
    {
        bool isFlip = false;
        int band = 0;
        api.getMode(device, &isFlip, &band);
        return isFlip;
    }

    // The seven characters of a strip, on the first or second row
    std::string GetStripText(int device, int row, int strip)
    {
        return GetDisplay(device).substr((row * 56) + (strip * 7), 7);
    }

    int CountMessages(int device)
    {
        return GetMessage(device, -1).result;
    }
};

// The last value sent for a status and first data byte, or -1
static int LastValue(const std::vector<Bytes>& messages, int status, int data1)
{
    int value = -1;
    for (const Bytes& message : messages)
    {
        if (message.size() == 3 && message[0] == status && message[1] == data1)
        {
            value = message[2];
        }
    }
    return value;
}

static int LastFader(const std::vector<Bytes>& messages, int fader)
{
    int value = -1;
    for (const Bytes& message : messages)
    {
        if (message[0] == 0xe0 + fader)
        {
            value = message[1] | message[2] << 7;
        }
    }
    return value;
}

static std::string LastText(const std::vector<Bytes>& messages, int position)
{
    std::string text;
    for (const Bytes& message : messages)
    {
        if (message.size() > 8 && message[5] == 0x12 && message[6] == position)
        {
            text = std::string(message.begin() + 7, message.end() - 1);
        }
    }
    return text;
}

static FakeTrack* Track(int index)
{
    return fakeReaper.tracks[index].get();
}

static void AddSend(int from, int to, double volume)
{
    Track(from)->sends.push_back({GetFakeTrack(to), volume, 0.25, false});
}

static FakeParameter* Parameter(int track, int effect, int parameter)
{
    return &Track(track)->effects[effect].parameters[parameter];
}

// The normalized value
static double Value(int track, int effect, int parameter)
{
    return GetNormalized(*Parameter(track, effect, parameter));
}

// The parameters are named P1, P2 and so on, and are in the middle.
static FakeEffect MakeEffect(int parameterCount)
{
    static int id = 0;
    FakeEffect effect;
    effect.guid.Data1 = ++id;
    for (int i = 0; i < parameterCount; i++)
    {
        FakeParameter parameter;
        parameter.name = "P" + std::to_string(i + 1);
        parameter.value = 0.5;
        effect.parameters.push_back(parameter);
    }
    return effect;
}

// A parameter that reports its step, at 0
static FakeParameter MakeStepped(const char* name, double minimum, double maximum, double middle, double step)
{
    FakeParameter parameter;
    parameter.name = name;
    parameter.minimum = minimum;
    parameter.maximum = maximum;
    parameter.middle = middle;
    parameter.step = step;
    parameter.isToggle = step == maximum - minimum;
    return parameter;
}

// Is 0 or 1 and does not report it, as REAPER's own Bypass and Delta
static FakeParameter MakeSwitch(const char* name)
{
    FakeParameter parameter;
    parameter.name = name;
    parameter.grid = 1.;
    return parameter;
}

// Script API

TEST_F(Surface, ScriptsReceiveMidiWithDefaultsDisabled)
{
    StartOneUnit();
    api.setDefault(0, false);
    Button(0, 0x5e);
    Fader(0, 2, 1000);
    Receive(0, {0xb0, 0x11, 0x43});

    EXPECT_EQ(3, CountMessages(0));
    EXPECT_EQ(PRESS, api.getButtonValue(0, 0x5e));
    EXPECT_EQ(1000, api.getFaderValue(0, 2, 0));
    EXPECT_EQ(-3, api.getEncoderValue(0, 1, 0));

    InputMessage message = GetMessage(0, 0);
    EXPECT_EQ(2, message.result);
    EXPECT_EQ(0x90, message.status);
    EXPECT_EQ(0x5e, message.data1);
    EXPECT_EQ(PRESS, message.data2);
    EXPECT_EQ(7, message.frameOffset);
}

TEST_F(Surface, DisabledDefaultsLeaveReaperAndTheUnitAlone)
{
    StartOneUnit(4); // strips 4 to 7 are empty
    api.setDefault(0, false);
    Fader(0, 0, 0);
    Receive(0, {0xb0, 0x10, 0x05});
    Receive(0, {0xb0, 0x3c, 0x01});
    Button(0, 0x10);
    EXPECT_EQ(1., Track(0)->volume);
    EXPECT_EQ(0., Track(0)->pan);
    EXPECT_EQ(0, fakeReaper.jogSteps);
    EXPECT_FALSE(Track(0)->isMuted);

    TakeOutput(0);
    units[0]->SetTrackListChange();
    EXPECT_EQ(std::vector<Bytes>(), TakeOutput(0));
}

TEST_F(Surface, LongMessagesReachScriptsWhole)
{
    StartOneUnit();
    Bytes sysex = {0xf0, 0x7e, 0x00, 0x06, 0x02, 0x11, 0x22, 0x33, 0x44, 0xf7};
    Receive(0, sysex);
    InputMessage message = GetMessage(0, 0);
    EXPECT_EQ(0, message.result);
    EXPECT_EQ(0xf0, message.status);
    EXPECT_EQ(0, memcmp(sysex.data(), message.bytes, sysex.size()));
}

TEST_F(Surface, MessageIndexOutsideTheQueueIsRejected)
{
    StartOneUnit();
    Button(0, 0x5e);
    EXPECT_EQ(-1, GetMessage(0, 1).result);
    EXPECT_EQ(-1, GetMessage(0, -2).result);
    EXPECT_EQ(1, CountMessages(0));
}

TEST_F(Surface, SendsShortMessagesUnchanged)
{
    StartOneUnit();
    EXPECT_EQ(3, api.sendMidiMessage(0, 0x90, 0x5e, 0x7f, nullptr, 0));
    EXPECT_EQ(3, api.sendMidiMessage(0, 0xb0, 0x30, 0x05, "", 1));
    EXPECT_EQ(
        (std::vector<Bytes>{
            {0x90, 0x5e, 0x7f},
            {0xb0, 0x30, 0x05}
    }),
        TakeOutput(0)
    );
}

TEST_F(Surface, SendsSysexWithoutTheStringTerminator)
{
    StartOneUnit();
    const char sysex[] = "\xf0\x00\x00\x66\x14\x08\x00\xf7";
    EXPECT_EQ(8, api.sendMidiMessage(0, 0, 0, 0, sysex, sizeof(sysex)));
    EXPECT_EQ(
        (std::vector<Bytes>{
            {0xf0, 0x00, 0x00, 0x66, 0x14, 0x08, 0x00, 0xf7}
    }),
        TakeOutput(0)
    );
}

TEST_F(Surface, InvalidMessagesAreNotSent)
{
    StartOneUnit();
    EXPECT_EQ(-1, api.sendMidiMessage(0, 0, 0, 0, nullptr, 0));
    EXPECT_EQ(-1, api.sendMidiMessage(0, 0x90, 0x80, 0, nullptr, 0));
    EXPECT_EQ(-1, api.sendMidiMessage(0, 0, 0, 0, "\xf0\x01", 3));
    EXPECT_EQ(std::vector<Bytes>(), TakeOutput(0));
}

TEST_F(Surface, UnknownDevicesAreRejected)
{
    StartOneUnit();
    const int devices[] = {-1, 1, 1000};
    for (int device : devices)
    {
        EXPECT_EQ(-1, api.sendMidiMessage(device, 0x90, 1, 1, nullptr, 0));
        EXPECT_EQ(-1, GetMessage(device, 0).result);
        EXPECT_EQ(-1, api.getButtonValue(device, 0));
        EXPECT_EQ(-1, api.setButtonValue(device, 0, 0));
        EXPECT_EQ(-1, api.getFaderValue(device, 0, 0));
        EXPECT_EQ(-1, api.setFaderValue(device, 0, 0, 0));
        EXPECT_EQ(-1, api.getEncoderValue(device, 0, 0));
        EXPECT_EQ(-1, api.setEncoderValue(device, 0, 0, 0));
        EXPECT_EQ(-1, api.setMeterValue(device, 0, 0, 0));
        EXPECT_EQ(-1, api.map(device, 0, 0, false));
        EXPECT_EQ(-1, api.setButtonPassthrough(device, 0, false));
        EXPECT_EQ(-1, api.setButtonPressOnly(device, 0, false));
        api.setDefault(device, false);
        api.setDisplay(device, 0, "x", 1);
        bool isFlip = true;
        int band = 1;
        EXPECT_EQ(-1, api.getMode(device, &isFlip, &band));
        EXPECT_FALSE(isFlip);
        EXPECT_EQ(0, band);
        char text[1024] = "old";
        EXPECT_EQ(-1, api.getDisplay(device, text, sizeof(text)));
        EXPECT_STREQ("", text);
        strcpy(text, "old");
        EXPECT_EQ(-1, api.getFaderText(device, 0, text, sizeof(text)));
        EXPECT_STREQ("", text);
    }
    EXPECT_EQ(-1, api.reset(1));
    EXPECT_EQ(-1, api.getDevice(1, 0));
}

TEST_F(Surface, IndexesOutsideTheUnitAreRejected)
{
    StartOneUnit();
    const int indexes[] = {-1, 16, 40, 255, 100000};
    for (int index : indexes)
    {
        EXPECT_EQ(-1, api.setMeterValue(0, index, 0.5, 1));
        EXPECT_EQ(-1, api.setFaderValue(0, index, 0.5, 0));
        EXPECT_EQ(-1, api.getFaderValue(0, index, 0));
        char text[1024] = "";
        EXPECT_EQ(-1, api.getFaderText(0, index, text, sizeof(text)));
        EXPECT_EQ(-1, api.setEncoderValue(0, index, 0.5, 0));
        EXPECT_EQ(-1, api.getEncoderValue(0, index, 0));
    }
    EXPECT_EQ(-1, api.setMeterValue(0, 8, 0.5, 1));
    EXPECT_EQ(-1, api.setButtonValue(0, 0x80, 0));
    EXPECT_EQ(-1, api.setButtonValue(0, 0, 0x80));
    EXPECT_EQ(-1, api.map(0, 0, 0x80, true));
    EXPECT_EQ(-1, api.setFaderValue(0, 0, NAN, 0));
}

TEST_F(Surface, DeviceNumbersForInputAndOutput)
{
    ResetFakeReaper(0);
    api = ImportApi();
    units.push_back(ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 3 5 0", nullptr));
    EXPECT_EQ(1, api.getDevice(-1, 0));
    EXPECT_EQ(3, api.getDevice(0, 0));
    EXPECT_EQ(5, api.getDevice(0, 1));
    EXPECT_EQ(-1, api.getDevice(0, 2));
}

TEST_F(Surface, LinearFaderValuesCoverTheRange)
{
    StartOneUnit();
    EXPECT_EQ(0, api.setFaderValue(0, 0, 0., 0));
    EXPECT_EQ(8192, api.setFaderValue(0, 0, 0.5, 0));
    EXPECT_EQ(8192, LastFader(TakeOutput(0), 0));
    EXPECT_EQ(16383, api.setFaderValue(0, 0, 1., 0));
}

TEST_F(Surface, DisplayMessagesKeepTheSizeLimit)
{
    StartOneUnit();
    api.setDisplay(0, 50, std::string(62, 'x').c_str(), 62);
    api.reset(0);
    int textSize = 0;
    for (const Bytes& message : TakeOutput(0))
    {
        if (message[0] != 0xf0 || message[5] != 0x12)
        {
            continue;
        }
        int size = (int)message.size() - 8;
        EXPECT_LE(size, 100) << "Logic Control MIDI implementation, LCD message";
        textSize += size;
    }
    EXPECT_EQ(62 + 112, textSize);
}

TEST_F(Surface, LinearMeterValuesStayBelowTheClipCodes)
{
    StartOneUnit();
    EXPECT_EQ(12, api.setMeterValue(0, 2, 1., 0));
    EXPECT_EQ(0x2c, TakeOutput(0).back()[1]);
    EXPECT_EQ(0, api.setMeterValue(0, 2, 0., 0));
}

TEST_F(Surface, VolumeMetersFallOverTime)
{
    StartOneUnit();
    api.setDefault(0, false);
    EXPECT_EQ(12, api.setMeterValue(0, 0, 1., 1));
    fakeReaper.now += 0.6; // of the 1.4 s that a full fall takes
    EXPECT_EQ(6, api.setMeterValue(0, 0, 0., 1));
    fakeReaper.now += 10.;
    EXPECT_EQ(0, api.setMeterValue(0, 0, 0., 1));
    EXPECT_EQ(12, api.setMeterValue(0, 0, 1., 1));
}

TEST_F(Surface, MetersGoOnAfterABrokenPeak)
{
    StartOneUnit();
    for (double peak : {HUGE_VAL, (double)NAN})
    {
        Track(0)->peak = peak; // from a plug-in with an error
        fakeReaper.now += 1.;
        RunUnits();
        fakeReaper.now += 10.;
        TakeOutput(0);
        Track(0)->peak = 0.5;
        RunUnits();
        int level = -1;
        for (const Bytes& message : TakeOutput(0))
        {
            if (message[0] == 0xd0 && message[1] >> 4 == 0)
            {
                level = message[1] & 0x0f;
            }
        }
        EXPECT_EQ(10, level) << peak;
    }
}

TEST_F(Surface, DisplayTextStaysOnTheDisplay)
{
    StartOneUnit();
    api.setDisplay(0, 100, "0123456789ABCDEF", 100000);
    EXPECT_EQ("0123456789AB", LastText(TakeOutput(0), 100));
    api.setDisplay(0, 0, "Hi", 5);
    EXPECT_EQ("Hi   ", LastText(TakeOutput(0), 0));

    api.setDisplay(0, 112, "x", 1);
    api.setDisplay(0, -1, "x", 1);
    api.setDisplay(0, 0, nullptr, 1);
    EXPECT_EQ(std::vector<Bytes>(), TakeOutput(0));
}

// A script can write the display on every cycle.
TEST_F(Surface, UnchangedDisplayTextIsNotSentAgain)
{
    StartOneUnit();
    api.setDisplay(0, 0, "Hello", 7);
    EXPECT_EQ("Hello  ", LastText(TakeOutput(0), 0));
    api.setDisplay(0, 0, "Hello", 7);
    EXPECT_EQ(std::vector<Bytes>(), TakeOutput(0));
    api.setDisplay(0, 0, "Hello", 3);
    EXPECT_EQ(std::vector<Bytes>(), TakeOutput(0)) << "a part of what is there";
    api.setDisplay(0, 0, "Help", 7);
    EXPECT_EQ("Help   ", LastText(TakeOutput(0), 0));
}

TEST_F(Surface, DisplayTextIsSentAgainWhenTheUnitMayShowSomethingElse)
{
    StartOneUnit();
    api.setDisplay(0, 0, "Hello", 7);
    TakeOutput(0);
    Receive(0, {0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x58, 0xf7}); // the unit was turned on
    RunUnits();
    TakeOutput(0);
    api.setDisplay(0, 0, "Hello", 7);
    EXPECT_EQ("Hello  ", LastText(TakeOutput(0), 0));

    const char message[] = "\xf0\x01\xf7"; // the script can write the display with any SysEx message
    api.sendMidiMessage(0, 0, 0, 0, message, sizeof(message));
    TakeOutput(0);
    api.setDisplay(0, 0, "Hello", 7);
    EXPECT_EQ("Hello  ", LastText(TakeOutput(0), 0));
}

TEST_F(Surface, DisplayTextIsSentAgainAfterItWasDropped)
{
    StartOneUnit();
    api.setDefault(0, false);
    TakeOutput(0);
    SetFakeWireStuck(0, true);
    for (int i = 0; i < 1000; i++)
    {
        api.setDisplay(0, 0, i % 2 ? "Hello" : "Bye", 7);
    }
    SetFakeWireStuck(0, false);
    TakeOutput(0);
    api.setDisplay(0, 0, "Hello", 7);
    EXPECT_EQ("Hello  ", LastText(TakeOutput(0), 0));
}

TEST_F(Surface, WorksWithoutAnOutputDevice)
{
    StartWithoutOutput(8);
    api.setDisplay(0, 0, "x", 7);
    api.reset(0);
    EXPECT_EQ(0, api.sendMidiMessage(0, 0x90, 1, 1, nullptr, 0));
    Fader(0, 0, 0);
    Button(0, 0x32);
    api.setDefault(0, false);
    Fader(0, 0, 100);
    EXPECT_EQ(100, api.getFaderValue(0, 0, 0));
}

TEST_F(Surface, FaderTouchTimeIsATime)
{
    StartOneUnit();
    EXPECT_EQ(0., api.getFaderValue(0, 0, 1));
    EXPECT_EQ(0., api.getFaderValue(0, 0, 2));
    Button(0, 0x68);
    EXPECT_EQ(fakeReaper.now, api.getFaderValue(0, 0, 1));
}

// Buttons

TEST_F(Surface, MappedButtonsRunTheirCommand)
{
    StartOneUnit();
    // The example in the function's help, a button with a default function, one
    // without any, and a held control
    const int buttons[] = {0x5b, 0x2f, 0x2a, 0x46, 0x60};
    for (int button : buttons)
    {
        fakeReaper.commands.clear();
        EXPECT_EQ(button, api.map(0, button, 40340, false));
        Button(0, button, PRESS);
        Button(0, button, RELEASE);
        EXPECT_EQ(std::vector<int>{40340}, fakeReaper.commands) << button;
    }
}

// REAPER deletes the surfaces while it quits, resets its control surface devices or
// has new settings, also when a button of the surface has asked for it.
static void DeleteSurfaces()
{
    for (IReaperControlSurface* surface : fakeReaper.surfaces)
    {
        delete surface;
    }
    fakeReaper.surfaces.clear();
}

TEST_F(Surface, ButtonsCanDeleteTheirSurface)
{
    for (int isMapped = 0; isMapped < 2; isMapped++)
    {
        SCOPED_TRACE(isMapped);
        StartOneUnit();
        if (isMapped)
        {
            api.map(0, 0x36, 42348, false);
        }
        fakeReaper.onCommand = DeleteSurfaces;
        fakeReaper.pendingInput[0] = {
            {0x90, 0x36, PRESS},
            {0x90, 0x10, PRESS},
            {0x90, 0x37, PRESS},
        };
        fakeReaper.now += 1.;
        units[0]->Run();
        units.clear();
        EXPECT_EQ(1u, fakeReaper.commands.size() + fakeReaper.actionEvents.size()) << "none after the deletion";
        EXPECT_TRUE(Track(0)->isMuted);
        EXPECT_EQ(0, api.getDevice(-1, 0));
    }
}

TEST_F(Surface, ActionsOfOneUpdateRunInOrder)
{
    StartOneUnit();
    api.map(0, 0x37, 40340, false);
    // F1 with shift, F2, and F3 without shift
    fakeReaper.pendingInput[0] = {
        {0x90, 0x46, PRESS},
        {0x90, 0x36, PRESS},
        {0x90, 0x37, PRESS},
        {0x90, 0x46,     0},
        {0x90, 0x38, PRESS},
    };
    RunUnits();
    RunUnits();
    EXPECT_EQ(std::vector<int>{40340}, fakeReaper.commands);
    const std::vector<Bytes> expected = {
        {0xbe, 0x46, 0},
        {0xbe, 0x36, 0},
        {0xbf, 0x38, 0},
    };
    EXPECT_EQ(expected, fakeReaper.actionEvents);
}

TEST_F(Surface, PressAndReleaseButtonsActOnBoth)
{
    StartOneUnit();
    api.setButtonPressOnly(0, 0x10, false);
    Button(0, 0x10, PRESS);
    EXPECT_TRUE(Track(0)->isMuted);
    Button(0, 0x10, RELEASE);
    EXPECT_FALSE(Track(0)->isMuted);
}

TEST_F(Surface, RemappedButtonsActAsTheOther)
{
    StartOneUnit();
    api.map(0, 0x5b, 0x10, true);
    Button(0, 0x5b);
    EXPECT_TRUE(Track(0)->isMuted);
}

TEST_F(Surface, HeldModifiersChangeThePassedMessage)
{
    StartOneUnit();
    Button(0, 0x46, PRESS);
    fakeReaper.actionEvents.clear();
    Button(0, 0x56);
    Button(0, 0x46, RELEASE);
    Button(0, 0x56);
    EXPECT_EQ(
        (std::vector<Bytes>{
            {0xbe, 0x56, 0},
            {0xbf, 0x56, 0}
    }),
        fakeReaper.actionEvents
    );
}

TEST_F(Surface, ArrowsRepeatUntilReleased)
{
    StartOneUnit();
    api.setButtonPassthrough(0, 0x60, false);
    Button(0, 0x60, PRESS);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(2, fakeReaper.arrowCount);
    Button(0, 0x60, RELEASE);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(2, fakeReaper.arrowCount);
}

TEST_F(Surface, SelectIsExclusiveAndDoubleClickClearsIt)
{
    StartOneUnit();
    Button(0, 0x18);
    EXPECT_TRUE(Track(0)->isSelected);
    Button(0, 0x19);
    EXPECT_FALSE(Track(0)->isSelected);
    EXPECT_TRUE(Track(1)->isSelected);
    DoubleClick(0, 0x1a);
    EXPECT_EQ(nullptr, GetSelectedTrack(nullptr, 0));
}

TEST_F(Surface, EmptyStripsDoNothing)
{
    StartOneUnit(1);
    Track(0)->isSelected = true;
    Track(0)->isSoloed = true;
    DoubleClick(0, 0x0f);
    DoubleClick(0, 0x1f);
    Button(0, 0x17);
    Fader(0, 7, 0);
    EXPECT_TRUE(Track(0)->isSelected);
    EXPECT_TRUE(Track(0)->isSoloed);
}

TEST_F(Surface, OnlyTheUnitsOwnSysexResetsIt)
{
    StartOneUnit();
    Receive(0, {0xf0, 0x7e, 0x00, 0x06, 0x02, 0x11, 0x22, 0x33, 0x44, 0xf7});
    Receive(0, {0xf0, 0x00, 0x00, 0x66, 0x14, 0x1b, 0x58, 0x59, 0x5a, 0xf7});
    EXPECT_EQ("", LastText(TakeOutput(0), 0));
    Receive(
        0,
        {0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x58, 0x59, 0x5a, 0x57, 0x18, 0x61, 0x05, 0x57, 0x18, 0x61, 0x05, 0xf7}
    );
    EXPECT_EQ("Track  ", LastText(TakeOutput(0), 0));
}

// Faders

TEST_F(Surface, FadersSetTheVolumeAndFollowIt)
{
    StartOneUnit();
    Fader(0, 1, 0);
    EXPECT_NEAR(0.001, Track(1)->volume, 1e-6);
    Fader(0, 8, 0);
    EXPECT_NEAR(0.001, fakeReaper.master.volume, 1e-6);
    TakeOutput(0);
    units[0]->SetSurfaceVolume(GetFakeTrack(1), pow(10., 12. / 20.));
    RunUnits();
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 1));
}

TEST_F(Surface, TouchModeIgnoresAndRestoresUntouchedFaders)
{
    Start({"0 9 0 0 1"});
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->volume);
    TakeOutput(0);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_NE(-1, LastFader(TakeOutput(0), 0));

    Button(0, 0x68, PRESS);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6);
    Button(0, 0x68, RELEASE);
    Fader(0, 0, 16383);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6);
}

TEST_F(Surface, TouchFollowsTheSensorAndTheFlipState)
{
    StartOneUnit();
    MediaTrack* track = GetFakeTrack(0);
    Button(0, 0x68, PRESS);
    fakeReaper.now += 60.;
    EXPECT_TRUE(units[0]->GetTouchState(track, 0));
    EXPECT_FALSE(units[0]->GetTouchState(track, 1));

    Button(0, 0x32); // flip: the fader controls pan
    EXPECT_FALSE(units[0]->GetTouchState(track, 0));
    EXPECT_TRUE(units[0]->GetTouchState(track, 1));

    Button(0, 0x68, RELEASE);
    EXPECT_FALSE(units[0]->GetTouchState(track, 1));
}

TEST_F(Surface, FadersWithoutASensorCountAsTouchedAfterAMove)
{
    StartOneUnit();
    Fader(0, 0, 100);
    EXPECT_TRUE(units[0]->GetTouchState(GetFakeTrack(0), 0));
    fakeReaper.now += 4.;
    EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(0), 0));
}

TEST_F(Surface, AMoveTouchesOnlyWhatItHasChanged)
{
    // REAPER writes automation for what is touched, for three seconds after a move.
    StartOneUnit();
    IReaperControlSurface* unit = units[0];
    fakeReaper.pendingInput[0] = {
        {0xe0, 0x00, 0x20},
        {0xb0, 0x10, 0x01},
    }; // volume and pan of track 1
    RunUnits();
    EXPECT_TRUE(unit->GetTouchState(GetFakeTrack(0), 0));
    EXPECT_TRUE(unit->GetTouchState(GetFakeTrack(0), 1));

    Button(0, 0x2f); // bank right
    EXPECT_FALSE(unit->GetTouchState(GetFakeTrack(8), 0));
    EXPECT_FALSE(unit->GetTouchState(GetFakeTrack(8), 1));
    Button(0, 0x32); // flip
    Button(0, 0x2e);
    fakeReaper.now -= 2.; // still within the three seconds
    EXPECT_FALSE(unit->GetTouchState(GetFakeTrack(0), 0)) << "is on the V-Pot now, which moved the pan";
    EXPECT_FALSE(unit->GetTouchState(GetFakeTrack(0), 1)) << "is on the fader now, which moved the volume";
}

TEST_F(Surface, AHeldFaderTouchesTheTrackOfTheNewBank)
{
    StartOneUnit();
    Button(0, 0x68, PRESS);
    Button(0, 0x2f);
    EXPECT_TRUE(units[0]->GetTouchState(GetFakeTrack(8), 0)) << "the finger is still on it";
    EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(0), 0));
}

TEST_F(Surface, MovingASendDoesNotTouchItsTrack)
{
    StartOneUnit();
    AddSend(0, 20, 0.5);
    Track(20)->isSelected = true;
    Button(0, 0x29);
    Button(0, 0x68, PRESS);
    fakeReaper.pendingInput[0] = {
        {0xe0, 0x00, 0x20},
        {0xb0, 0x10, 0x01},
        {0xe1, 0x00, 0x20},
    };
    RunUnits();
    for (int isPan = 0; isPan < 2; isPan++)
    {
        EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(0), isPan));
        EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(1), isPan)) << "has no send";
    }

    Button(0, 0x70, PRESS);
    EXPECT_TRUE(units[0]->GetTouchState(GetMasterTrack(nullptr), 0)) << "is not a send";
}

TEST_F(Surface, AUnitOfAScriptTouchesNothing)
{
    StartOneUnit();
    api.setDefault(0, false);
    Button(0, 0x68, PRESS);
    Button(0, 0x70, PRESS);
    fakeReaper.pendingInput[0] = {
        {0xe0, 0x00, 0x20},
        {0xb0, 0x10, 0x01},
    };
    RunUnits();
    EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(0), 0));
    EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(0), 1));
    EXPECT_FALSE(units[0]->GetTouchState(GetMasterTrack(nullptr), 0));
}

TEST_F(Surface, FlipSwapsFadersAndEncoders)
{
    StartOneUnit();
    Button(0, 0x32);
    EXPECT_EQ(1, LastValue(TakeOutput(0), 0x90, 0x32));
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->pan);
    EXPECT_EQ(1., Track(0)->volume);
    Button(0, 0x32);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6);
}

TEST_F(Surface, MasterFaderControlsTheOutputTrack)
{
    StartOneUnit(20);
    Track(10)->name = "My MCU Live bus";
    TrackList_UpdateAllExternalSurfaces();
    TakeOutput(0);
    Fader(0, 8, 0);
    EXPECT_NEAR(0.001, Track(10)->volume, 1e-6);
    EXPECT_EQ(1., fakeReaper.master.volume);
    EXPECT_TRUE(units[0]->GetTouchState(GetFakeTrack(10), 0));
    EXPECT_EQ("{11}", fakeReaper.projectState["mculiveout"]);
    EXPECT_EQ(1, fakeReaper.projectStateWriteCount);
}

TEST_F(Surface, MasterFaderLeavesTheMasterAloneWithAnOutputTrack)
{
    StartOneUnit(20);
    Track(10)->name = "mcu live";
    Track(10)->pan = -0.5;
    TrackList_UpdateAllExternalSurfaces();
    MediaTrack* master = GetMasterTrack(nullptr);
    Button(0, 0x70, PRESS);
    EXPECT_TRUE(units[0]->GetTouchState(GetFakeTrack(10), 0));
    EXPECT_FALSE(units[0]->GetTouchState(master, 0));
    Button(0, 0x70, RELEASE);
    TakeOutput(0);

    Button(0, 0x32); // flip
    EXPECT_EQ(12287, LastFader(TakeOutput(0), 8)) << "the pan of the output track, at 3/4 of the range";
    units[0]->SetSurfacePan(master, 1.);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 8));

    units[0]->SetSurfacePan(GetFakeTrack(10), 1.);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(0, LastFader(TakeOutput(0), 8));

    Button(0, 0x01); // page 2 has the output track on strip 3 too
    TakeOutput(0);
    units[0]->SetSurfacePan(GetFakeTrack(10), 0.);
    fakeReaper.now += 1.;
    RunUnits();
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(8192, LastFader(messages, 2));
    EXPECT_EQ(8192, LastFader(messages, 8));
}

TEST_F(Surface, MasterFaderReturnsToTheMasterWhenTheOutputTrackIsDeleted)
{
    StartOneUnit(20);
    Track(10)->name = "mcu live";
    TrackList_UpdateAllExternalSurfaces();
    fakeReaper.tracks.erase(fakeReaper.tracks.begin() + 10);
    Fader(0, 8, 0);
    EXPECT_NEAR(0.001, fakeReaper.master.volume, 1e-6);
}

TEST_F(Surface, OneUnitLooksForTheOutputTrack)
{
    std::vector<std::string> configs = {"8 9 1 1 0", "0 9 0 0 0"}; // the first one in REAPER is the last device
    Start(configs, 20);
    Track(10)->name = "mcu live";
    TrackList_UpdateAllExternalSurfaces();
    fakeReaper.calls = {};
    TrackList_UpdateAllExternalSurfaces();
    EXPECT_EQ(11, fakeReaper.calls.trackGuid) << "up to the output track, once";
    Fader(0, 8, 0);
    EXPECT_EQ(1., Track(10)->volume) << "an extender has no master fader";
    Fader(1, 8, 0);
    EXPECT_NEAR(0.001, Track(10)->volume, 1e-6);
}

// Which master fader controls the master volume

class MasterFaders : public Surface
{
protected:
    // From left to right: M is a unit with a master fader, and X is an extender.
    void StartRow(const std::string& row, int flags = 0)
    {
        ResetFakeReaper(64);
        api = ImportApi();
        for (char type : row)
        {
            AddToRow(type, flags);
        }
        ShowTracks();
    }

    void AddToRow(char type, int flags = 0)
    {
        int unit = (int)units.size();
        std::string device = std::to_string(unit);
        AddUnit(
            type == 'M' ? &ReaMCULive::csurf_mcu_reg : &ReaMCULive::csurf_mcuex_reg,
            std::to_string(8 * unit) + " 9 " + device + " " + device + " " + std::to_string(flags)
        );
    }

    void RemoveLast()
    {
        delete units.back();
        units.pop_back();
        fakeReaper.surfaces = units;
    }

    void Wait(double seconds)
    {
        int count = (int)lround(seconds * 10.);
        for (int i = 0; i < count; i++)
        {
            fakeReaper.now += 0.1;
            RunUnits();
        }
    }

    // Whether moving the master fader of the unit changes the track, and nothing else
    bool Controls(int unit, FakeTrack* track)
    {
        track->volume = fakeReaper.master.volume = 1.;
        track->pan = fakeReaper.master.pan = 0.;
        Fader(unit, 8, 1000);
        Fader(unit, 8, 4000);
        bool isChanged = track->volume != 1. || track->pan != 0.;
        bool isMasterChanged = fakeReaper.master.volume != 1. || fakeReaper.master.pan != 0.;
        EXPECT_EQ(track == &fakeReaper.master && isChanged, isMasterChanged);
        return isChanged;
    }
};

struct UnitRow
{
    const char* types;
    int master; // the unit whose master fader controls the volume
};

class MasterFaderRows
    : public MasterFaders
    , public ::testing::WithParamInterface<UnitRow>
{
};

INSTANTIATE_TEST_SUITE_P(
    MasterFaders,
    MasterFaderRows,
    ::testing::Values(
        UnitRow{"M", 0},
        UnitRow{"MM", 1},
        UnitRow{"MMM", 2},
        UnitRow{"MXM", 2},
        UnitRow{"MMX", 1},
        UnitRow{"MX", 0},
        UnitRow{"XM", 1}
    ),
    [](const ::testing::TestParamInfo<UnitRow>& row) { return std::string(row.param.types); }
);

TEST_P(MasterFaderRows, OnlyTheRightmostControlsTheVolumeInEveryMode)
{
    StartRow(GetParam().types);
    const int buttons[] = {0x28, 0x32, 0x29, 0x2b}; // tracks, flip, and with it sends and plug-in mode
    for (int button : buttons)
    {
        Button((int)units.size() - 1, button);
        for (int unit = 0; unit < (int)units.size(); unit++)
        {
            EXPECT_EQ(unit == GetParam().master, Controls(unit, &fakeReaper.master))
                << "unit "
                << unit
                << " after button "
                << button;
        }
    }
}

TEST_P(MasterFaderRows, TheOthersAreDownAndExtendersGetNothing)
{
    const UnitRow row = GetParam();
    StartRow(row.types);
    api.reset(-1);
    Wait(1.);
    for (int unit = 0; unit < (int)units.size(); unit++)
    {
        int expected = unit == row.master ? UNITY : 0;
        if (row.types[unit] == 'X')
        {
            expected = -1;
        }
        EXPECT_EQ(expected, LastFader(TakeOutput(unit), 8)) << "unit " << unit;
    }
    fakeReaper.master.volume = 0.5;
    TrackList_UpdateAllExternalSurfaces();
    Wait(1.);
    for (int unit = 0; unit < (int)units.size(); unit++)
    {
        EXPECT_EQ(unit == row.master, LastFader(TakeOutput(unit), 8) > 0) << "unit " << unit;
    }
}

TEST_F(MasterFaders, OnlyTheRightmostControlsTheOutputTrack)
{
    StartRow("MMM");
    Track(40)->name = "mcu live";
    TrackList_UpdateAllExternalSurfaces();
    for (int unit = 0; unit < 3; unit++)
    {
        EXPECT_EQ(unit == 2, Controls(unit, Track(40))) << unit;
    }
}

TEST_F(MasterFaders, TheRightmostHasTheHighestOffset)
{
    ResetFakeReaper(64);
    api = ImportApi();
    AddUnit(&ReaMCULive::csurf_mcu_reg, "8 9 1 1 0");
    AddUnit(&ReaMCULive::csurf_mcu_reg, "16 9 2 2 0");
    AddUnit(&ReaMCULive::csurf_mcu_reg, "0 9 0 0 0");
    ShowTracks();
    for (int unit = 0; unit < 3; unit++)
    {
        EXPECT_EQ(unit == 2, Controls(unit, &fakeReaper.master)) << unit;
    }
}

TEST_F(MasterFaders, AnUnusedOneGoesBackDownAfterAMove)
{
    StartRow("MM");
    Wait(1.);
    Button(0, TOUCH, PRESS);
    Fader(0, 8, 9000);
    TakeOutput(0);
    Wait(4.);
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 8)) << "not against the hand";
    Button(0, TOUCH, RELEASE);
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 8));
}

TEST_F(MasterFaders, AnUnusedOneTouchesNoTrack)
{
    StartRow("MMX");
    MediaTrack* master = GetMasterTrack(nullptr);
    for (int unit = 0; unit < 3; unit++)
    {
        Button(unit, TOUCH, PRESS);
        Fader(unit, 8, 9000);
        EXPECT_EQ(unit == 1, units[unit]->GetTouchState(master, 0)) << unit;
        Button(unit, 0x32); // flip
        EXPECT_FALSE(units[unit]->GetTouchState(master, 0)) << unit;
        EXPECT_EQ(unit == 1, units[unit]->GetTouchState(master, 1)) << unit;
        Button(unit, TOUCH, RELEASE);
    }
}

TEST_F(MasterFaders, WithoutMotorsNothingMovesAnUnusedOne)
{
    StartRow("MM", 8);
    api.reset(-1);
    Wait(1.);
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 8));
    EXPECT_FALSE(Controls(0, &fakeReaper.master));
    Fader(0, 8, 16383); // past the volume
    EXPECT_EQ(1., fakeReaper.master.volume);
    EXPECT_EQ("", GetFaderText(0, 8)) << "no mark either";
}

TEST_F(MasterFaders, ScriptsReadAndMoveAnUnusedOne)
{
    StartRow("MM");
    Wait(1.);
    Fader(0, 8, 9000);
    EXPECT_EQ(9000., api.getFaderValue(0, 8, 0));
    Wait(1.);
    TakeOutput(0);
    EXPECT_EQ(16383, api.setFaderValue(0, 8, 1., 0));
    Wait(1.);
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 8)) << "and it stays there";
}

TEST_F(MasterFaders, ItMovesWhenUnitsAreAddedAndRemoved)
{
    StartRow("M");
    AddToRow('M');
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 8));
    EXPECT_FALSE(Controls(0, &fakeReaper.master));
    EXPECT_TRUE(Controls(1, &fakeReaper.master));

    fakeReaper.master.volume = 1.;
    Wait(1.);
    TakeOutput(0);
    RemoveLast();
    Wait(1.);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));
    EXPECT_TRUE(Controls(0, &fakeReaper.master));
}

TEST_F(MasterFaders, AHeldFaderKeepsWhatItControls)
{
    StartRow("MM");
    Button(0, TOUCH, PRESS);
    RemoveLast();
    Fader(0, 8, 3000);
    EXPECT_EQ(1., fakeReaper.master.volume);
    TakeOutput(0);
    Button(0, TOUCH, RELEASE);
    Wait(1.);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));

    Button(0, TOUCH, PRESS);
    AddToRow('M');
    Fader(0, 8, 0);
    EXPECT_NEAR(0.001, fakeReaper.master.volume, 1e-6);
    Button(0, TOUCH, RELEASE);
    RunUnits();
    fakeReaper.master.volume = 1.;
    Fader(0, 8, 9000);
    EXPECT_EQ(1., fakeReaper.master.volume);
}

TEST_F(MasterFaders, AFlippedOneShowsThePanWhenItTakesOver)
{
    StartRow("MM");
    Button(0, 0x32);
    Wait(1.);
    TakeOutput(0);
    RemoveLast();
    Wait(1.);
    EXPECT_EQ(8192, LastFader(TakeOutput(0), 8));
}

// Such as a MIDI keyboard that a script uses
TEST_F(MasterFaders, AUnitOfAScriptDoesNotCount)
{
    StartRow("MM");
    api.setDefault(1, false);
    Wait(1.);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));
    EXPECT_TRUE(Controls(0, &fakeReaper.master));
    EXPECT_FALSE(Controls(1, &fakeReaper.master));
    api.setDefault(1, true);
    Wait(1.);
    EXPECT_FALSE(Controls(0, &fakeReaper.master));
    EXPECT_TRUE(Controls(1, &fakeReaper.master));

    api.setDefault(1, false);
    Wait(1.);
    EXPECT_TRUE(Controls(0, &fakeReaper.master));
}

TEST_F(MasterFaders, AFaderThatIsHeldWhenAScriptEndsDoesNothing)
{
    for (const char* row : {"M", "MM"})
    {
        SCOPED_TRACE(row);
        StartRow(row);
        int last = (int)units.size() - 1;
        Button(0, TOUCH, PRESS);
        for (int unit = last; unit >= 0; unit--)
        {
            api.setDefault(unit, false);
            Wait(0.1);
        }
        for (int unit = 0; unit <= last; unit++)
        {
            api.setDefault(unit, true);
        }
        TakeOutput(0);
        EXPECT_FALSE(Controls(0, &fakeReaper.master));
        EXPECT_FALSE(units[0]->GetTouchState(GetMasterTrack(nullptr), 0));
        EXPECT_EQ(-1, LastFader(TakeOutput(0), 8)) << "nothing pulls against the hand";
        Button(0, TOUCH, RELEASE);
        Wait(1.);
        EXPECT_EQ(last ? 0 : UNITY, LastFader(TakeOutput(0), 8));
        Button(0, TOUCH, PRESS);
        EXPECT_EQ(last == 0, Controls(0, &fakeReaper.master));
        TearDown();
    }
}

// Motors

static int CountFaderMoves(const std::vector<Bytes>& messages, int fader)
{
    int count = 0;
    for (const Bytes& message : messages)
    {
        if (message[0] == 0xe0 + fader)
        {
            count++;
        }
    }
    return count;
}

TEST_F(Surface, MotorsWaitUntilAValueSettles)
{
    StartOneUnit();
    for (int i = 0; i < 20; i++)
    {
        units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.5 + (0.02 * i));
        fakeReaper.now += 0.1;
        RunUnits();
    }
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 0));

    units[0]->SetSurfaceVolume(GetFakeTrack(0), pow(10., 12. / 20.));
    RunUnits();
    fakeReaper.now += 0.39;
    RunUnits();
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 0));
    fakeReaper.now += 0.02;
    RunUnits();
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, CountFaderMoves(messages, 0));
    EXPECT_EQ(16383, LastFader(messages, 0));
}

TEST_F(Surface, ABusyFaderDoesNotHoldUpTheOthers)
{
    StartOneUnit();
    units[0]->SetSurfaceVolume(GetFakeTrack(1), 0.001);
    for (int i = 0; i < 6; i++)
    {
        units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.5 + (0.02 * i));
        RunUnits();
        fakeReaper.now += 0.1;
    }
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastFader(messages, 1));
    EXPECT_EQ(0, CountFaderMoves(messages, 0));
}

TEST_F(Surface, MotorsStayWhenAValueComesBack)
{
    StartOneUnit();
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.1);
    RunUnits();
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 1.);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 0));
}

TEST_F(Surface, MovesByHandAreConfirmedAtOnce)
{
    StartOneUnit();
    Button(0, 0x69, PRESS);
    Fader(0, 1, 5008);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, CountFaderMoves(messages, 1));
    EXPECT_EQ(5008, LastFader(messages, 1));
    Button(0, 0x69, RELEASE);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 1));
}

TEST_F(Surface, MotorsDoNotPullAgainstAHand)
{
    StartOneUnit();
    Button(0, 0x68, PRESS);
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.001);
    fakeReaper.now += 5.;
    RunUnits();
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 0));
    Button(0, 0x68, RELEASE);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 0));
}

TEST_F(Surface, BanksAndFlipMoveTheMotorsAtOnce)
{
    StartOneUnit();
    Track(8)->volume = 0.001;
    Button(0, 0x2f);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 0));
    Button(0, 0x32);
    EXPECT_EQ(8192, LastFader(TakeOutput(0), 0));
}

TEST_F(Surface, ButtonsOnTheUnitMoveTheMotorsAtOnce)
{
    StartOneUnit();
    api.map(0, 0x51, 40029, false); // undo, which can change any fader
    Button(0, 0x51);
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.001); // REAPER's response
    EXPECT_EQ(0, LastFader(TakeOutput(0), 0));

    Button(0, 0x68, PRESS);
    Button(0, 0x68, RELEASE); // as when touch automation takes over again
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 1.);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 0));
}

TEST_F(Surface, WithoutADelayMotorsFollowEveryChange)
{
    Start({"0 9 0 0 0 0"});
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.001);
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.1);
    EXPECT_EQ(2, CountFaderMoves(TakeOutput(0), 0));
}

TEST_F(Surface, MotorDelayIsPartOfTheConfiguration)
{
    // Settings from before this option get the default.
    Start({"0 9 0 0 0", "8 9 1 1 0 250", "16 9 2 2 0 99999", "24 9 3 3 0 -5"});
    EXPECT_STREQ("0 9 0 0 0 400", units[0]->GetConfigString());
    EXPECT_STREQ("8 9 1 1 0 250", units[1]->GetConfigString());
    EXPECT_STREQ("16 9 2 2 0 5000", units[2]->GetConfigString());
    EXPECT_STREQ("24 9 3 3 0 0", units[3]->GetConfigString());
}

// Faders without motors

#define NO_MOTORS "0 9 0 0 8"

static int CountAllFaderMoves(const std::vector<Bytes>& messages)
{
    int count = 0;
    for (const Bytes& message : messages)
    {
        if ((message[0] & 0xf0) == 0xe0)
        {
            count++;
        }
    }
    return count;
}

static double VolumeAt(int faderPosition)
{
    return pow(10., ((faderPosition / 16383. * 72.) - 60.) / 20.); // the fake's curve
}

TEST_F(Surface, MotorSettingIsPartOfTheConfiguration)
{
    // The first versions saved the bits 2 and 4 for other options.
    Start({"0 9 0 0 0", "8 9 1 1 7", "16 9 2 2 8", "24 9 3 3 9 250"});
    EXPECT_STREQ("0 9 0 0 0 400", units[0]->GetConfigString());
    EXPECT_STREQ("8 9 1 1 7 400", units[1]->GetConfigString());
    EXPECT_STREQ("16 9 2 2 8 400", units[2]->GetConfigString());
    EXPECT_STREQ("24 9 3 3 9 250", units[3]->GetConfigString());

    const bool hasMotors[] = {true, true, false, false};
    for (int i = 0; i < 4; i++)
    {
        units[i]->SetSurfaceVolume(GetFakeTrack(8 * i), 0.001);
        fakeReaper.now += 1.;
        RunUnits();
        EXPECT_EQ(hasMotors[i] ? 1 : 0, CountAllFaderMoves(TakeOutput(i))) << i;
    }
}

// The reset message moves the motors of some units.
TEST_F(Surface, ClosingWithoutMotorsTurnsTheLightsOffWithoutAReset)
{
    Start({NO_MOTORS});
    Button(0, 0x10);
    Button(0, 0x29);
    TakeOutput(0);
    delete units[0];
    units.clear();

    std::vector<Bytes> messages = fakeReaper.wires[0]->messages;
    EXPECT_EQ(0, CountAllFaderMoves(messages));
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x10)) << "mute";
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x29)) << "send";
    EXPECT_EQ(0, LastValue(messages, 0xb0, 0x37)) << "the last ring";
    for (const Bytes& message : messages)
    {
        if (message[0] == 0xf0)
        {
            ASSERT_EQ(0x12, message[5]) << "only text for the display";
            for (size_t i = 7; i + 1 < message.size(); i++)
            {
                EXPECT_EQ(' ', message[i]);
            }
        }
    }
}

TEST_F(Surface, ClosingResetsAUnitThatIsFarBehind)
{
    StartOneUnit();
    SetFakeWireStuck(0, true);
    for (int i = 0; i < 1000; i++) // more than the queue holds
    {
        api.setDisplay(0, 0, i % 2 ? "Hello" : "Bye", 7);
    }
    SetFakeWireStuck(0, false);
    delete units[0];
    units.clear();

    std::vector<Bytes> messages = fakeReaper.wires[0]->messages;
    ASSERT_FALSE(messages.empty());
    EXPECT_EQ((Bytes{0xf0, 0x00, 0x00, 0x66, 0x14, 0x08, 0x00, 0xf7}), messages.back());
    EXPECT_LT(messages.size(), 200u) << "it doesn't send the old text first";
}

TEST_F(Surface, ClosingDoesNotWaitForADriverThatHangs)
{
    StartOneUnit();
    SetFakeWireStuck(0, true);
    api.setDisplay(0, 0, "Hello", 7);
    std::chrono::steady_clock::time_point start = std::chrono::steady_clock::now();
    delete units[0];
    std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - start;
    EXPECT_LT(elapsed.count(), 5.);
    EXPECT_FALSE(fakeReaper.wires[0]->isClosed) << "the driver still uses it";

    // The port is free again after the driver has returned.
    SetFakeWireStuck(0, false);
    int errors = 0;
    units[0] = ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 0 0", &errors);
    fakeReaper.surfaces = units;
    EXPECT_EQ(0, errors);
    RunUnits();
    EXPECT_FALSE(TakeOutput(0).empty());
}

// REAPER closes the surface and creates it again at once when a setting changes.
TEST_F(Surface, ANewSettingWaitsUntilThePortsAreFree)
{
    StartOneUnit();
    delete units[0];
    fakeReaper.busyPortCount = 7;
    int errors = 0;
    units[0] = ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 0 8", &errors);
    fakeReaper.surfaces = units;
    EXPECT_EQ(0, errors);
    Button(0, 0x10);
    EXPECT_TRUE(Track(0)->isMuted) << "the input works";
    EXPECT_FALSE(TakeOutput(0).empty()) << "the output works";
}

TEST_F(Surface, APortThatStaysBusyIsReported)
{
    StartOneUnit();
    delete units[0];
    fakeReaper.busyPortCount = 1000000;
    int errors = 0;
    units[0] = ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 0 0", &errors);
    EXPECT_EQ(3, errors);
}

TEST_F(Surface, AMissingUnitIsReportedAtOnce)
{
    StartOneUnit();
    delete units[0];
    fakeReaper.now += 60.;
    fakeReaper.busyPortCount = 1000000;
    fakeReaper.portTryCount = 0;
    int errors = 0;
    units[0] = ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 0 0", &errors);
    EXPECT_EQ(3, errors);
    EXPECT_EQ(2, fakeReaper.portTryCount);
}

TEST_F(Surface, WithoutMotorsNothingInReaperMovesAFader)
{
    Start({NO_MOTORS}, 12);
    AddSend(0, 1, 0.5);
    Track(8)->volume = 0.001;
    Track(8)->pan = 1.;

    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.5);
    units[0]->SetSurfacePan(GetFakeTrack(0), 0.5);
    units[0]->SetSurfaceVolume(GetMasterTrack(nullptr), 0.5);
    // bank right, flip, page 1, flip back, select track 2, its sends, track 3
    const int buttons[] = {0x2f, 0x32, 0x00, 0x32, 0x19, 0x29, 0x1a};
    for (int button : buttons)
    {
        Button(0, button);
    }
    Button(0, 0x19);
    int index = 0;
    double volume = 0.25;
    units[0]->Extended(CSURF_EXT_SETSENDVOLUME, GetFakeTrack(0), &index, &volume);

    Track(10)->name = "mcu live"; // moves the master fader to this track
    TrackList_UpdateAllExternalSurfaces();
    fakeReaper.tracks.erase(fakeReaper.tracks.begin() + 5, fakeReaper.tracks.end());
    TrackList_UpdateAllExternalSurfaces();

    Receive(0, {0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x58, 0xf7}); // the unit was turned on
    api.reset(0);
    api.setDefault(0, false);
    api.setDefault(0, true);
    for (int i = 0; i < 3; i++)
    {
        fakeReaper.now += 1.;
        RunUnits();
    }

    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, CountAllFaderMoves(messages));
    EXPECT_NE(-1, LastValue(messages, 0xb0, 0x30)) << "the V-Pots keep their feedback";
    EXPECT_NE(-1, LastValue(messages, 0x90, 0x29)) << "the lights too";
    EXPECT_NE("", LastText(messages, 0)) << "and the display";
}

TEST_F(Surface, WithoutMotorsEveryMoveIsSentBackOnce)
{
    Start({NO_MOTORS, "8 9 1 1 9"}, 12); // the second one in touch mode, with four tracks
    for (int unit = 0; unit < 2; unit++)
    {
        SCOPED_TRACE(unit);
        const int faders[] = {0, 7, 8}; // the last strip of the second unit is empty
        for (int fader : faders)
        {
            SCOPED_TRACE(fader);
            const int positions[] = {1000, 16383}; // away from the value, and past it
            for (int position : positions)
            {
                Fader(unit, fader, position);
                fakeReaper.now += 5.;
                RunUnits();
                std::vector<Bytes> messages = TakeOutput(unit);
                EXPECT_EQ(1, CountAllFaderMoves(messages));
                EXPECT_EQ(position, LastFader(messages, fader));
            }
        }
    }
    Button(0, 0x29);
    Fader(1, 0, 3000); // has no send
    EXPECT_EQ(3000, LastFader(TakeOutput(1), 0));
    for (int unit = 0; unit < 2; unit++)
    {
        TakeOutput(unit);
        api.setDefault(unit, false);
        Fader(unit, 0, 4000);
        std::vector<Bytes> messages = TakeOutput(unit);
        EXPECT_EQ(1, CountAllFaderMoves(messages));
        EXPECT_EQ(4000, LastFader(messages, 0));
    }
}

TEST_F(Surface, WithoutMotorsAFaderTakesOverWhenItReachesTheValue)
{
    Start({NO_MOTORS});
    const int faders[] = {0, 8};
    double* volumes[] = {&Track(0)->volume, &fakeReaper.master.volume};
    for (int i = 0; i < 2; i++)
    {
        SCOPED_TRACE(faders[i]);
        double* volume = volumes[i];
        Fader(0, faders[i], 1000);
        Fader(0, faders[i], 12000);
        EXPECT_EQ(1., *volume) << "below the value";
        Fader(0, faders[i], 14000);
        EXPECT_NEAR(VolumeAt(14000), *volume, 1e-6) << "passed it on the way up";
        Fader(0, faders[i], 9000);
        EXPECT_NEAR(VolumeAt(9000), *volume, 1e-6) << "follows, however fast";

        *volume = VolumeAt(4000); // changed in REAPER
        Fader(0, faders[i], 8900);
        Fader(0, faders[i], 5000);
        EXPECT_NEAR(VolumeAt(4000), *volume, 1e-6) << "above the value";
        Fader(0, faders[i], 3000);
        EXPECT_NEAR(VolumeAt(3000), *volume, 1e-6) << "passed it on the way down";
    }
}

TEST_F(Surface, WithoutMotorsTheFirstMoveCountsOnlyAtTheValue)
{
    Start({NO_MOTORS});
    Fader(0, 0, UNITY + 1000);
    EXPECT_EQ(1., Track(0)->volume) << "may have come from anywhere";
    Fader(0, 1, UNITY + 100);
    EXPECT_NEAR(VolumeAt(UNITY + 100), Track(1)->volume, 1e-6);

    // A unit that was turned on again can have its faders anywhere.
    Receive(0, {0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x58, 0xf7});
    Fader(0, 1, 5000);
    EXPECT_NEAR(VolumeAt(UNITY + 100), Track(1)->volume, 1e-6);
}

TEST_F(Surface, WithoutMotorsAFaderWithFewStepsReachesTheEnds)
{
    Start({NO_MOTORS});
    Track(0)->volume = 4.; // +12 dB, at the top of the fake's curve
    Track(1)->volume = 0.;
    Fader(0, 0, 127 << 7); // the highest of 128 steps
    EXPECT_NEAR(VolumeAt(127 << 7), Track(0)->volume, 1e-6);
    Fader(0, 1, 1 << 7);
    EXPECT_NEAR(VolumeAt(1 << 7), Track(1)->volume, 1e-6);
}

TEST_F(Surface, WithoutMotorsAFaderHasToReachTheValueOfEachBank)
{
    Start({NO_MOTORS});
    Track(8)->volume = VolumeAt(4000);
    Fader(0, 0, UNITY);
    Fader(0, 0, 13000);
    EXPECT_NEAR(VolumeAt(13000), Track(0)->volume, 1e-6);
    Button(0, 0x2f);
    Fader(0, 0, 12900);
    EXPECT_NEAR(VolumeAt(4000), Track(8)->volume, 1e-6);
    Fader(0, 0, 3000);
    EXPECT_NEAR(VolumeAt(3000), Track(8)->volume, 1e-6);
    Button(0, 0x2e);
    Fader(0, 0, 3100);
    EXPECT_NEAR(VolumeAt(13000), Track(0)->volume, 1e-6);
    Fader(0, 0, 13100);
    EXPECT_NEAR(VolumeAt(13100), Track(0)->volume, 1e-6);
}

TEST_F(Surface, WithoutMotorsFlippedFadersReachThePan)
{
    Start({NO_MOTORS});
    Track(0)->pan = 0.5; // 1/4 of the range, as the left is up
    Button(0, 0x32);
    Fader(0, 0, 10000);
    Fader(0, 0, 5000);
    EXPECT_EQ(0.5, Track(0)->pan);
    Fader(0, 0, 3000);
    EXPECT_NEAR(1. - (3000 / 8191.5), Track(0)->pan, 1e-6);
    EXPECT_EQ(1., Track(0)->volume);

    Button(0, 0x32);
    Fader(0, 0, 3100);
    EXPECT_EQ(1., Track(0)->volume) << "controls the volume again";
}

TEST_F(Surface, WithoutMotorsFadersReachTheSend)
{
    Start({NO_MOTORS});
    AddSend(0, 20, VolumeAt(4000)); // panned 0.25 to the right, 3/8 of the range
    Track(0)->hardwareOutputCount = 1;
    Track(20)->isSelected = true;
    Fader(0, 0, UNITY);
    Button(0, 0x29);
    Fader(0, 0, 13000);
    EXPECT_NEAR(VolumeAt(4000), Track(0)->sends[0].volume, 1e-6);
    Fader(0, 0, 3900);
    EXPECT_NEAR(VolumeAt(3900), Track(0)->sends[0].volume, 1e-6);
    Button(0, 0x32);
    Fader(0, 0, 4000);
    EXPECT_EQ(0.25, Track(0)->sends[0].pan);
    Fader(0, 0, 7000);
    EXPECT_NEAR(1. - (7000 / 8191.5), Track(0)->sends[0].pan, 1e-6);
    EXPECT_NEAR(1., Track(0)->volume, 1e-3);
}

TEST_F(Surface, WithoutMotorsAFaderFollowsAutomationOnlyWhenItIsThere)
{
    Start({NO_MOTORS});
    Fader(0, 0, UNITY);
    fakeReaper.automationGain = 0.5; // REAPER now shows 6 dB less, at 12288
    Fader(0, 0, 13500);
    EXPECT_NEAR(1., Track(0)->volume, 1e-3);
    Fader(0, 0, 12200);
    EXPECT_NEAR(VolumeAt(12200), Track(0)->volume, 1e-6);
}

TEST_F(Surface, WithoutMotorsTouchModeStillIgnoresUntouchedFaders)
{
    Start({"0 9 0 0 9"});
    Fader(0, 0, 13000);
    Fader(0, 0, 14000);
    EXPECT_EQ(1., Track(0)->volume) << "passed the value without a touch";
    fakeReaper.refreshCount = 0;
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(0, fakeReaper.refreshCount) << "there is no motor to bring back";
    Button(0, 0x68, PRESS);
    Fader(0, 0, 14500);
    EXPECT_EQ(1., Track(0)->volume) << "moves on from 14000";
    Fader(0, 0, 13500);
    EXPECT_NEAR(VolumeAt(13500), Track(0)->volume, 1e-6);
}

TEST_F(Surface, AFaderAwayFromTheValueDoesNotCountAsTouched)
{
    // REAPER writes automation for a touched fader, also when it doesn't move.
    Start({NO_MOTORS});
    MediaTrack* track = GetFakeTrack(0);
    Fader(0, 0, 5000);
    EXPECT_FALSE(units[0]->GetTouchState(track, 0));
    Fader(0, 0, 14000);
    EXPECT_TRUE(units[0]->GetTouchState(track, 0));
    fakeReaper.now += 4.;
    EXPECT_FALSE(units[0]->GetTouchState(track, 0)) << "no sensor";

    Button(0, 0x69, PRESS);
    Fader(0, 1, 5000);
    EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(1), 0));
    Fader(0, 1, 14000);
    fakeReaper.now += 60.;
    EXPECT_TRUE(units[0]->GetTouchState(GetFakeTrack(1), 0));
}

TEST_F(Surface, AValueThatPassesAStillFaderDoesNotTouchIt)
{
    Start({NO_MOTORS});
    Fader(0, 0, 5000);
    Track(0)->volume = VolumeAt(5000); // as when automation passes the position
    EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(0), 0));

    Fader(0, 1, UNITY);
    Button(0, 0x69, PRESS); // a finger rests on the fader
    EXPECT_FALSE(units[0]->GetTouchState(GetFakeTrack(1), 0));
    Fader(0, 1, 13000);
    EXPECT_TRUE(units[0]->GetTouchState(GetFakeTrack(1), 0));
}

TEST_F(Surface, MasterFaderTouchSurvivesADeletedOutputTrack)
{
    Start({NO_MOTORS}, 20);
    Track(10)->name = "mcu live";
    TrackList_UpdateAllExternalSurfaces();
    Button(0, 0x70, PRESS); // the finger stays on it
    Fader(0, 8, UNITY);
    Track(10)->volume = 0.001;
    MediaTrack* master = GetMasterTrack(nullptr);
    EXPECT_FALSE(units[0]->GetTouchState(master, 0)) << "away from the output track";
    fakeReaper.tracks.erase(fakeReaper.tracks.begin() + 10);
    EXPECT_TRUE(units[0]->GetTouchState(master, 0)) << "before the next RunUnits()";
}

TEST_F(Surface, ScriptsMoveFadersAlsoWithoutMotors)
{
    Start({NO_MOTORS});
    Fader(0, 0, 13000);
    TakeOutput(0);
    EXPECT_EQ(16383, api.setFaderValue(0, 0, 1., 0));
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 0));
    // With a motor the fader is at the top now, and without one still at 13000.
    Fader(0, 0, 16300);
    EXPECT_EQ(1., Track(0)->volume);
    Fader(0, 0, 13500);
    EXPECT_NEAR(VolumeAt(13500), Track(0)->volume, 1e-6);

    // A script can also send the MIDI message.
    Fader(0, 0, 13000);
    api.sendMidiMessage(0, 0xe0, 0x7f, 0x7f, nullptr, 0);
    Track(0)->volume = 1.;
    Fader(0, 0, 16300);
    EXPECT_EQ(1., Track(0)->volume);
}

TEST_F(Surface, MotorsGoToTheValuesWhenTheyAreTurnedOnAgain)
{
    Start({NO_MOTORS});
    Fader(0, 0, 1000);
    Track(1)->volume = VolumeAt(4000);

    // REAPER applies new settings by creating the surface again.
    fakeReaper.surfaces.clear();
    delete units[0];
    units[0] = ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 0 0", nullptr);
    fakeReaper.surfaces = units;
    TrackList_UpdateAllExternalSurfaces();
    fakeReaper.now += 1.;
    RunUnits();
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(UNITY, LastFader(messages, 0));
    EXPECT_EQ(4000, LastFader(messages, 1));
    EXPECT_EQ(UNITY, LastFader(messages, 8));
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6) << "a motor fader is always at the value";
}

TEST_F(Surface, FaderTextShowsTheWayToTheValueWithoutAMotor)
{
    Start({NO_MOTORS}, 8);
    EXPECT_EQ("0.0 ?", GetFaderText(0, 0)) << "the position is unknown";
    EXPECT_EQ("0.0 ?", GetFaderText(0, 8)) << "the master";
    Fader(0, 0, 5000);
    EXPECT_EQ("0.0 ^", GetFaderText(0, 0));
    Fader(0, 0, UNITY);
    EXPECT_EQ("0.0", GetFaderText(0, 0));
    Fader(0, 0, 12000);
    EXPECT_EQ("-7.3", GetFaderText(0, 0));

    Track(0)->volume = VolumeAt(5000); // changed in REAPER
    EXPECT_EQ("-38.0v", GetFaderText(0, 0));
    Button(0, 0x32);
    EXPECT_EQ("C v", GetFaderText(0, 0)) << "the center is at 8192";
    Track(0)->pan = -1.;
    EXPECT_EQ("100L ^", GetFaderText(0, 0)) << "the left is up";
    Button(0, 0x32);
    Fader(0, 0, 16383);
    api.reset(0);
    EXPECT_EQ("-38.0?", GetFaderText(0, 0)) << "unknown again";

    Button(0, 0x29);
    EXPECT_EQ("", GetFaderText(0, 0)) << "has no send";
}

TEST_F(Surface, FaderTextWithAMarkLeavesRoomBetweenTheStrips)
{
    Start({NO_MOTORS});
    Fader(0, 0, 16383);

    const struct
    {
        double db;
        const char* text;
    } cases[] = {
        {    0.,  "0.0 v"},
        { -99.9, "-99.9v"},
        {-120.3, "-120 v"},
        { -150., "-inf v"},
    };

    for (int i = 0; i < 4; i++)
    {
        Track(0)->volume = pow(10., cases[i].db / 20.);
        EXPECT_EQ(cases[i].text, GetFaderText(0, 0));
    }
}

// A unit that is slower than what it gets

TEST_F(Surface, AFullRefreshFitsWhenTheUnitIsBehind)
{
    StartOneUnit(4); // the empty strips need the most messages
    SetFakeWireStuck(0, true);
    for (int i = 0; i < 3; i++)
    {
        api.reset(0);
        Button(0, i % 2); // another page
    }
    const std::string sysex = "\xf0" + std::string(1022, 'x') + "\xf7"; // the longest message of a script
    EXPECT_EQ(1024, api.sendMidiMessage(0, 0, 0, 0, sysex.data(), (int)sysex.size()));
    SetFakeWireStuck(0, false);
}

TEST_F(Surface, WhatDidNotFitIsSentLater)
{
    StartOneUnit();
    SetFakeWireStuck(0, true);
    for (int i = 0; i < 100000 && api.setButtonValue(0, 0x65, 1) == 1; i++)
        ;
    EXPECT_EQ(-1, api.setButtonValue(0, 0x65, 1));
    EXPECT_EQ(-1, api.setFaderValue(0, 0, 1., 0));
    EXPECT_EQ(-1, api.setEncoderValue(0, 0, 1., 0));
    EXPECT_EQ(-1, api.setMeterValue(0, 0, 1., 0));
    EXPECT_EQ(0, api.sendMidiMessage(0, 0x90, 0x65, 1, nullptr, 0));

    Track(0)->volume = 0.001;
    Track(1)->pan = -1.;
    Track(2)->isMuted = true;
    Track(3)->name = "Bass";
    TrackList_UpdateAllExternalSurfaces();
    for (int i = 0; i < 10; i++)
    {
        fakeReaper.now += 0.5;
        RunUnits();
    }

    SetFakeWireStuck(0, false);
    TakeOutput(0);
    for (int i = 0; i < 2; i++)
    {
        fakeReaper.now += 0.5;
        RunUnits();
    }
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastFader(messages, 0));
    EXPECT_EQ(1, LastValue(messages, 0xb0, 0x31));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x12));
    EXPECT_EQ("Bass   ", LastText(messages, 21));
    EXPECT_EQ("100L   ", LastText(messages, 63));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x00)) << "the page";
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x28)) << "the mode";

    fakeReaper.now += 0.5;
    RunUnits();
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 0)) << "only once";
}

// Display

TEST_F(Surface, TrackNameIsOneMessageOfSevenCharacters)
{
    StartOneUnit(2);
    units[0]->SetTrackTitle(GetFakeTrack(1), "Vocals lead");
    EXPECT_EQ(
        (std::vector<Bytes>{
            {0xf0, 0x00, 0x00, 0x66, 0x14, 0x12, 0x07, 'V', 'o', 'c', 'a', 'l', 's', ' ', 0xf7}
    }),
        TakeOutput(0)
    );
}

TEST_F(Surface, TrackNamesAreSentAsMidiData)
{
    StartOneUnit(2);
    units[0]->SetTrackTitle(GetFakeTrack(0), "K\xc3\xa4sikirja");
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ("K?siki ", LastText(messages, 0));
    for (const Bytes& message : messages)
    {
        for (int i = 1; i < (int)message.size() - 1; i++)
        {
            EXPECT_LT(message[i], 0x80);
        }
    }
    units[0]->SetTrackTitle(GetFakeTrack(1), "");
    EXPECT_EQ("  02   ", LastText(TakeOutput(0), 7));
}

TEST_F(Surface, ScriptsReadTheDisplayWithoutAnOutputDevice)
{
    StartWithoutOutput(9);
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    units[0]->SetTrackTitle(GetFakeTrack(7), "Vocals lead");
    EXPECT_EQ("Vocals ", GetStripText(0, 0, 7));
    api.setDisplay(0, 60, "Hello", 10);
    EXPECT_EQ("Hello     ", GetDisplay(0).substr(60, 10));

    Button(0, 0x2f); // the second page has one track
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    EXPECT_EQ("       ", GetStripText(0, 0, 7));
}

TEST_F(Surface, TimeDisplayIsRepeatedEveryTwoSeconds)
{
    StartOneUnit();
    fakeReaper.now += 0.5;
    RunUnits();
    EXPECT_EQ(-1, LastValue(TakeOutput(0), 0xb0, 0x40));
    fakeReaper.now += 2.;
    RunUnits();
    EXPECT_EQ('0', LastValue(TakeOutput(0), 0xb0, 0x40));
}

TEST_F(Surface, TimeDisplayShowsNegativeTimesWithASign)
{
    struct
    {
        int mode; // 0 time, 1 measures and beats, 3 seconds
        double position;
        double timeOffset;
        int measureOffset;
        const char* text;
    } const cases[] = {
        {0, 5.25,      0.,   0, "   0005250"},
        {0, 5.25,    -10.,   0, "  -0004750"},
        {0,   0., -3725.5,   0, " -10205500"},
        {0,   0., -36000.,   0, "-100000000"},
        {3, 5.25,      0.,   0, "      5 25"},
        {3, 5.25,    -10.,   0, "     -4 75"},
        {3,  9.5,    -10.,   0, "     -0 50"},
        {1, 4.75,      0.,   0, "  3 2  500"},
        {1, 4.75,      0.,  -5, " -2 2  500"},
        {1, 4.75,      0., -15, "-12 2  500"},
    };

    StartOneUnit();
    int number = 0;
    for (const auto& test : cases)
    {
        SCOPED_TRACE(number++);
        fakeReaper.position = test.position;
        *(int*)projectconfig_var_addr(nullptr, ReaMCULive::g_host_config.timeMode2) = test.mode;
        *(double*)projectconfig_var_addr(nullptr, ReaMCULive::g_host_config.timeOffset) = test.timeOffset;
        *(int*)projectconfig_var_addr(nullptr, ReaMCULive::g_host_config.measureOffset) = test.measureOffset;
        fakeReaper.now += 3.;
        RunUnits();
        std::vector<Bytes> messages = TakeOutput(0);
        std::string text;
        for (int i = 9; i >= 0; i--)
        {
            int value = LastValue(messages, 0xb0, 0x40 + i);
            text += value > 0 ? (char)value : ' ';
        }
        EXPECT_EQ(test.text, text);
    }
}

// The strips whose values on the second row were sent
static int CountValueTexts(const std::vector<Bytes>& messages)
{
    int count = 0;
    for (const Bytes& message : messages)
    {
        if (message.size() > 8 && message[5] == 0x12 && message[6] >= 56)
        {
            count += ((int)message.size() - 8) / 7;
        }
    }
    return count;
}

TEST_F(Surface, SecondRowShowsTheValuesOnTheEncoders)
{
    StartOneUnit(9);
    AddSend(0, 8, 0.5); // panned 0.25 to the right
    Track(0)->pan = -0.5;
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ("50L    ", LastText(TakeOutput(0), 56));
    EXPECT_EQ("50L    C      ", GetDisplay(0).substr(56, 14));

    Button(0, 0x32);
    EXPECT_EQ("0.0    ", GetStripText(0, 1, 0));
    Track(8)->isSelected = true;
    Button(0, 0x29);
    EXPECT_EQ("-6.0   ", GetStripText(0, 1, 0));
    EXPECT_EQ("       ", GetStripText(0, 1, 1)) << "has no send";
    Button(0, 0x32);
    EXPECT_EQ("25R    ", GetStripText(0, 1, 0));
}

TEST_F(Surface, SecondRowWorksWithoutAnOutputDevice)
{
    StartWithoutOutput(9);
    EXPECT_EQ("C      ", GetStripText(0, 1, 7));
    Button(0, 0x2f);
    EXPECT_EQ("C      ", GetStripText(0, 1, 0));
    EXPECT_EQ("       ", GetStripText(0, 1, 7));

    Button(0, 0x2e);
    AddSend(0, 8, 0.5); // panned 0.25 to the right
    Track(8)->isSelected = true;
    Button(0, 0x29);
    RunUnits();
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    EXPECT_EQ("25R    ", GetStripText(0, 1, 0));
    Button(0, 0x32);
    RunUnits();
    EXPECT_EQ("-6.0   ", GetStripText(0, 1, 0));
}

TEST_F(Surface, SecondRowChangesTogetherWithTheTracks)
{
    StartOneUnit(9);
    Track(8)->pan = 1.;
    api.setDisplay(0, 56, "Hello  Hello", 14);
    fakeReaper.pendingInput[0].push_back({0x90, 0x2f, PRESS});
    fakeReaper.now += 0.04;
    RunUnits();
    fakeReaper.now += 0.04;
    RunUnits();
    EXPECT_EQ("100R   ", GetStripText(0, 1, 0));
    EXPECT_EQ("       ", GetStripText(0, 1, 1)) << "no track";
}

TEST_F(Surface, NamesAndValuesReturnAfterAScriptOrAReset)
{
    StartOneUnit();
    api.setDefault(0, false);
    api.setDisplay(0, 0, "Hello", 112);
    api.setDefault(0, true);
    RunUnits();
    fakeReaper.now += 0.04;
    RunUnits();
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    EXPECT_EQ("C      ", GetStripText(0, 1, 0));

    api.reset(0);
    RunUnits();
    fakeReaper.now += 0.04;
    RunUnits();
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    EXPECT_EQ("C      ", GetStripText(0, 1, 0));

    fakeReaper.refreshCount = 0;
    api.setDefault(0, true); // as it was
    RunUnits();
    EXPECT_EQ(0, fakeReaper.refreshCount);
}

TEST_F(Surface, SecondRowSendsOnlyChangesAndNotMoreThanFiveTimesASecond)
{
    StartOneUnit();
    fakeReaper.now += 10.;
    RunUnits();
    EXPECT_EQ(0, CountValueTexts(TakeOutput(0)));

    for (int i = 0; i < 100; i++) // one second of pan automation on one track
    {
        Track(3)->pan = i / 100.;
        fakeReaper.now += 0.01;
        RunUnits();
    }
    int count = CountValueTexts(TakeOutput(0));
    EXPECT_GE(count, 4);
    EXPECT_LE(count, 5);
}

TEST_F(Surface, TextOfAScriptStaysOnTheSecondRowUntilTheValueChanges)
{
    StartOneUnit();
    api.setDisplay(0, 56, "Hello", 7);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ("Hello  ", GetStripText(0, 1, 0));
    Track(0)->pan = 1.;
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ("100R   ", GetStripText(0, 1, 0));

    api.setDefault(0, false);
    api.setDisplay(0, 56, "Hello", 7);
    Track(0)->pan = 0.;
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ("Hello  ", GetStripText(0, 1, 0));
}

TEST_F(Surface, FaderTextFollowsFlipAndReaper)
{
    StartWithoutOutput(9);
    Track(0)->volume = 0.5;
    Track(0)->pan = -0.5;
    Track(8)->pan = 1.;
    EXPECT_EQ("-6.0", GetFaderText(0, 0));
    EXPECT_EQ("0.0", GetFaderText(0, 8)) << "the master";
    EXPECT_EQ("", GetFaderText(0, 9)) << "not a fader of an MCU";

    Button(0, 0x32);
    EXPECT_EQ("50L", GetFaderText(0, 0));
    EXPECT_EQ("C", GetFaderText(0, 1));
    Button(0, 0x2f);
    EXPECT_EQ("100R", GetFaderText(0, 0));
    EXPECT_EQ("", GetFaderText(0, 1)) << "no track";

    api.setDefault(0, false);
    EXPECT_EQ("", GetFaderText(0, 0)) << "a script controls the unit";
}

TEST_F(Surface, VolumeTextHasOneDecimal)
{
    StartWithoutOutput();

    const struct
    {
        double db;
        const char* text;
    } cases[] = {
        {   12.,   "12.0"},
        { -0.04,    "0.0"},
        { -0.06,   "-0.1"},
        {-120.3, "-120.3"},
        { -150.,   "-inf"},
    };

    for (int i = 0; i < 5; i++)
    {
        Track(0)->volume = pow(10., cases[i].db / 20.);
        EXPECT_EQ(cases[i].text, GetFaderText(0, 0));
    }
    Track(0)->volume = 0.;
    EXPECT_EQ("-inf", GetFaderText(0, 0));
}

TEST_F(Surface, FaderTextInSendsModeIsTheSend)
{
    StartWithoutOutput();
    AddSend(0, 20, 0.5); // panned 0.25 to the right
    Track(0)->hardwareOutputCount = 1;
    Button(0, 0x29);
    EXPECT_EQ("", GetFaderText(0, 0)) << "no track is selected";
    Track(20)->isSelected = true;
    EXPECT_EQ("-6.0", GetFaderText(0, 0));
    EXPECT_EQ("", GetFaderText(0, 1)) << "has no send";
    EXPECT_EQ("0.0", GetFaderText(0, 8)) << "the master is not a send";
    Button(0, 0x32);
    EXPECT_EQ("25R", GetFaderText(0, 0));
}

TEST_F(Surface, FaderTextFollowsAutomation)
{
    StartWithoutOutput();
    AddSend(0, 20, 1.);
    Track(20)->isSelected = true;
    fakeReaper.automationGain = 0.5;
    EXPECT_EQ("-6.0", GetFaderText(0, 0));
    Button(0, 0x29);
    EXPECT_EQ("-6.0", GetFaderText(0, 0));
}

TEST_F(Surface, FaderTextSurvivesADeletedOutputTrack)
{
    StartWithoutOutput(20);
    Track(10)->name = "mcu live";
    Track(10)->volume = 0.5;
    TrackList_UpdateAllExternalSurfaces();
    EXPECT_EQ("-6.0", GetFaderText(0, 8));
    fakeReaper.tracks.erase(fakeReaper.tracks.begin() + 10);
    EXPECT_EQ("0.0", GetFaderText(0, 8)) << "before the next RunUnits()";
}

// Banks

TEST_F(Surface, BanksReachTheLastTracksWithTwoUnits)
{
    StartTwoUnits(20);
    Button(0, 0x2f);
    Fader(0, 3, 0);
    EXPECT_NEAR(0.001, Track(19)->volume, 1e-6);
    Button(0, 0x2f); // already at the end
    Fader(0, 3, 16383);
    EXPECT_GT(Track(19)->volume, 1.);
    Button(0, 0x2e);
    Fader(1, 0, 0);
    EXPECT_NEAR(0.001, Track(8)->volume, 1e-6);
}

TEST_F(Surface, PageLedIsOnTheUnitWithThePage)
{
    StartTwoUnits(200);
    Button(1, 0x01); // page 9 of 16 faders each
    EXPECT_EQ(PRESS, LastValue(TakeOutput(1), 0x90, 0x01));
    Button(0, 0x2f); // page 10, from the other unit
    std::vector<Bytes> messages = TakeOutput(1);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x01));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x02));
    EXPECT_EQ(-1, LastValue(messages, 0x90, 0x00));
}

TEST_F(Surface, PageLedIsOnAfterAStartOrAReset)
{
    ResetFakeReaper(200);
    api = ImportApi();
    units.push_back(ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 0 0", nullptr));
    fakeReaper.surfaces = units;
    EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x00));

    Button(0, 0x02);
    TakeOutput(0);
    api.reset(0); // the unit itself keeps its lights
    Button(0, 0x03);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x02));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x03));

    Receive(0, {0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x58, 0xf7}); // was turned off and on
    messages = TakeOutput(0);
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x03));
    EXPECT_EQ('5', LastValue(messages, 0xb0, 0x4a)) << "track 25";
}

TEST_F(Surface, AResetUnitOfASplitShowsItsOwnBank)
{
    StartTwoUnits(200);
    Button(1, 0x29); // sends on the last unit
    Button(0, 0x02);
    TakeOutput(1);
    api.reset(1);
    std::vector<Bytes> messages = TakeOutput(1);
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x00)) << "the split has its own pages";
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x02));
}

TEST_F(Surface, SeveralChangesInOneRunRefreshOnce)
{
    StartOneUnit();
    fakeReaper.refreshCount = 0;
    for (int button = 1; button < 6; button++)
    {
        fakeReaper.pendingInput[0].push_back({0x90, (unsigned char)button, PRESS});
    }
    RunUnits();
    EXPECT_EQ(1, fakeReaper.refreshCount);
}

// Transport buttons

TEST_F(Surface, TransportButtonsHaveLiveFunctions)
{
    StartOneUnit();
    AddSend(0, 20, 0.5);
    Track(20)->isSelected = true;

    Button(0, 0x55);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(8)->volume, 1e-6) << "bank right";
    Button(0, 0x54);
    Fader(0, 1, 0);
    EXPECT_NEAR(0.001, Track(1)->volume, 1e-6) << "bank left";
    Button(0, 0x5d);
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->pan) << "flip";
    Button(0, 0x5d);
    Button(0, 0x5b);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->sends[0].volume, 1e-6) << "sends";
    EXPECT_EQ(1., Track(0)->volume);
    Button(0, 0x5b);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6) << "back to tracks";
}

TEST_F(Surface, OnlyTransportButtonsWithoutAFunctionArePassedToActions)
{
    StartOneUnit();
    const int buttons[] = {0x54, 0x55, 0x5b, 0x5c, 0x5d, 0x5f};
    for (int button : buttons)
    {
        Button(0, button);
    }
    EXPECT_EQ(std::vector<Bytes>(), fakeReaper.actionEvents);
    Button(0, 0x56); // cycle
    Button(0, 0x5e); // play
    EXPECT_EQ(
        (std::vector<Bytes>{
            {0xbf, 0x56, 0},
            {0xbf, 0x5e, 0}
    }),
        fakeReaper.actionEvents
    );
    EXPECT_EQ(std::vector<int>(), fakeReaper.commands);
}

TEST_F(Surface, TransportLightsFollowTheModeAndFlip)
{
    StartOneUnit();
    Button(0, 0x29); // the dedicated button
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x29));
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x5b));
    Button(0, 0x5b);
    messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x29));
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x5b));

    Button(0, 0x32);
    messages = TakeOutput(0);
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x32));
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x5d));
    Button(0, 0x5d);
    messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x32));
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x5d));
}

TEST_F(Surface, TransportLightsIgnoreThePlayState)
{
    StartOneUnit();
    units[0]->SetPlayState(true, false, true);
    units[0]->SetPlayState(false, false, false);
    EXPECT_EQ(std::vector<Bytes>(), TakeOutput(0));
}

TEST_F(Surface, ResetUnitsGetTheirLightsBack)
{
    StartTwoUnits();
    Button(0, 0x5b);
    Button(1, 0x5d);
    TakeOutput(0);
    TakeOutput(1);
    Bytes connectionQuery = {0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x58, 0xf7};
    for (int unit = 0; unit < 2; unit++)
    {
        Receive(unit, connectionQuery);
        std::vector<Bytes> messages = TakeOutput(unit);
        EXPECT_EQ(1, LastValue(messages, 0x90, 0x28)) << unit;
        EXPECT_EQ(1, LastValue(messages, 0x90, 0x29)) << unit;
        EXPECT_EQ(1, LastValue(messages, 0x90, 0x5b)) << unit;
        EXPECT_EQ(unit, LastValue(messages, 0x90, 0x32)) << "only unit 1 is flipped";
        EXPECT_EQ(unit, LastValue(messages, 0x90, 0x5d)) << "only unit 1 is flipped";
    }
}

TEST_F(Surface, LightsAreRightWhenAScriptEnablesTheDefaultsAgain)
{
    StartOneUnit();
    Button(0, 0x5b);
    Button(0, 0x5d);
    api.setDefault(0, false);
    TakeOutput(0);
    api.reset(0);
    EXPECT_EQ(-1, LastValue(TakeOutput(0), 0x90, 0x5b)) << "for the script";
    api.setDefault(0, true);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x5b));
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x5d));
}

TEST_F(Surface, ControlsGoBackWhenAScriptEnablesTheDefaultsAgain)
{
    StartOneUnit();
    Button(0, 0x02); // page 3
    api.setDefault(0, false);
    api.setFaderValue(0, 0, 0., 0);
    Fader(0, 1, 0);
    api.setEncoderValue(0, 0, 1., 0);
    api.setButtonValue(0, 0x02, 0);
    api.setButtonValue(0, 0x05, PRESS);
    TakeOutput(0);

    api.setDefault(0, true);
    RunUnits();
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(UNITY, LastFader(messages, 0));
    EXPECT_EQ(UNITY, LastFader(messages, 1)) << "moved by hand";
    EXPECT_EQ(6, LastValue(messages, 0xb0, 0x30)) << "in the middle";
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x02));
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x05));
}

TEST_F(Surface, ScriptsCanReplaceTransportButtons)
{
    StartOneUnit();
    const int buttons[] = {0x54, 0x55, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f};
    int track = 0;
    for (int button : buttons)
    {
        fakeReaper.actionEvents.clear();
        fakeReaper.commands.clear();
        TakeOutput(0);
        api.setButtonPassthrough(0, button, true);
        Button(0, button);
        EXPECT_EQ(
            (std::vector<Bytes>{
                {0xbf, (unsigned char)button, 0}
        }),
            fakeReaper.actionEvents
        );
        api.map(0, button, 40340, false);
        Button(0, button);
        EXPECT_EQ(std::vector<int>{40340}, fakeReaper.commands);
        EXPECT_EQ(1u, fakeReaper.actionEvents.size());
        api.map(0, button, 0, false);
        api.map(0, button, 0x10 + track, true);
        Button(0, button);
        EXPECT_TRUE(Track(track++)->isMuted);
        EXPECT_EQ(1u, fakeReaper.actionEvents.size());

        std::vector<Bytes> messages = TakeOutput(0);
        EXPECT_EQ(-1, LastValue(messages, 0x90, 0x29)) << "the mode stays";
        EXPECT_EQ(-1, LastValue(messages, 0x90, 0x2b)) << "the mode stays";
        EXPECT_EQ(-1, LastValue(messages, 0x90, 0x32)) << "flip stays";
    }
}

TEST_F(Surface, ScriptsReadTheModeAndFlipOfEachUnit)
{
    StartTwoUnits();
    EXPECT_EQ(1, GetMode(0));
    EXPECT_EQ(1, GetMode(1));
    Button(0, 0x5b); // sends on the last unit
    Button(1, 0x5d);
    EXPECT_EQ(1, GetMode(0));
    EXPECT_EQ(2, GetMode(1));
    EXPECT_FALSE(IsFlipped(0));
    EXPECT_TRUE(IsFlipped(1));

    api.setDefault(1, false);
    EXPECT_EQ(0, GetMode(1)) << "a script controls the unit";
    EXPECT_FALSE(IsFlipped(1));
}

TEST_F(Surface, ScriptsReadTheModeWithoutAnOutputDevice)
{
    StartWithoutOutput();
    Button(0, 0x29);
    Button(0, 0x32);
    EXPECT_EQ(2, GetMode(0));
    EXPECT_TRUE(IsFlipped(0));
}

// Sends and split

TEST_F(Surface, SendButtonPutsSendsOnTheFaders)
{
    StartOneUnit();
    AddSend(0, 20, 0.001);
    Track(20)->isSelected = true;
    Button(0, 0x29);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x29));
    EXPECT_EQ(0, LastFader(messages, 0));
    EXPECT_EQ(UNITY, LastFader(messages, 8)) << "the master is not a send";

    Fader(0, 0, 16383);
    EXPECT_NEAR(pow(10., 12. / 20.), Track(0)->sends[0].volume, 1e-3);
    EXPECT_EQ(1., Track(0)->volume);
    Fader(0, 1, 0); // has no send
    EXPECT_EQ(1., Track(1)->volume);

    Button(0, 0x28);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6);
}

TEST_F(Surface, FlipPutsSendPansOnTheFaders)
{
    StartOneUnit();
    AddSend(0, 20, 0.5); // panned 0.25 to the right
    Track(20)->isSelected = true;
    Button(0, 0x29);
    TakeOutput(0);
    Button(0, 0x32);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x32));
    EXPECT_EQ(6144, LastFader(messages, 0)) << "3/8 of the range";
    EXPECT_EQ(9, LastValue(messages, 0xb0, 0x30)) << "3/4 of 11 steps";

    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->sends[0].pan);
    EXPECT_EQ(0.5, Track(0)->sends[0].volume);
    Receive(0, {0xb0, 0x10, 0x01});
    EXPECT_GT(Track(0)->sends[0].volume, 0.5);
    EXPECT_EQ(1., Track(0)->sends[0].pan);
    EXPECT_EQ(1., Track(0)->volume);
    EXPECT_EQ(0., Track(0)->pan);

    // changes made in REAPER
    int index = 0;
    double pan = -1.;
    double volume = 0.001;
    TakeOutput(0);
    units[0]->Extended(CSURF_EXT_SETSENDPAN, GetFakeTrack(0), &index, &pan);
    units[0]->Extended(CSURF_EXT_SETSENDVOLUME, GetFakeTrack(0), &index, &volume);
    fakeReaper.now += 1.;
    RunUnits();
    messages = TakeOutput(0);
    EXPECT_EQ(16383, LastFader(messages, 0));
    EXPECT_EQ(1, LastValue(messages, 0xb0, 0x30));

    Button(0, 0x32);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->sends[0].volume, 1e-6);
}

TEST_F(Surface, SendsWorkOnTracksWithHardwareOutputs)
{
    StartOneUnit();
    Track(0)->hardwareOutputCount = 2;
    AddSend(0, 20, 0.5); // panned 0.25 to the right
    Track(20)->isSelected = true;
    Button(0, 0x29);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->sends[0].volume, 1e-6);
    Receive(0, {0xb0, 0x10, 0x01});
    EXPECT_GT(Track(0)->sends[0].pan, 0.25);

    // changes made in REAPER, first to a hardware output
    fakeReaper.now += 1.;
    TakeOutput(0);
    int index = 0;
    double volume = pow(10., 12. / 20.);
    units[0]->Extended(CSURF_EXT_SETSENDVOLUME, GetFakeTrack(0), &index, &volume);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 0));
    index = 2;
    units[0]->Extended(CSURF_EXT_SETSENDVOLUME, GetFakeTrack(0), &index, &volume);
    fakeReaper.now += 1.;
    RunUnits();
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 0));

    Button(0, 0x32);
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->sends[0].pan);
    volume = Track(0)->sends[0].volume;
    Receive(0, {0xb0, 0x10, 0x01});
    EXPECT_GT(Track(0)->sends[0].volume, volume);
}

TEST_F(Surface, FlipStaysOnWhenTheModeChanges)
{
    StartOneUnit();
    AddSend(0, 20, 0.5);
    Track(20)->isSelected = true;
    Button(0, 0x5d);
    Button(0, 0x5b);
    EXPECT_EQ(1, LastValue(TakeOutput(0), 0x90, 0x5d));
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->sends[0].pan);
    Button(0, 0x5b);
    EXPECT_EQ(1, LastValue(TakeOutput(0), 0x90, 0x5d));
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->pan);
}

TEST_F(Surface, SendsFollowTheSelectedTrack)
{
    StartOneUnit();
    AddSend(0, 1, 0.001);
    AddSend(0, 2, pow(10., 12. / 20.));
    Track(1)->isSelected = true;
    Button(0, 0x29);
    TakeOutput(0);
    Button(0, 0x1a); // selects track 3
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 0));
}

TEST_F(Surface, MuteInSendsModeSwitchesTheSend)
{
    StartOneUnit();
    Track(20)->isSelected = true;
    Button(0, 0x29);
    Button(0, 0x10);
    ASSERT_EQ(1u, Track(0)->sends.size());
    EXPECT_EQ(GetFakeTrack(20), Track(0)->sends[0].target);
    EXPECT_FALSE(Track(0)->sends[0].isMuted);
    Button(0, 0x10);
    EXPECT_EQ(1u, Track(0)->sends.size());
    EXPECT_TRUE(Track(0)->sends[0].isMuted);
    EXPECT_FALSE(Track(0)->isMuted);
}

TEST_F(Surface, MuteInSendsModeNeedsATarget)
{
    StartOneUnit();
    Button(0, 0x29);
    Button(0, 0x10);
    EXPECT_EQ(0, Track(0)->hardwareOutputCount);
    Track(0)->isSelected = true;
    Button(0, 0x10);
    EXPECT_EQ(0u, Track(0)->sends.size()) << "a track can't send to itself";
}

TEST_F(Surface, SplitPutsSendsOnTheLastUnitOnly)
{
    StartTwoUnits();
    AddSend(0, 20, 0.5);
    Track(20)->isSelected = true;
    Button(0, 0x29);
    Fader(1, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->sends[0].volume, 1e-6);
    EXPECT_EQ(1., Track(0)->volume);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6);

    Button(0, 0x29); // ends the split
    Fader(1, 0, 0);
    EXPECT_NEAR(0.001, Track(8)->volume, 1e-6);
}

TEST_F(Surface, FlipInASplitStaysOnItsUnit)
{
    StartTwoUnits();
    AddSend(0, 20, 0.5);
    Track(20)->isSelected = true;
    Button(0, 0x29);
    Button(1, 0x32);
    Fader(1, 0, 0);
    EXPECT_EQ(1., Track(0)->sends[0].pan);
    EXPECT_EQ(0.5, Track(0)->sends[0].volume);
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6);

    Button(1, 0x32);
    Fader(1, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->sends[0].volume, 1e-6);
    Button(0, 0x32);
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->pan);
}

TEST_F(Surface, SplitKeepsTheConfigurationAndTheDeviceNumbers)
{
    StartTwoUnits();
    Button(0, 0x29);
    EXPECT_STREQ("8 9 1 1 0 400", units[1]->GetConfigString());
    EXPECT_EQ(2, api.reset(-1));
    EXPECT_EQ(0, api.getDevice(0, 0));
    EXPECT_EQ(1, api.getDevice(1, 0));
}

TEST_F(Surface, DevicesAreNumberedByOffset)
{
    Start({"8 9 1 1 0", "0 9 0 0 0"});
    EXPECT_EQ(0, api.getDevice(0, 0));
    EXPECT_EQ(1, api.getDevice(1, 0));
}

// Plug-in mode

#define PLUGIN 0x2b

// Fader position of a normalized value
static int FaderAt(double value)
{
    return (int)lround(value * 16383.);
}

static HWND GetFakeWindow(int number)
{
    return (HWND)(uintptr_t)number; // NOLINT(performance-no-int-to-ptr): only a handle
}

class PluginMode : public Surface
{
protected:
    // Track 1 is selected and has effects with 20, 3 and 200 parameters.
    static void AddEffects()
    {
        Track(0)->isSelected = true;
        Track(0)->effects = {MakeEffect(20), MakeEffect(3), MakeEffect(200)};
    }

    void StartPluginMode(const char* config = "0 9 0 0 0")
    {
        Start({config}, 20);
        AddEffects();
        Button(0, PLUGIN);
        Wait(1.);
        TakeOutput(0);
    }

    void Wait(double seconds)
    {
        fakeReaper.now += seconds;
        RunUnits();
    }

    void Encoder(int unit, int encoder, int steps)
    {
        Receive(unit, {0xb0, (unsigned char)(0x10 + encoder), (unsigned char)(steps < 0 ? 0x40 - steps : steps)});
    }

    // Everything but the time display, which is repeated all the time
    std::vector<Bytes> TakeStripOutput()
    {
        std::vector<Bytes> messages;
        for (const Bytes& message : TakeOutput(0))
        {
            if (message[0] != 0xb0 || message[1] < 0x40)
            {
                messages.push_back(message);
            }
        }
        return messages;
    }

    void ExpectModeLights(int unit, int track, int send, int plugin)
    {
        std::vector<Bytes> messages = TakeOutput(unit);
        EXPECT_EQ(track, LastValue(messages, 0x90, 0x28));
        EXPECT_EQ(send, LastValue(messages, 0x90, 0x29));
        EXPECT_EQ(send, LastValue(messages, 0x90, 0x5b));
        EXPECT_EQ(plugin, LastValue(messages, 0x90, 0x2b));
        EXPECT_EQ(plugin, LastValue(messages, 0x90, 0x5c));
        EXPECT_EQ(-1, LastValue(messages, 0x90, 0x2a)) << "pan is free for scripts";
    }
};

TEST_F(PluginMode, FadersAndEncodersControlTheParametersOfTheFirstEffect)
{
    StartOneUnit();
    AddEffects();
    const int buttons[] = {0x2b, 0x5c};
    for (int button : buttons)
    {
        SCOPED_TRACE(button);
        Button(0, button);
        EXPECT_EQ(4, GetMode(0));
        Fader(0, 0, FaderAt(0.25));
        Fader(0, 7, FaderAt(1.));
        Encoder(0, 1, 1);
        Encoder(0, 6, -2);
        EXPECT_NEAR(0.25, Value(0, 0, 0), 1e-4);
        EXPECT_EQ(1., Value(0, 0, 7));
        EXPECT_NEAR(0.505, Value(0, 0, 1), 1e-9);
        EXPECT_NEAR(0.49, Value(0, 0, 6), 1e-9);
        EXPECT_EQ(0.5, Value(0, 1, 0)) << "the second effect";

        Button(0, button);
        EXPECT_EQ(1, GetMode(0));
        Fader(0, 0, 0);
        EXPECT_NEAR(0.25, Value(0, 0, 0), 1e-4);
        EXPECT_NEAR(0.001, Track(0)->volume, 1e-6) << "back to the tracks";
        Track(0)->volume = 1.;
        for (FakeParameter& parameter : Track(0)->effects[0].parameters)
        {
            parameter.value = 0.5;
        }
    }
    for (int i = 0; i < 8; i++)
    {
        EXPECT_EQ(1., Track(i)->volume) << i;
        EXPECT_EQ(0., Track(i)->pan) << i;
    }
}

TEST_F(PluginMode, MasterFaderStaysTheMasterVolume)
{
    StartOneUnit();
    AddEffects();
    Button(0, 0x32); // flip, which has no effect in this mode
    Button(0, PLUGIN);
    Fader(0, 8, 0);
    EXPECT_NEAR(0.001, fakeReaper.master.volume, 1e-6);
    EXPECT_EQ(0., fakeReaper.master.pan);
    EXPECT_TRUE(units[0]->GetTouchState(GetMasterTrack(nullptr), 0));
    EXPECT_FALSE(units[0]->GetTouchState(GetMasterTrack(nullptr), 1));
    fakeReaper.now += 1.;
    TakeOutput(0);
    units[0]->SetSurfaceVolume(GetMasterTrack(nullptr), pow(10., 12. / 20.));
    Wait(1.);
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 8));
}

TEST_F(PluginMode, LightsShowEveryModeOfOneUnit)
{
    StartOneUnit();
    AddEffects();

    const struct
    {
        int button;
        int track;
        int send;
        int plugin;
    } presses[] = {
        {0x2b, 0, 0, 1},
        {0x29, 0, 1, 0},
        {0x5c, 0, 0, 1},
        {0x28, 1, 0, 0},
        {0x5b, 0, 1, 0},
        {0x2b, 0, 0, 1},
        {0x5c, 1, 0, 0},
    };

    for (int i = 0; i < 7; i++)
    {
        SCOPED_TRACE(i);
        Button(0, presses[i].button);
        ExpectModeLights(0, presses[i].track, presses[i].send, presses[i].plugin);
    }
}

TEST_F(PluginMode, OnlyTheLastUnitChangesMode)
{
    Start({"0 9 0 0 0", "8 9 1 1 0", "16 9 2 2 0"});
    AddEffects();

    const struct
    {
        int button;
        int mode; // of the last unit
    } presses[] = {
        {0x2b, 4},
        {0x29, 2}, // sends and effects replace each other
        {0x5c, 4},
        {0x5c, 1},
    };

    for (int i = 0; i < 4; i++)
    {
        SCOPED_TRACE(i);
        Button(0, presses[i].button);
        EXPECT_EQ(1, GetMode(0));
        EXPECT_EQ(1, GetMode(1));
        EXPECT_EQ(presses[i].mode, GetMode(2));
        for (int unit = 0; unit < 3; unit++)
        {
            ExpectModeLights(unit, 1, presses[i].mode == 2, presses[i].mode == 4);
        }
    }

    Button(0, PLUGIN);
    Fader(0, 0, 0);
    Fader(1, 0, 0);
    Fader(2, 0, 0);
    EXPECT_NEAR(0.001, Track(0)->volume, 1e-6);
    EXPECT_NEAR(0.001, Track(8)->volume, 1e-6);
    EXPECT_EQ(1., Track(16)->volume);
    EXPECT_EQ(0., Value(0, 0, 0)) << "the first parameter, not the 17th";
    Button(1, 0x18 + 1); // selects a track without effects
    Fader(2, 1, 0);
    EXPECT_EQ(0.5, Value(0, 0, 1));
}

TEST_F(PluginMode, TrackButtonEndsASplit)
{
    StartTwoUnits();
    AddEffects();
    const int buttons[] = {0x29, PLUGIN};
    for (int button : buttons)
    {
        SCOPED_TRACE(button);
        Button(0, button);
        Button(0, 0x28);
        EXPECT_EQ(1, GetMode(1));
        ExpectModeLights(0, 1, 0, 0);
        ExpectModeLights(1, 1, 0, 0);
        Track(8)->volume = 1.;
        Fader(1, 0, 0);
        EXPECT_NEAR(0.001, Track(8)->volume, 1e-6);
    }
}

TEST_F(PluginMode, ButtonsGoToThePagesOfTheParameters)
{
    StartPluginMode();
    Button(0, 0x01);
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(0, 0, 8));
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x00));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x01));
    EXPECT_EQ("P9     ", LastText(messages, 0));

    const int rights[] = {0x2f, 0x55};
    const int lefts[] = {0x2e, 0x54};
    for (int i = 0; i < 2; i++)
    {
        SCOPED_TRACE(i);
        Button(0, 0x01);
        TakeOutput(0);
        Button(0, rights[i]); // to the last page, which has four parameters
        messages = TakeOutput(0);
        EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x02));
        EXPECT_EQ("P17    ", GetStripText(0, 0, 0));
        EXPECT_EQ("       ", GetStripText(0, 0, 4));
        EXPECT_EQ("       ", GetStripText(0, 1, 4));
        EXPECT_EQ(0, LastFader(messages, 4)) << "an unused strip";
        Button(0, rights[i]);
        Button(0, 0x07); // a page that the effect doesn't have
        EXPECT_EQ("P17    ", GetStripText(0, 0, 0));
        EXPECT_EQ(-1, LastValue(TakeOutput(0), 0x90, 0x07));

        Button(0, lefts[i]);
        EXPECT_EQ("P9     ", GetStripText(0, 0, 0));
        Button(0, lefts[i]);
        Button(0, lefts[i]);
        EXPECT_EQ("P1     ", GetStripText(0, 0, 0));
        EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x00));
    }
}

TEST_F(PluginMode, BanksGoOnAfterTheEighthPageWithoutALight)
{
    StartPluginMode();
    Button(0, 0x1a); // the effect with 200 parameters
    Button(0, 0x07);
    TakeOutput(0);
    Button(0, 0x2f);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ("P65    ", LastText(messages, 0));
    for (int button = 0; button < 8; button++)
    {
        EXPECT_GE(0, LastValue(messages, 0x90, button));
    }
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x07));
    Fader(0, 7, 0);
    EXPECT_EQ(0., Value(0, 2, 71));
    Button(0, 0x2e);
    EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x07));
}

TEST_F(PluginMode, TracksGetTheirPageLightBack)
{
    StartOneUnit(40);
    AddEffects();
    Button(0, 0x03);
    Button(0, PLUGIN);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x03));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x00));
    Button(0, 0x01);
    Button(0, PLUGIN);
    messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x01));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x03));
    Fader(0, 0, 0);
    EXPECT_NEAR(0.001, Track(24)->volume, 1e-6) << "the tracks are still on page 4";
}

TEST_F(PluginMode, UnitFollowsChangesInReaper)
{
    StartPluginMode();
    Wait(1.);
    EXPECT_EQ(std::vector<Bytes>(), TakeStripOutput()) << "nothing changed";

    Parameter(0, 0, 1)->value = 1.;
    Wait(0.04);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(11, LastValue(messages, 0xb0, 0x31));
    EXPECT_EQ(0, CountFaderMoves(messages, 1)) << "the motor waits";
    Wait(0.41);
    messages = TakeOutput(0);
    EXPECT_EQ(1, CountFaderMoves(messages, 1));
    EXPECT_EQ(16383, LastFader(messages, 1));
    EXPECT_EQ("1.00   ", GetStripText(0, 1, 1));
    EXPECT_EQ(0, CountFaderMoves(messages, 0)) << "only what changed";
}

TEST_F(PluginMode, ButtonsOnTheUnitMoveTheMotorsAtOnce)
{
    StartOneUnit();
    AddEffects();
    Parameter(0, 0, 0)->value = 0.25;
    Parameter(0, 0, 8)->value = 0.75;
    Parameter(0, 1, 0)->value = 1.;
    Button(0, PLUGIN);
    RunUnits();
    EXPECT_EQ(FaderAt(0.25), LastFader(TakeOutput(0), 0));
    Button(0, 0x01);
    EXPECT_EQ(FaderAt(0.75), LastFader(TakeOutput(0), 0));
    Button(0, 0x19);
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 0));
    Button(0, PLUGIN);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 0));
}

TEST_F(PluginMode, TracksDoNotReachTheStrips)
{
    StartPluginMode();
    MediaTrack* track = GetFakeTrack(1);
    units[0]->SetSurfaceVolume(track, 0.5);
    units[0]->SetSurfacePan(track, 0.5);
    units[0]->SetSurfaceMute(track, true);
    units[0]->SetSurfaceSolo(track, true);
    units[0]->SetSurfaceSelected(track, true);
    units[0]->SetTrackTitle(track, "Vocals");
    Track(1)->peak = 1.;
    Wait(1.);
    EXPECT_EQ(std::vector<Bytes>(), TakeStripOutput());
    EXPECT_EQ("P2     ", GetStripText(0, 0, 1));
    Fader(0, 1, 0);
    EXPECT_FALSE(units[0]->GetTouchState(track, 0));
}

TEST_F(PluginMode, EncodersMoveSteppedParametersByOneStep)
{
    StartPluginMode();
    // As ReaMCULive sees Volume/Pan Smoother, and switches of FabFilter Pro-Q 4
    // and JSFX: the steps are in the units of the plug-in.
    *Parameter(0, 0, 0) = MakeStepped("Pan Law", -6., 6., 0., 0.5);
    *Parameter(0, 0, 1) = MakeStepped("Used", 0., 1., 0.5, 1.);
    *Parameter(0, 0, 2) = MakeStepped("Shape", 0., 1., 0.5, 1. / 9.);
    *Parameter(0, 0, 3) = MakeStepped("Volume", -60., 12., 0., 0.1); // finer than a small step
    *Parameter(0, 0, 4) = MakeStepped("On", 0., 1., 0.5, 0.);        // a switch without a step
    Parameter(0, 0, 4)->isToggle = true;
    Encoder(0, 0, 1);
    EXPECT_NEAR(0.5, Parameter(0, 0, 0)->value, 1e-9);
    Encoder(0, 0, -3);
    EXPECT_NEAR(-1., Parameter(0, 0, 0)->value, 1e-9);
    Encoder(0, 1, 1);
    EXPECT_EQ(1., Parameter(0, 0, 1)->value);
    Encoder(0, 1, 1);
    EXPECT_EQ(1., Parameter(0, 0, 1)->value) << "the end";
    Encoder(0, 1, -1);
    EXPECT_EQ(0., Parameter(0, 0, 1)->value);
    Encoder(0, 2, 2);
    EXPECT_NEAR(2. / 9., Parameter(0, 0, 2)->value, 1e-9);
    Encoder(0, 3, 1);
    EXPECT_NEAR(0.12, Parameter(0, 0, 3)->value, 1e-9);
    Encoder(0, 4, 1);
    EXPECT_EQ(1., Parameter(0, 0, 4)->value);
}

TEST_F(PluginMode, EncodersReachBothSidesOfASwitchWithoutReportedSteps)
{
    StartPluginMode();
    *Parameter(0, 0, 0) = MakeSwitch("Bypass");
    for (int i = 0; i < 10; i++)
    {
        Encoder(0, 0, 9);
    }
    EXPECT_EQ(0., Value(0, 0, 0));
    Encoder(0, 0, 12);
    EXPECT_EQ(1., Value(0, 0, 0));
    Parameter(0, 0, 0)->value = 0.; // changed in REAPER
    Encoder(0, 0, 20);
    EXPECT_EQ(0., Value(0, 0, 0)) << "starts from the new value";
}

TEST_F(PluginMode, AnUpdateLooksForTheEffectOnlyAFewTimes)
{
    StartPluginMode();
    fakeReaper.calls = {};
    Wait(1.); // all strips, values and names
    EXPECT_LE(fakeReaper.calls.effectGuid, 4) << "of the shown effect, which is the first one";
}

TEST_F(PluginMode, MotorsGoToTheValueThatAPluginRoundsTo)
{
    StartPluginMode();
    *Parameter(0, 0, 0) = MakeSwitch("Bypass");
    for (int i = 1; i <= 7; i++)
    {
        fakeReaper.now -= 0.9; // ten times a second, as by hand
        Fader(0, 0, FaderAt(i / 10.));
        EXPECT_EQ(FaderAt(i / 10.), LastFader(TakeOutput(0), 0)) << "does not pull against the hand";
    }
    EXPECT_EQ(1., Value(0, 0, 0));
    Wait(0.3);
    Wait(0.5);
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 0));
}

TEST_F(PluginMode, WithoutADelayMotorsDoNotPullAgainstAHand)
{
    StartPluginMode("0 9 0 0 0 0");
    *Parameter(0, 0, 0) = MakeSwitch("Bypass");
    Fader(0, 0, FaderAt(0.3));
    fakeReaper.now += 0.04;
    RunUnits();
    EXPECT_EQ(FaderAt(0.3), LastFader(TakeOutput(0), 0));
    Wait(0.3);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 0));

    Button(0, 0x69, PRESS);
    *Parameter(0, 0, 1) = MakeSwitch("Delta");
    Fader(0, 1, FaderAt(0.3));
    Wait(5.);
    EXPECT_EQ(FaderAt(0.3), LastFader(TakeOutput(0), 1));
    Button(0, 0x69, RELEASE);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 1));
}

TEST_F(PluginMode, TouchModeIgnoresAndRestoresUntouchedFaders)
{
    StartPluginMode("0 9 0 0 1");
    Fader(0, 0, 0);
    EXPECT_EQ(0.5, Value(0, 0, 0));
    TakeOutput(0);
    Wait(1.);
    Wait(0.1);
    EXPECT_EQ(8192, LastFader(TakeOutput(0), 0));
}

TEST_F(PluginMode, UnusedFadersGoBackDown)
{
    StartPluginMode();
    Button(0, 0x19); // the effect with three parameters
    Wait(1.);
    TakeOutput(0);
    Fader(0, 5, 8000);
    Wait(1.);
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 5));
}

TEST_F(PluginMode, WithoutMotorsAFaderHasToReachTheParameter)
{
    StartPluginMode(NO_MOTORS);
    EXPECT_EQ("0.50 ?", GetFaderText(0, 0));
    Fader(0, 0, FaderAt(0.2));
    Fader(0, 0, FaderAt(0.3));
    EXPECT_EQ(0.5, Value(0, 0, 0));
    EXPECT_EQ("0.50 ^", GetFaderText(0, 0));
    Fader(0, 0, FaderAt(0.6));
    EXPECT_NEAR(0.6, Value(0, 0, 0), 1e-4);
    EXPECT_EQ("0.60", GetFaderText(0, 0));

    Button(0, 0x01);
    Fader(0, 0, FaderAt(0.7));
    EXPECT_EQ(0.5, Value(0, 0, 8)) << "another page";
    EXPECT_EQ("0.50 v", GetFaderText(0, 0));
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(4, CountAllFaderMoves(messages)) << "only the user's own moves";
}

TEST_F(PluginMode, WithoutMotorsAFaderKeepsASwitchThatItMoves)
{
    StartPluginMode(NO_MOTORS);
    *Parameter(0, 0, 0) = MakeSwitch("Bypass");
    for (int i = 0; i <= 6; i++)
    {
        Fader(0, 0, FaderAt(i / 10.));
    }
    EXPECT_EQ(1., Value(0, 0, 0)) << "the value stayed at 0 until the middle";
    EXPECT_EQ("1.00", GetFaderText(0, 0));

    Parameter(0, 0, 0)->value = 0.; // changed in REAPER
    EXPECT_EQ("0.00 v", GetFaderText(0, 0));
    Fader(0, 0, FaderAt(0.7));
    EXPECT_EQ(0., Value(0, 0, 0));
    Fader(0, 0, 0);

    // the same position and value on another effect
    Fader(0, 0, FaderAt(0.3));
    *Parameter(0, 1, 0) = MakeSwitch("Bypass");
    Button(0, 0x19);
    Fader(0, 0, FaderAt(0.6));
    EXPECT_EQ(0., Value(0, 1, 0));
}

TEST_F(PluginMode, SelectAndEncoderButtonsChooseTheEffect)
{
    StartPluginMode();
    const int selects[] = {0x18, 0x20}; // also pushing a V-Pot
    for (int select : selects)
    {
        SCOPED_TRACE(select);
        Button(0, 0x18);
        Button(0, 0x01); // page 2
        TakeOutput(0);
        Button(0, select + 2);
        std::vector<Bytes> messages = TakeOutput(0);
        EXPECT_EQ(0, LastValue(messages, 0x90, 0x18));
        EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x1a));
        EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x00)) << "its first page";
        Fader(0, 0, 0);
        EXPECT_EQ(0., Value(0, 2, 0));
        Parameter(0, 2, 0)->value = 0.5;

        Button(0, 0x01);
        Button(0, select + 2); // already shown
        EXPECT_EQ("P9     ", GetStripText(0, 0, 0)) << "the page stays";
        Button(0, select + 5); // there is no such effect
        EXPECT_EQ("P9     ", GetStripText(0, 0, 0));
    }
    EXPECT_TRUE(Track(0)->isSelected);
    EXPECT_FALSE(Track(2)->isSelected);
}

TEST_F(PluginMode, MuteTurnsAnEffectOffAndLightsItsButton)
{
    StartPluginMode();
    Button(0, 0x11);
    EXPECT_FALSE(Track(0)->effects[1].isEnabled);
    EXPECT_TRUE(Track(0)->effects[0].isEnabled);
    EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x11));
    Button(0, 0x11);
    EXPECT_TRUE(Track(0)->effects[1].isEnabled);
    EXPECT_EQ(0, LastValue(TakeOutput(0), 0x90, 0x11));

    Track(0)->effects[2].isEnabled = false; // in REAPER
    Wait(0.04);
    EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x12));
    Button(0, 0x15); // there is no such effect
    for (int i = 0; i < 8; i++)
    {
        EXPECT_FALSE(Track(i)->isMuted);
    }
}

TEST_F(PluginMode, ChannelButtonsSelectTheNextOrPreviousTrack)
{
    StartPluginMode();
    Track(1)->effects = {MakeEffect(8)};
    Button(0, 0x01);
    Button(0, 0x31);
    EXPECT_FALSE(Track(0)->isSelected);
    EXPECT_TRUE(Track(1)->isSelected);
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(1, 0, 0)) << "its first effect and page";
    Button(0, 0x30);
    EXPECT_TRUE(Track(0)->isSelected);
    Button(0, 0x30);
    EXPECT_TRUE(Track(0)->isSelected) << "the first track";

    Track(0)->isSelected = false;
    Track(19)->isSelected = true;
    Button(0, 0x31);
    EXPECT_TRUE(Track(19)->isSelected) << "the last track";
    Track(19)->isSelected = false;
    Button(0, 0x30);
    EXPECT_EQ(nullptr, GetSelectedTrack(nullptr, 0));
    Button(0, 0x31);
    EXPECT_TRUE(Track(0)->isSelected) << "nothing was selected";
}

TEST_F(PluginMode, SoloAndFlipDoNothing)
{
    StartPluginMode();
    Button(0, 0x08);
    Button(0, 0x32);
    Button(0, 0x5d);
    Button(0, 0x32);
    EXPECT_FALSE(Track(0)->isSoloed);
    EXPECT_FALSE(IsFlipped(0));
    Wait(1.);
    EXPECT_EQ(std::vector<Bytes>(), TakeStripOutput());
    Button(0, PLUGIN);
    EXPECT_FALSE(IsFlipped(0));
}

TEST_F(PluginMode, FlipComesBackWithTheTracks)
{
    StartOneUnit();
    AddEffects();
    Button(0, 0x32);
    Button(0, PLUGIN);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x32));
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x5d));
    EXPECT_FALSE(IsFlipped(0));
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(0, 0, 0));
    TakeOutput(0);
    Button(0, PLUGIN);
    messages = TakeOutput(0);
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x32));
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x5d));
    EXPECT_TRUE(IsFlipped(0));
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->pan);
}

TEST_F(PluginMode, WithoutATrackOrAnEffectTheUnitIsBlank)
{
    StartOneUnit(4);
    Button(0, PLUGIN); // no track is selected
    for (int i = 0; i < 2; i++)
    {
        SCOPED_TRACE(i);
        Wait(1.);
        std::vector<Bytes> messages = TakeOutput(0);
        if (i == 0)
        {
            for (int strip = 0; strip < 8; strip++)
            {
                EXPECT_EQ(0, LastFader(messages, strip));
                EXPECT_EQ(0, LastValue(messages, 0x90, 0x08 + strip));
                EXPECT_EQ(0, LastValue(messages, 0x90, 0x10 + strip));
                EXPECT_EQ(0, LastValue(messages, 0x90, 0x18 + strip));
            }
        }
        EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
        EXPECT_EQ("", GetFaderText(0, 0));
        Fader(0, 0, 0);
        Encoder(0, 0, 1);
        const int buttons[] = {0x01, 0x08, 0x10, 0x18, 0x20, 0x2e, 0x2f};
        for (int button : buttons)
        {
            Button(0, button);
        }
        EXPECT_EQ(1., Track(0)->volume);
        EXPECT_EQ(0., Track(0)->pan);
        EXPECT_FALSE(Track(0)->isMuted);
        EXPECT_FALSE(Track(0)->isSoloed);
        Track(1)->isSelected = true; // has no effects
    }
    Track(1)->effects = {MakeEffect(8)};
    Wait(1.);
    EXPECT_EQ("P1     ", GetStripText(0, 0, 0)) << "an effect that is added is shown";
}

TEST_F(PluginMode, EffectIsFollowedWhenItMovesInTheChain)
{
    StartPluginMode();
    Button(0, 0x19);
    TakeOutput(0);
    std::vector<FakeEffect>& effects = Track(0)->effects;
    std::swap(effects[1], effects[2]);
    Fader(0, 0, 0); // before the unit has seen the change
    EXPECT_EQ(0., Value(0, 2, 0));
    EXPECT_EQ(0.5, Value(0, 1, 0));
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x19));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x1a));
    effects.insert(effects.begin(), MakeEffect(8));
    Fader(0, 1, 0);
    EXPECT_EQ(0., Value(0, 3, 1));
}

TEST_F(PluginMode, FirstEffectIsShownWhenTheShownOneIsRemoved)
{
    StartPluginMode();
    Button(0, 0x1a);
    Button(0, 0x05);
    std::vector<FakeEffect>& effects = Track(0)->effects;
    effects.pop_back();
    EXPECT_EQ("", GetFaderText(0, 0)) << "before the next RunUnits()";
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(0, 0, 0));
    EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x00));

    effects[0] = MakeEffect(8); // replaced
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(0, 0, 0));
    effects.clear();
    Wait(1.);
    EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
}

TEST_F(PluginMode, OfflineEffectsAreBlankAndUntouched)
{
    StartPluginMode();
    Button(0, 0x01);
    FakeEffect* effect = &Track(0)->effects[0];
    effect->isOffline = true;
    Wait(1.);
    EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
    Fader(0, 0, 16383);
    Encoder(0, 0, 63);
    EXPECT_TRUE(effect->isEnabled);
    effect->isOffline = false;
    Wait(1.);
    EXPECT_EQ("P9     ", GetStripText(0, 0, 0)) << "the page is still there";
}

TEST_F(PluginMode, DeletedTrackIsNotUsed)
{
    StartPluginMode();
    Button(0, 0x68, PRESS);
    Fader(0, 0, 1000);
    fakeReaper.tracks.erase(fakeReaper.tracks.begin());
    EXPECT_EQ("", GetFaderText(0, 0)) << "before the next RunUnits()";
    Encoder(0, 0, 1);
    Button(0, 0x68, RELEASE);
    Wait(1.);
    EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
}

TEST_F(PluginMode, EffectsOnTheMasterTrack)
{
    StartPluginMode();
    fakeReaper.master.effects = {MakeEffect(8)};
    fakeReaper.master.isSelected = true; // together with track 1
    Fader(0, 0, 0);
    EXPECT_EQ(0., GetNormalized(fakeReaper.master.effects[0].parameters[0]));
    EXPECT_EQ(0.5, Value(0, 0, 0));
    Button(0, 0x30);
    EXPECT_TRUE(fakeReaper.master.isSelected) << "there is nothing before it";
    Button(0, 0x31);
    EXPECT_FALSE(fakeReaper.master.isSelected);
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(0, 0, 0));
}

TEST_F(PluginMode, ReaperHearsWhenAParameterIsReleased)
{
    // REAPER keeps the value until then, also against automation.
    StartPluginMode();
    Fader(0, 0, 0); // without a touch sensor
    Wait(2.9);
    EXPECT_TRUE(Parameter(0, 0, 0)->isHeld);
    Wait(0.2);
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);

    Encoder(0, 1, 1);
    Wait(2.);
    Encoder(0, 1, 1);
    Wait(2.9);
    EXPECT_TRUE(Parameter(0, 0, 1)->isHeld);
    Wait(0.2);
    EXPECT_FALSE(Parameter(0, 0, 1)->isHeld);

    Button(0, 0x6a, PRESS);
    EXPECT_FALSE(Parameter(0, 0, 2)->isHeld) << "not moved yet";
    Fader(0, 2, 0);
    Wait(60.);
    EXPECT_TRUE(Parameter(0, 0, 2)->isHeld) << "a finger is still on the fader";
    Button(0, 0x6a, RELEASE);
    EXPECT_FALSE(Parameter(0, 0, 2)->isHeld);
}

TEST_F(PluginMode, AParameterIsHeldWhileItsFaderOrEncoderIsTouched)
{
    StartPluginMode();
    Encoder(0, 0, 1);
    Button(0, 0x68, PRESS);
    Fader(0, 0, 0);
    Wait(5.);
    EXPECT_TRUE(Parameter(0, 0, 0)->isHeld) << "a finger is still on the fader";
    Encoder(0, 0, 1);
    Button(0, 0x68, RELEASE);
    EXPECT_TRUE(Parameter(0, 0, 0)->isHeld) << "the V-Pot was just moved";
    Wait(3.);
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
}

TEST_F(PluginMode, NothingIsLeftBehindWhenTheSurfaceIsCreatedAgain)
{
    // as when a setting changes
    StartPluginMode("0 9 0 0 16");
    Fader(0, 0, 0);
    fakeReaper.surfaces.clear();
    delete units[0];
    units.clear();
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
    EXPECT_FALSE(Track(0)->effects[0].window);
}

TEST_F(PluginMode, NothingIsLeftBehindInAnotherProject)
{
    StartPluginMode("0 9 0 0 16");
    Fader(0, 0, 0);
    fakeReaper.project = 2; // another tab
    Wait(1.);
    EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
    EXPECT_FALSE(Track(0)->effects[0].window);
    fakeReaper.project = 1;
    Wait(1.);
    EXPECT_EQ("P1     ", GetStripText(0, 0, 0));
}

TEST_F(PluginMode, WaitingMotorsForgetTheTracks)
{
    StartOneUnit();
    AddEffects();
    fakeReaper.now += 1.;
    RunUnits();
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.001); // the motor waits
    fakeReaper.pendingInput[0].push_back({0x90, PLUGIN, PRESS});
    fakeReaper.now += 0.01; // too early for the next update of the surface
    RunUnits();
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 0));
    Wait(0.04);
    EXPECT_EQ(8192, LastFader(TakeOutput(0), 0));
}

TEST_F(PluginMode, NoParameterStaysHeldWhenTheStripsChange)
{
    StartPluginMode();
    Button(0, 0x68, PRESS);
    const int buttons[] = {0x19, PLUGIN, 0x31}; // another effect, mode and track
    for (int button : buttons)
    {
        SCOPED_TRACE(button);
        Fader(0, 0, 0);
        Encoder(0, 1, 1);
        ASSERT_TRUE(Parameter(0, 0, 0)->isHeld);
        ASSERT_TRUE(Parameter(0, 0, 1)->isHeld);
        Button(0, button);
        EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
        EXPECT_FALSE(Parameter(0, 0, 1)->isHeld);
        if (button == PLUGIN)
        {
            Button(0, PLUGIN);
        }
        Button(0, 0x18);
    }

    Button(0, 0x30);
    Fader(0, 0, 0);
    api.setDefault(0, false);
    RunUnits();
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
    api.setDefault(0, true);
    RunUnits();

    Fader(0, 0, 0);
    Button(0, 0x01);
    Fader(0, 0, 0); // the same fader moves a parameter of another page
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
    EXPECT_TRUE(Parameter(0, 0, 8)->isHeld);
}

TEST_F(PluginMode, WindowOfTheEffectOpensWithTheSetting)
{
    StartPluginMode("0 9 0 0 16");
    EXPECT_STREQ("0 9 0 0 16 400", units[0]->GetConfigString());
    std::vector<FakeEffect>& effects = Track(0)->effects;
    EXPECT_TRUE(effects[0].window);
    Button(0, 0x19);
    EXPECT_FALSE(effects[0].window);
    EXPECT_TRUE(effects[1].window);
    std::swap(effects[1], effects[2]);
    Track(1)->effects = {MakeEffect(8)};
    Button(0, 0x31);
    EXPECT_FALSE(effects[2].window);
    EXPECT_TRUE(Track(1)->effects[0].window);
    Button(0, PLUGIN);
    RunUnits();
    EXPECT_FALSE(Track(1)->effects[0].window);
    Wait(1.);
    EXPECT_FALSE(Track(1)->effects[0].window);
}

TEST_F(PluginMode, WindowsThatTheUserOpenedStayOpen)
{
    Start({"0 9 0 0 144"}); // the chain window doesn't follow the unit
    AddEffects();
    std::vector<FakeEffect>& effects = Track(0)->effects;
    effects[0].window = GetFakeWindow(100);
    effects[1].isInOpenChain = true;
    Button(0, PLUGIN);
    Button(0, 0x19);
    EXPECT_TRUE(effects[0].window);
    EXPECT_FALSE(effects[1].window) << "its window is the open chain";
    Button(0, 0x1a);
    EXPECT_TRUE(effects[2].window);
    effects[2].window = nullptr; // the user closes it, and opens it again
    Wait(1.);
    EXPECT_FALSE(effects[2].window) << "stays closed";
    effects[2].window = GetFakeWindow(101);
    Button(0, PLUGIN);
    RunUnits();
    EXPECT_TRUE(effects[0].window);
    EXPECT_TRUE(effects[2].window);
    EXPECT_TRUE(effects[1].isInOpenChain);
}

TEST_F(PluginMode, WithoutTheSettingNoWindowOpensOrCloses)
{
    StartPluginMode();
    std::vector<FakeEffect>& effects = Track(0)->effects;
    effects[0].window = GetFakeWindow(100);
    Button(0, 0x19);
    Button(0, PLUGIN);
    RunUnits();
    EXPECT_EQ(0, fakeReaper.windowCount);
    EXPECT_TRUE(effects[0].window);
}

TEST_F(PluginMode, DisplayShowsTheNamesAndValues)
{
    StartWithoutOutput();
    AddEffects();
    // Page 1 of FabFilter Pro-Q 4, whose names all start with the same words
    const char* names[] = {"Used", "Enabled", "Frequency", "Gain", "Q", "Shape", "Slope", "Stereo Placement"};
    for (int i = 0; i < 8; i++)
    {
        Parameter(0, 0, i)->name = std::string("Band 1 ") + names[i];
    }
    Parameter(0, 0, 2)->value = 1000.;
    Parameter(0, 0, 2)->maximum = 20000.;
    Parameter(0, 0, 2)->unit = " Hz";
    Parameter(0, 0, 3)->unit = " \xc2\xb0";
    Button(0, PLUGIN);
    RunUnits();
    EXPECT_EQ("Used   Enable Freque Gain   Q      Shape  Slope  Stereo ", GetDisplay(0).substr(0, 56));
    EXPECT_EQ("0.50   0.50   1000.0 0.50 ? ", GetDisplay(0).substr(56, 28));
    EXPECT_EQ("1000.0", GetFaderText(0, 2));

    Parameter(0, 0, 0)->name = "Band 2";
    Wait(0.3);
    EXPECT_EQ("2      1 Enab ", GetDisplay(0).substr(0, 14)) << "every name keeps a word";
    for (int i = 0; i < 8; i++)
    {
        Parameter(0, 0, i)->name = "Mix " + std::to_string(i + 1);
    }
    Wait(0.3);
    EXPECT_EQ("Mix 1  Mix 2  ", GetDisplay(0).substr(0, 14)) << "short names stay whole";
    api.setDisplay(0, 0, "Hello", 7);
    Wait(0.3);
    EXPECT_EQ("Hello  ", GetStripText(0, 0, 0)) << "a script's text stays until the name changes";
}

TEST_F(PluginMode, LongValuesWithAMarkAreNotMisleading)
{
    StartPluginMode(NO_MOTORS);
    FakeParameter* parameter = Parameter(0, 0, 0);
    parameter->minimum = -1e6;
    parameter->maximum = 1e6;

    const struct
    {
        double value;
        const char* text;
    } cases[] = {
        {  78.83,  "78.83?"},
        {1000.04,  "1000 ?"},
        {  10671,  "10671?"},
        { 123456, "123456?"},
    };

    for (int i = 0; i < 4; i++)
    {
        parameter->value = cases[i].value;
        EXPECT_EQ(cases[i].text, GetFaderText(0, 0));
    }
}

TEST_F(PluginMode, DisabledDefaultsLeaveTheEffectAlone)
{
    StartPluginMode("0 9 0 0 16");
    api.setDefault(0, false);
    Wait(1.);
    TakeOutput(0);
    EXPECT_EQ(0, GetMode(0));
    EXPECT_FALSE(Track(0)->effects[0].window) << "a script has the unit now";
    Fader(0, 0, 100);
    Encoder(0, 1, 1);
    const int buttons[] = {0x01, 0x10, 0x19, 0x31, PLUGIN};
    for (int button : buttons)
    {
        Button(0, button);
    }
    EXPECT_EQ(0.5, Value(0, 0, 0));
    EXPECT_EQ(0.5, Value(0, 0, 1));
    EXPECT_TRUE(Track(0)->effects[0].isEnabled);
    EXPECT_TRUE(Track(0)->isSelected);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1u, messages.size()) << "the user's own move";

    api.setDisplay(0, 0, "Hello", 112);
    api.setButtonValue(0, 0x18, 0);
    TakeOutput(0);
    api.setDefault(0, true);
    RunUnits();
    Wait(1.);
    messages = TakeOutput(0);
    EXPECT_EQ(4, GetMode(0));
    EXPECT_EQ("P1     ", GetStripText(0, 0, 0));
    EXPECT_EQ("0.50   ", GetStripText(0, 1, 0));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x18));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x00));
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x2b));
}

TEST_F(PluginMode, ScriptsCanReplaceEveryButton)
{
    StartPluginMode();
    const int buttons[] = {0x00, 0x08, 0x10, 0x18, 0x20, 0x2b, 0x2e, 0x31, 0x32, 0x54, 0x5c, 0x5d};
    for (int button : buttons)
    {
        SCOPED_TRACE(button);
        api.map(0, button, 40340, false);
        Button(0, button);
        EXPECT_EQ(std::vector<int>{40340}, fakeReaper.commands);
        api.map(0, button, 0, false);
        api.setButtonPassthrough(0, button, true);
        Button(0, button);
        EXPECT_EQ(
            (std::vector<Bytes>{
                {0xbf, (unsigned char)button, 0}
        }),
            fakeReaper.actionEvents
        );
        fakeReaper.commands.clear();
        fakeReaper.actionEvents.clear();
    }
    EXPECT_EQ(4, GetMode(0));
    EXPECT_TRUE(Track(0)->effects[0].isEnabled);
    EXPECT_TRUE(Track(0)->isSelected);

    api.map(0, 0x40, 0x11, true); // a button acts as Mute 2
    Button(0, 0x40);
    EXPECT_FALSE(Track(0)->effects[1].isEnabled);
}

TEST_F(PluginMode, ResetUnitsShowTheEffectAgain)
{
    StartPluginMode();
    Track(0)->effects[1].isEnabled = false;
    Button(0, 0x01);
    TakeOutput(0);
    Receive(0, {0xf0, 0x00, 0x00, 0x66, 0x14, 0x01, 0x58, 0xf7});
    Wait(0.04);
    Wait(1.);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ("P9     ", LastText(messages, 0));
    EXPECT_EQ("0.50   ", LastText(messages, 56));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x18));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x11));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x01)) << "the page";
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x2b));
    EXPECT_EQ(6, LastValue(messages, 0xb0, 0x30));
    EXPECT_EQ(8192, LastFader(messages, 0));
}

// Parameters that a script puts on other V-Pots and faders in plug-in mode

#define FADER         0
#define ENCODER       1
#define COMPRESSOR    "C:\\Program Files\\REAPER (x64)\\Plugins\\FX\\reacomp.dll<1919247213"
#define JS_COMPRESSOR "sstillwell/1175"

class MappingMode : public PluginMode
{
protected:
    // Track 1 is selected and has two compressors with 20 parameters, and between them
    // a JSFX with 9. Track 2 has a third compressor.
    static void AddCompressors()
    {
        Track(0)->isSelected = true;
        Track(0)->effects = {MakeEffect(20), MakeEffect(9), MakeEffect(20)};
        Track(1)->effects = {MakeEffect(20)};
        Track(0)->effects[0].identifier = COMPRESSOR;
        Track(0)->effects[1].identifier = JS_COMPRESSOR;
        Track(0)->effects[2].identifier = COMPRESSOR;
        Track(1)->effects[0].identifier = COMPRESSOR;
    }

    void StartMappingMode(const char* config = "0 9 0 0 0")
    {
        Start({config}, 20);
        AddCompressors();
        Button(0, PLUGIN);
        Wait(1.);
        TakeOutput(0);
    }
};

TEST_F(MappingMode, ScriptsReadTheMappingsThatTheySet)
{
    ResetFakeReaper(0); // no unit is needed
    api = ImportApi();
    EXPECT_EQ(-1, api.getFxMapping(COMPRESSOR, FADER, 0));
    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, FADER, 0, 4));
    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, ENCODER, 63, 0));
    EXPECT_TRUE(api.setFxMapping(JS_COMPRESSOR, FADER, 0, 5));
    RestartFakeReaper();
    EXPECT_EQ(4, api.getFxMapping(COMPRESSOR, FADER, 0));
    EXPECT_EQ(-1, api.getFxMapping(COMPRESSOR, ENCODER, 0));
    EXPECT_EQ(0, api.getFxMapping(COMPRESSOR, ENCODER, 63));
    EXPECT_EQ(5, api.getFxMapping(JS_COMPRESSOR, FADER, 0));

    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, FADER, 0, -1));
    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, FADER, 1, -1)) << "it was not mapped";
    EXPECT_EQ(-1, api.getFxMapping(COMPRESSOR, FADER, 0));
    EXPECT_EQ(0, api.getFxMapping(COMPRESSOR, ENCODER, 63));
    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, ENCODER, 63, -1));
    EXPECT_EQ(1u, fakeReaper.savedState.size()) << "only the other plug-in is left";
}

TEST_F(MappingMode, ReadingAndRepeatingAMappingIsCheap)
{
    ResetFakeReaper(0);
    api = ImportApi();
    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, FADER, 0, 4));
    EXPECT_TRUE(api.setFxMapping(JS_COMPRESSOR, FADER, 0, 5));
    fakeReaper.calls = {};
    for (int number = 0; number < 64; number++) // as the mapping window does all the time
    {
        EXPECT_EQ(number == 0 ? 4 : -1, api.getFxMapping(COMPRESSOR, FADER, number));
        EXPECT_EQ(-1, api.getFxMapping(COMPRESSOR, ENCODER, number));
    }
    EXPECT_EQ(1, fakeReaper.calls.readState);
    EXPECT_EQ(5, api.getFxMapping(JS_COMPRESSOR, FADER, 0));

    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, FADER, 0, 4));
    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, FADER, 1, -1));
    EXPECT_EQ(0, fakeReaper.calls.writeState) << "nothing has changed";
    EXPECT_TRUE(api.setFxMapping(COMPRESSOR, FADER, 0, 6));
    EXPECT_EQ(1, fakeReaper.calls.writeState);
    EXPECT_EQ(6, api.getFxMapping(COMPRESSOR, FADER, 0));
}

TEST_F(MappingMode, InvalidArgumentsChangeNothing)
{
    ResetFakeReaper(0);
    api = ImportApi();
    api.setFxMapping(COMPRESSOR, FADER, 0, 4);
    const std::map<std::string, std::string> saved = fakeReaper.savedState;

    const struct
    {
        const char* identifier;
        int control;
        int number;
        int parameter;
    } cases[] = {
        {        "",  0,  0,  1},
        {   nullptr,  0,  0,  1},
        {COMPRESSOR, -1,  0,  1},
        {COMPRESSOR,  2,  0,  1},
        {COMPRESSOR,  0, -1,  1},
        {COMPRESSOR,  0, 64,  1},
        {COMPRESSOR,  0,  0, -2},
    };

    for (int i = 0; i < 7; i++)
    {
        SCOPED_TRACE(i);
        EXPECT_FALSE(api.setFxMapping(cases[i].identifier, cases[i].control, cases[i].number, cases[i].parameter));
        EXPECT_EQ(saved, fakeReaper.savedState);
    }
    for (int i = 0; i < 6; i++) // the last one has only a wrong parameter
    {
        EXPECT_EQ(-1, api.getFxMapping(cases[i].identifier, cases[i].control, cases[i].number)) << i;
    }
}

TEST_F(MappingMode, MappedControlsHaveTheirParametersAndTheOthersTheDefault)
{
    StartOneUnit();
    AddCompressors();
    api.setFxMapping(COMPRESSOR, FADER, 0, 12);
    api.setFxMapping(COMPRESSOR, ENCODER, 1, 13);
    api.setFxMapping(COMPRESSOR, FADER, 8, 14); // the first strip of page 2
    Button(0, PLUGIN);
    Fader(0, 0, 0);
    Encoder(0, 0, 1);
    Fader(0, 1, FaderAt(0.25));
    Encoder(0, 1, 2);
    Wait(1.);
    EXPECT_EQ(0., Value(0, 0, 12));
    EXPECT_NEAR(0.505, Value(0, 0, 0), 1e-9) << "the default of the V-Pot";
    EXPECT_NEAR(0.25, Value(0, 0, 1), 1e-4) << "the default of the fader";
    EXPECT_NEAR(0.51, Value(0, 0, 13), 1e-9);
    EXPECT_EQ("0.00", GetFaderText(0, 0));
    EXPECT_EQ("P1     P14    P3     ", GetDisplay(0).substr(0, 21));
    EXPECT_EQ("0.51   ", GetStripText(0, 1, 1));

    Button(0, 0x01);
    Fader(0, 0, 0);
    Fader(0, 1, 0);
    EXPECT_EQ(0., Value(0, 0, 14));
    EXPECT_EQ(0.5, Value(0, 0, 8));
    EXPECT_EQ(0., Value(0, 0, 9));
}

TEST_F(MappingMode, AChangeReachesTheShownEffect)
{
    StartMappingMode();
    Parameter(0, 0, 12)->value = 1.;
    Parameter(0, 0, 13)->value = 0.;
    api.setFxMapping(COMPRESSOR, FADER, 0, 12);
    api.setFxMapping(COMPRESSOR, ENCODER, 0, 13);
    Wait(0.3);
    Wait(0.41); // the motor waits as for other changes in REAPER
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ("P14    ", LastText(messages, 0));
    EXPECT_EQ("0.00   ", LastText(messages, 56));
    EXPECT_EQ(1, LastValue(messages, 0xb0, 0x30));
    EXPECT_EQ(16383, LastFader(messages, 0));
    EXPECT_EQ(1, CountAllFaderMoves(messages)) << "only the mapped one";

    api.setFxMapping(COMPRESSOR, FADER, 0, -1);
    api.setFxMapping(COMPRESSOR, ENCODER, 0, -1);
    Wait(0.3);
    Wait(0.41);
    messages = TakeOutput(0);
    EXPECT_EQ("P1     ", LastText(messages, 0));
    EXPECT_EQ("0.50   ", LastText(messages, 56));
    EXPECT_EQ(6, LastValue(messages, 0xb0, 0x30));
    EXPECT_EQ(8192, LastFader(messages, 0)) << "the default is back";
}

TEST_F(MappingMode, AMappingIsForEveryInstanceOfOnePlugin)
{
    StartMappingMode();
    api.setFxMapping(COMPRESSOR, ENCODER, 0, 12);
    api.setFxMapping(JS_COMPRESSOR, ENCODER, 0, 6);
    Button(0, 0x1a); // the second compressor
    Encoder(0, 0, 2);
    EXPECT_NEAR(0.51, Value(0, 2, 12), 1e-9);
    Button(0, 0x19);
    Encoder(0, 0, 2);
    EXPECT_NEAR(0.51, Value(0, 1, 6), 1e-9);
    EXPECT_EQ(0.5, Value(0, 1, 0));
    Button(0, 0x31); // the next track
    Encoder(0, 0, 2);
    EXPECT_NEAR(0.51, Value(1, 0, 12), 1e-9);
    EXPECT_EQ(0.5, Value(0, 0, 12)) << "the first compressor";

    Track(2)->effects = {MakeEffect(20)}; // another plug-in, without mappings
    Track(2)->effects[0].identifier = "utility/volume";
    Button(0, 0x31);
    Encoder(0, 0, 2);
    EXPECT_NEAR(0.51, Value(2, 0, 0), 1e-9);
}

TEST_F(MappingMode, AChangeReachesEveryUnit)
{
    StartTwoUnits(20);
    AddCompressors();
    api.setOption(2, 0xff); // all units change their mode
    Button(0, PLUGIN);
    Button(1, 0x1a); // each one shows another instance
    api.setFxMapping(COMPRESSOR, ENCODER, 0, 12);
    Encoder(0, 0, 1);
    Encoder(1, 0, 2);
    EXPECT_NEAR(0.505, Value(0, 0, 12), 1e-9);
    EXPECT_NEAR(0.51, Value(0, 2, 12), 1e-9);
}

TEST_F(MappingMode, MappingsAreThereWhenTheSurfaceIsCreatedAgain)
{
    StartMappingMode();
    api.setFxMapping(COMPRESSOR, ENCODER, 0, 12);
    TearDown();
    RestartFakeReaper();
    units.push_back(ReaMCULive::csurf_mcu_reg.create("MCULIVE", "0 9 0 0 0", nullptr));
    Button(0, PLUGIN);
    Encoder(0, 0, 2);
    EXPECT_NEAR(0.51, Value(0, 0, 12), 1e-9);

    api.setDefault(0, false); // a script takes over for a while
    RunUnits();
    api.setDefault(0, true);
    Encoder(0, 0, 2);
    EXPECT_NEAR(0.52, Value(0, 0, 12), 1e-9);
}

TEST_F(MappingMode, ButtonsReachThePageOfTheHighestMappedNumber)
{
    StartMappingMode();
    Button(0, 0x19); // the JSFX, whose own parameters end on page 2
    api.setFxMapping(JS_COMPRESSOR, FADER, 33, 4);
    api.setFxMapping(JS_COMPRESSOR, ENCODER, 38, 3);
    RunUnits();
    const int rights[] = {0x2f, 0x55};
    const int lefts[] = {0x2e, 0x54};
    for (int i = 0; i < 2; i++)
    {
        SCOPED_TRACE(i);
        Button(0, 0x00);
        for (int k = 0; k < 6; k++)
        {
            Button(0, rights[i]);
        }
        Button(0, 0x05); // page 6, which has nothing
        Wait(1.);
        std::vector<Bytes> messages = TakeOutput(0);
        EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x04));
        EXPECT_EQ(-1, LastValue(messages, 0x90, 0x05));
        EXPECT_EQ(std::string(42, ' ') + "P4            ", GetDisplay(0).substr(0, 56));
        EXPECT_EQ(std::string(42, ' ') + "0.50          ", GetDisplay(0).substr(56));
        EXPECT_EQ("0.50", GetFaderText(0, 1));
        EXPECT_EQ("", GetFaderText(0, 0));

        Button(0, lefts[i]); // to page 4, which is only there to pass
        Wait(1.);
        messages = TakeOutput(0);
        EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x03));
        EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
        EXPECT_EQ(0, LastFader(messages, 1)) << "an unused strip";
    }

    Button(0, 0x04);
    Fader(0, 0, 16383);
    Fader(0, 1, 0);
    Encoder(0, 0, 63);
    Encoder(0, 6, 2);
    for (int i = 0; i < 9; i++)
    {
        EXPECT_NEAR(i == 4 ? 0. : i == 3 ? 0.51 : 0.5, Value(0, 1, i), 1e-9) << i;
    }
}

TEST_F(MappingMode, TheLastPageIsOfTheHighestMappingOrParameter)
{
    StartMappingMode();

    const struct
    {
        int control;
        int number;
        int lastPage; // from 0
    } cases[] = {
        {  FADER, 23, 2}, // the plug-in has 20 parameters
        {  FADER, 24, 3},
        {ENCODER, 31, 3},
        {ENCODER, 32, 4},
        {ENCODER, 63, 7},
    };

    for (int i = 0; i < 5; i++)
    {
        SCOPED_TRACE(i);
        api.setFxMapping(COMPRESSOR, cases[i].control, cases[i].number, 0);
        Button(0, 0x00);
        TakeOutput(0);
        for (int k = 0; k < 10; k++)
        {
            Button(0, 0x2f);
        }
        std::vector<Bytes> messages = TakeOutput(0);
        for (int page = 1; page < 8; page++)
        {
            EXPECT_EQ(
                page == cases[i].lastPage  ? PRESS
                : page < cases[i].lastPage ? 0
                                           : -1,
                LastValue(messages, 0x90, page)
            ) << page;
        }
    }

    Button(0, 0x18 + 1); // no other plug-in gets more pages
    for (int k = 0; k < 10; k++)
    {
        Button(0, 0x2f);
    }
    EXPECT_EQ("P9     ", GetStripText(0, 0, 0));
}

TEST_F(MappingMode, WithoutAnEffectThereIsOnlyOnePage)
{
    StartOneUnit();
    Button(0, PLUGIN);
    TakeOutput(0);
    Button(0, 0x2f);
    Button(0, 0x07);
    EXPECT_EQ(-1, LastValue(TakeOutput(0), 0x90, 0x00)) << "its light stays on";

    AddCompressors();
    api.setFxMapping(COMPRESSOR, FADER, 63, 0);
    RunUnits();
    Button(0, 0x07);
    Track(0)->effects.clear();
    RunUnits();
    TakeOutput(0);
    Button(0, 0x2f);
    Button(0, 0x07);
    EXPECT_EQ(-1, LastValue(TakeOutput(0), 0x90, 0x00));
}

TEST_F(MappingMode, ClearingTheLastMappingLeavesAPageThatIsGone)
{
    StartMappingMode();
    api.setFxMapping(COMPRESSOR, FADER, 32, 5);
    api.setFxMapping(COMPRESSOR, ENCODER, 39, 6);
    Button(0, 0x04);
    api.setFxMapping(COMPRESSOR, FADER, 32, -1);
    Wait(1.);
    EXPECT_EQ("P7     ", GetStripText(0, 0, 7)) << "the page still has the V-Pot";
    TakeOutput(0);

    api.setFxMapping(COMPRESSOR, ENCODER, 39, -1); // moves to another page
    api.setFxMapping(COMPRESSOR, ENCODER, 31, 6);
    Wait(1.);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x04));
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x03));
    EXPECT_EQ("P7     ", GetStripText(0, 0, 7));

    api.setFxMapping(COMPRESSOR, ENCODER, 31, -1);
    Wait(1.);
    messages = TakeOutput(0);
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x02)) << "the last page of the plug-in";
    EXPECT_EQ("P17    ", GetStripText(0, 0, 0));
    Button(0, 0x2e);
    EXPECT_EQ("P9     ", GetStripText(0, 0, 0));
    api.setFxMapping(COMPRESSOR, FADER, 0, 5);
    api.setFxMapping(COMPRESSOR, FADER, 0, -1);
    Wait(1.);
    EXPECT_EQ("P9     ", GetStripText(0, 0, 0)) << "the shown page still exists";
}

TEST_F(MappingMode, AnOfflineEffectKeepsThePageOfAMappedNumber)
{
    StartMappingMode();
    FakeEffect* effect = &Track(0)->effects[0];
    api.setFxMapping(COMPRESSOR, ENCODER, 32, 6);
    RunUnits();
    effect->isOffline = true;
    Button(0, 0x2f); // has nothing to go to, also right after going offline
    Button(0, 0x04);
    effect->isOffline = false;
    Wait(1.);
    EXPECT_EQ("P1     ", GetStripText(0, 0, 0));

    Button(0, 0x04);
    effect->isOffline = true;
    Wait(1.);
    EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
    effect->isOffline = false;
    Wait(1.);
    EXPECT_EQ("P7     ", GetStripText(0, 0, 0)) << "the page is still there";

    effect->isOffline = true;
    Wait(1.);
    api.setFxMapping(COMPRESSOR, ENCODER, 32, -1);
    Wait(1.);
    effect->isOffline = false;
    Wait(1.);
    EXPECT_EQ("P17    ", GetStripText(0, 0, 0)) << "the page is gone";
}

TEST_F(MappingMode, AParameterThatThePluginLostLeavesTheStripBlank)
{
    StartMappingMode();
    Button(0, 0x19); // the JSFX with 9 parameters
    api.setFxMapping(JS_COMPRESSOR, FADER, 0, 8);
    api.setFxMapping(JS_COMPRESSOR, ENCODER, 0, 8);
    api.setFxMapping(JS_COMPRESSOR, FADER, 1, 1000);
    Wait(1.);
    Wait(1.); // the motors go once a value has stayed the same
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ("P9     P2     ", GetDisplay(0).substr(0, 14));
    EXPECT_EQ("0.50", GetFaderText(0, 0));
    EXPECT_EQ("", GetFaderText(0, 1));
    EXPECT_EQ(0, LastFader(messages, 1));

    Track(0)->effects[1].parameters.pop_back(); // such as after an update
    Wait(1.);
    Wait(1.);
    messages = TakeOutput(0);
    EXPECT_EQ("       P2     ", GetDisplay(0).substr(0, 14));
    EXPECT_EQ("       0.50   ", GetDisplay(0).substr(56, 14));
    EXPECT_EQ("", GetFaderText(0, 0));
    EXPECT_EQ(1, LastValue(messages, 0xb0, 0x30)) << "the ring is at its lowest";
    EXPECT_EQ(0, LastFader(messages, 0)) << "goes down, as other unused faders";

    Fader(0, 0, 9000);
    Encoder(0, 0, 5);
    for (int i = 0; i < 8; i++)
    {
        EXPECT_EQ(0.5, Value(0, 1, i)) << i;
    }
    Wait(1.);
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 0)) << "goes back down";
    EXPECT_EQ(8, api.getFxMapping(JS_COMPRESSOR, FADER, 0)) << "the mapping is kept";
}

TEST_F(MappingMode, SharedWordsAreLeftOutAlsoBetweenBlankStrips)
{
    StartMappingMode();
    Parameter(0, 0, 0)->name = "Band 1 Frequency";
    Parameter(0, 0, 1)->name = "Band 1 Gain";
    api.setFxMapping(COMPRESSOR, ENCODER, 33, 0);
    api.setFxMapping(COMPRESSOR, ENCODER, 35, 1);
    RunUnits();
    Button(0, 0x04);
    EXPECT_EQ("Freque ", GetStripText(0, 0, 1));
    EXPECT_EQ("       ", GetStripText(0, 0, 2));
    EXPECT_EQ("Gain   ", GetStripText(0, 0, 3));
}

TEST_F(MappingMode, APageIsLeftWhenThePluginLosesItsParameters)
{
    StartMappingMode();
    Button(0, 0x19); // the JSFX with 9 parameters
    Button(0, 0x01);
    TakeOutput(0);
    Track(0)->effects[1].parameters.pop_back();
    Wait(1.);
    EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x00));
    EXPECT_EQ("P1     ", GetStripText(0, 0, 0));
}

TEST_F(MappingMode, AnEffectThatComesBackOnlineHasItsMapping)
{
    StartOneUnit();
    AddCompressors();
    FakeEffect* effect = &Track(0)->effects[0];
    effect->isOffline = true;
    api.setFxMapping(COMPRESSOR, FADER, 0, 11);
    Button(0, PLUGIN);
    api.setFxMapping(COMPRESSOR, ENCODER, 0, 12);
    Wait(1.);
    EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
    effect->isOffline = false;
    Wait(1.);
    EXPECT_EQ("P13    ", GetStripText(0, 0, 0));
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(0, 0, 11));

    effect->isOffline = true;
    Wait(1.);
    effect->isOffline = false;
    Encoder(0, 0, 2);
    EXPECT_NEAR(0.51, Value(0, 0, 12), 1e-9);

    effect->isOffline = true; // only for a moment, while a script changes a mapping
    api.setFxMapping(COMPRESSOR, ENCODER, 1, 13);
    effect->isOffline = false;
    Encoder(0, 0, 2);
    Encoder(0, 1, 2);
    EXPECT_NEAR(0.52, Value(0, 0, 12), 1e-9);
    EXPECT_NEAR(0.51, Value(0, 0, 13), 1e-9);
}

TEST_F(MappingMode, WithoutMotorsAMappedFaderHasToReachTheParameter)
{
    StartMappingMode(NO_MOTORS);
    Fader(0, 0, FaderAt(0.4));
    Fader(0, 0, FaderAt(0.6)); // is at the default parameter now
    EXPECT_NEAR(0.6, Value(0, 0, 0), 1e-4);
    Parameter(0, 0, 12)->value = 0.8;
    api.setFxMapping(COMPRESSOR, FADER, 0, 12);
    RunUnits();
    EXPECT_EQ("0.80 ^", GetFaderText(0, 0));
    Fader(0, 0, FaderAt(0.7));
    EXPECT_EQ(0.8, Value(0, 0, 12));
    Fader(0, 0, FaderAt(0.9));
    EXPECT_NEAR(0.9, Value(0, 0, 12), 1e-4);
    EXPECT_NEAR(0.6, Value(0, 0, 0), 1e-4);
}

TEST_F(MappingMode, AParameterOnTwoControlsIsReleasedWhenBothAreLetGo)
{
    StartMappingMode();
    api.setFxMapping(COMPRESSOR, FADER, 4, 0); // is on fader 1 too
    Button(0, 0x68, PRESS);
    Button(0, 0x6c, PRESS);
    Fader(0, 0, FaderAt(0.3));
    Fader(0, 4, FaderAt(0.4));
    Button(0, 0x6c, RELEASE);
    EXPECT_TRUE(Parameter(0, 0, 0)->isHeld);
    Button(0, 0x68, RELEASE);
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
}

TEST_F(MappingMode, AParameterOnTwoUnitsIsReleasedWhenBothAreLetGo)
{
    StartTwoUnits(20);
    AddCompressors();
    api.setOption(2, 0xff); // all units change their mode
    Button(0, PLUGIN);
    api.setFxMapping(COMPRESSOR, FADER, 8, 0);
    Button(1, 0x01);
    Button(0, 0x68, PRESS);
    Button(1, 0x68, PRESS);
    Fader(0, 0, FaderAt(0.3));
    Fader(1, 0, FaderAt(0.4));
    Button(0, 0x68, RELEASE);
    EXPECT_TRUE(Parameter(0, 0, 0)->isHeld);
    Button(1, 0x68, RELEASE);
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);

    Button(1, 0x1a); // the same parameter of another instance
    Button(0, 0x68, PRESS);
    Button(1, 0x68, PRESS);
    Fader(1, 0, FaderAt(0.3));
    Fader(0, 0, FaderAt(0.4));
    Button(0, 0x68, RELEASE);
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
}

TEST_F(MappingMode, AParameterIsReleasedWhenItsFaderGetsAnotherOne)
{
    StartMappingMode();
    Button(0, 0x68, PRESS);
    Fader(0, 0, FaderAt(0.3));
    api.setFxMapping(COMPRESSOR, FADER, 0, 12);
    Fader(0, 0, FaderAt(0.4));
    EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
    EXPECT_TRUE(Parameter(0, 0, 12)->isHeld);
    api.setFxMapping(COMPRESSOR, FADER, 0, -1);
    Button(0, 0x68, RELEASE);
    EXPECT_FALSE(Parameter(0, 0, 12)->isHeld);
}

// EQs in plug-in mode

#define EQ            0x2c
#define CONFIG_PRO_Q4 "0 9 0 0 32"
#define CONFIG_REEQ2  "0 9 0 0 64"

class EqMode : public PluginMode
{
protected:
    // Track 1 is selected and has a compressor, a ReaEQ and a Pro-Q 4. Track 2 has a
    // compressor and a ReEQ2, and track 3 has only a compressor. All EQs are installed.
    void StartWithEqs(const char* config = "0 9 0 0 0")
    {
        Start({config}, 20);
        AddEqs();
        TakeOutput(0);
    }

    static void AddEqs()
    {
        FakeEffect compressor = MakeEffect(9);
        Track(0)->isSelected = true;
        Track(0)->effects = {compressor, MakeReaEq(), MakeProQ4()};
        Track(0)->effects[1].guid.Data1 = 501;
        Track(0)->effects[2].guid.Data1 = 502;
        Track(1)->effects = {MakeEffect(9), MakeReEq2()};
        Track(1)->effects[1].guid.Data1 = 503;
        Track(2)->effects = {MakeEffect(9)};
        fakeReaper.installedEffects = {MakeReaEq(), MakeProQ4(), MakeReEq2()};
    }

    void Select(int track)
    {
        SetOnlyTrackSelected(GetFakeTrack(track));
        Wait(1.);
    }

    // A row of the display without the spaces at its end
    std::string GetRow(int row, int device = 0)
    {
        std::string text = GetDisplay(device).substr(row * 56, 56);
        return text.substr(0, text.find_last_not_of(' ') + 1);
    }

    static FakeEffect* ReaEq()
    {
        return &Track(0)->effects[1];
    }

    static double Raw(FakeEffect* effect, const std::string& name)
    {
        return GetParameter(effect, name)->value;
    }
};

TEST_F(EqMode, ButtonsShowTheFirstEqAndGoBack)
{
    const int buttons[] = {EQ, 0x5f};
    for (int button : buttons)
    {
        StartWithEqs();
        std::vector<double> before;
        for (const FakeParameter& parameter : ReaEq()->parameters)
        {
            before.push_back(parameter.value);
        }

        Button(0, button);
        Wait(1.);
        EXPECT_EQ(4, GetMode(0));
        EXPECT_EQ(1, GetEqBand(0));
        EXPECT_EQ("Freq   Gain   BW     Type                        Band 1", GetRow(0));
        EXPECT_EQ("100    0.0    0.80   LoShlf                      On", GetRow(1));
        std::vector<Bytes> messages = TakeOutput(0);
        EXPECT_EQ(1, LastValue(messages, 0x90, 0x2c));
        EXPECT_EQ(1, LastValue(messages, 0x90, 0x5f));
        EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x19)) << "the second effect";
        EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x00)) << "band 1";

        for (int i = 0; i < (int)before.size(); i++)
        {
            EXPECT_EQ(before[i], ReaEq()->parameters[i].value) << i;
        }
        EXPECT_EQ(3u, Track(0)->effects.size());
        EXPECT_EQ(0u, fakeReaper.undoPoints.size());

        Button(0, button);
        EXPECT_EQ(1, GetMode(0));
        EXPECT_EQ(0, GetEqBand(0));
        messages = TakeOutput(0);
        EXPECT_EQ(0, LastValue(messages, 0x90, 0x2c));
        EXPECT_EQ(0, LastValue(messages, 0x90, 0x5f));
        TearDown();
    }
}

TEST_F(EqMode, ButtonInsertsTheEqOfTheSetting)
{
    const char* configs[] = {"0 9 0 0 0", CONFIG_PRO_Q4, CONFIG_REEQ2, "0 9 0 0 96"};
    const std::string names[] = {"ReaEQ", "Pro-Q 4", "ReEQ2", "ReaEQ"};
    for (int i = 0; i < 4; i++)
    {
        StartWithEqs(configs[i]);
        SetOnlyTrackSelected(GetFakeTrack(2));
        Button(0, EQ);
        Wait(1.);
        ASSERT_EQ(2u, Track(2)->effects.size()) << names[i];
        EXPECT_NE(std::string::npos, Track(2)->effects[1].name.find(names[i]));
        EXPECT_EQ(std::vector<std::string>{"Insert EQ"}, fakeReaper.undoPoints);
        EXPECT_EQ("Off", GetRow(1).substr(49)) << "the low cut";
        EXPECT_EQ(1, LastValue(TakeOutput(0), 0x90, 0x2c));
        Button(0, EQ);
        EXPECT_EQ(1, GetMode(0));
        TearDown();
    }
}

TEST_F(EqMode, AMissingEqIsReportedOnTheDisplay)
{
    StartWithEqs(CONFIG_PRO_Q4);
    fakeReaper.installedEffects = {MakeReaEq()};
    SetOnlyTrackSelected(GetFakeTrack(2));
    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ("Pro-Q 4 is not installed", GetRow(0));
    EXPECT_EQ("", GetRow(1));
    EXPECT_EQ(1u, Track(2)->effects.size());
    EXPECT_EQ(-1, GetEqBand(0));
    TakeOutput(0);
    TrackList_UpdateAllExternalSurfaces();
    Wait(1.);
    EXPECT_EQ("Pro-Q 4 is not installed", GetRow(0));

    Select(3);
    EXPECT_EQ("", GetRow(0));
    Select(2);
    EXPECT_EQ("", GetRow(0));
    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ("Pro-Q 4 is not installed", GetRow(0));
    Track(2)->effects.push_back(MakeReEq2());
    Wait(1.);
    EXPECT_EQ("Unused", GetRow(1).substr(49)) << "the EQ is there now";
    EXPECT_EQ("Band 1", GetRow(0).substr(49));
    Track(2)->effects.pop_back();
    Wait(1.);
    Button(0, EQ);
    Button(0, 0x28);
    Wait(1.);
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0)) << "the tracks are back";
}

TEST_F(EqMode, ChangingTracksShowsTheirEqAndInsertsNothing)
{
    StartWithEqs();
    Button(0, EQ);
    Button(0, 0x31); // channel right
    Wait(1.);
    EXPECT_EQ("Band 1", GetRow(0).substr(49));
    EXPECT_EQ("Unused", GetRow(1).substr(49)) << "ReEQ2 on track 2";
    TakeOutput(0);

    Button(0, 0x31);
    Wait(1.);
    EXPECT_EQ("", GetRow(0));
    EXPECT_EQ("", GetRow(1));
    EXPECT_EQ(4, GetMode(0));
    EXPECT_EQ(-1, GetEqBand(0)) << "waits for an EQ";
    EXPECT_EQ(1u, Track(2)->effects.size());
    EXPECT_EQ(0u, fakeReaper.undoPoints.size());
    EXPECT_EQ(0, LastValue(TakeOutput(0), 0x90, 0x2c));
    Fader(0, 0, 100);
    EXPECT_EQ(0.5, Value(2, 0, 0));

    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ(2u, Track(2)->effects.size()) << "the button inserts it";
    EXPECT_EQ(1, GetEqBand(0));
    Select(0);
    EXPECT_EQ("LoShlf ", GetStripText(0, 1, 3)) << "ReaEQ on track 1";
}

TEST_F(EqMode, ATrackWithoutAnEqIsSearchedAgainOnlyAfterAChange)
{
    StartWithEqs();
    FakeEffect eq = Track(0)->effects[1];
    Button(0, EQ);
    Button(0, 0x31);
    Button(0, 0x31); // track 3 has an effect that is no EQ
    Wait(1.);
    ASSERT_EQ(-1, GetEqBand(0));
    fakeReaper.calls = {};
    for (int i = 0; i < 5; i++)
    {
        Fader(0, 0, i);
    }
    EXPECT_EQ(0, fakeReaper.calls.effectIdentifier);

    FakeEffect other = Track(2)->effects[0];
    Track(2)->effects[0] = eq; // replaced, so the number of effects is the same
    units[0]->Extended(CSURF_EXT_SETFXCHANGE, GetFakeTrack(2), nullptr, nullptr);
    Wait(1.);
    EXPECT_EQ(1, GetEqBand(0));

    Track(2)->effects[0] = other;
    Wait(1.);
    ASSERT_EQ(-1, GetEqBand(0));
    Track(2)->effects.push_back(eq);
    Wait(1.);
    EXPECT_EQ(1, GetEqBand(0)) << "REAPER tells nothing about some changes";
}

TEST_F(EqMode, PluginModeStartsWithTheFirstEffectAlsoWhenAnEqWasShown)
{
    StartWithEqs();
    Button(0, PLUGIN);
    EXPECT_EQ(0, GetEqBand(0));
    TakeOutput(0);
    Button(0, 0x19); // select the ReaEQ
    Wait(1.);
    EXPECT_EQ(1, GetEqBand(0)) << "has the layout of an EQ";
    EXPECT_EQ("LoShlf ", GetStripText(0, 1, 3));
    EXPECT_EQ(1, LastValue(TakeOutput(0), 0x90, 0x5f));
    Select(1);
    EXPECT_EQ("P1     ", GetStripText(0, 0, 0)) << "the first effect";
    EXPECT_EQ(0, LastValue(TakeOutput(0), 0x90, 0x5f));

    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ(1, GetEqBand(0)) << "from another effect to the EQ";
    Button(0, 0x18); // select the compressor
    EXPECT_EQ(0, GetEqBand(0));
    Select(0);
    EXPECT_EQ("P1     ", GetStripText(0, 0, 0)) << "the first effect, as another one was chosen";
    Button(0, 0x19);
    Button(0, EQ);
    EXPECT_EQ(1, GetMode(0)) << "back to tracks, however the EQ was reached";
}

TEST_F(EqMode, AnotherEqOnTheTrackStaysWithEqs)
{
    StartWithEqs();
    Button(0, EQ);
    Button(0, 0x1a); // the Pro-Q 4
    Wait(1.);
    EXPECT_EQ("Unused ", GetStripText(0, 1, 7));
    Select(1);
    EXPECT_EQ(1, GetEqBand(0));
    EXPECT_EQ("Unused ", GetStripText(0, 1, 7)) << "the ReEQ2";
}

TEST_F(EqMode, FadersAreTheGainsOfTheBands)
{
    StartWithEqs();
    Button(0, EQ);
    Wait(1.);
    std::vector<Bytes> messages = TakeOutput(0);
    for (int i = 0; i < 8; i++)
    {
        EXPECT_EQ(FaderAt(0.5), LastFader(messages, i)) << "0 dB, also for the cut and unused bands";
    }

    Fader(0, 2, FaderAt(0.75));
    EXPECT_EQ("6.0", GetFaderText(0, 2));
    EXPECT_NEAR(0.4988, Raw(ReaEq(), "Gain-Band 3"), 1e-3) << "a quarter of the amplitude";
    EXPECT_EQ(0.25, Raw(ReaEq(), "Gain-Band 2"));
    Wait(0.1);
    EXPECT_EQ(3, GetEqBand(0)) << "the fader chooses its band";
    EXPECT_EQ("Band 3 ", GetStripText(0, 0, 7));
    EXPECT_EQ("1k     ", GetStripText(0, 1, 0));
    messages = TakeOutput(0);
    EXPECT_EQ(PRESS, LastValue(messages, 0x90, 0x02));
    EXPECT_EQ(0, LastValue(messages, 0x90, 0x00));

    std::vector<double> before;
    for (const FakeParameter& parameter : ReaEq()->parameters)
    {
        before.push_back(parameter.value);
    }
    Fader(0, 4, 100); // the cut
    Fader(0, 5, 200); // an unused band
    EXPECT_EQ("", GetFaderText(0, 4));
    EXPECT_EQ("", GetFaderText(0, 5));
    EXPECT_EQ(3, GetEqBand(0));
    for (int i = 0; i < (int)before.size(); i++)
    {
        EXPECT_EQ(before[i], ReaEq()->parameters[i].value) << i;
    }
    Wait(0.3); // the faders are still
    Wait(1.);  // and so are the values
    messages = TakeOutput(0);
    EXPECT_EQ(FaderAt(0.5), LastFader(messages, 4)) << "goes back";
    EXPECT_EQ(FaderAt(0.5), LastFader(messages, 5)) << "goes back";

    GetParameter(ReaEq(), "Gain-Band 2")->value = 0.0625; // -12 dB
    Wait(0.1);
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 1));
}

TEST_F(EqMode, ButtonsChooseTheBand)
{
    StartWithEqs();
    Button(0, EQ);
    Button(0, 0x03);
    EXPECT_EQ(4, GetEqBand(0));
    Wait(1.);
    EXPECT_EQ("HiShlf ", GetStripText(0, 1, 3));
    Button(0, 0x2f);
    Button(0, 0x55);
    EXPECT_EQ(6, GetEqBand(0)) << "the band to add";
    Button(0, 0x2f);
    Button(0, 0x07);
    EXPECT_EQ(6, GetEqBand(0)) << "the last one";
    Button(0, 0x54);
    EXPECT_EQ(5, GetEqBand(0));
    Button(0, 0x00);
    Button(0, 0x2e);
    EXPECT_EQ(1, GetEqBand(0));

    Button(0, 0x1a); // the Pro-Q 4 with 24 bands
    GetParameter(&Track(0)->effects[2], "Band 10 Used")->value = 1.;
    Button(0, 0x07);
    Button(0, 0x2f);
    EXPECT_EQ(9, GetEqBand(0));
    TakeOutput(0);
    Button(0, 0x2f);
    Wait(1.);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ("Band10 ", GetStripText(0, 0, 7));
    EXPECT_EQ('1', LastValue(messages, 0xb0, 0x4b)) << "the number on the unit";
    EXPECT_EQ('0', LastValue(messages, 0xb0, 0x4a));
    EXPECT_EQ(-1, LastValue(messages, 0x90, 0x01)) << "no light for band 10";
    Fader(0, 1, FaderAt(1.));
    EXPECT_NEAR(0.7, Raw(&Track(0)->effects[2], "Band 10 Gain"), 1e-3) << "faders are bands 9 to 16";
    for (int i = 0; i < 30; i++)
    {
        Button(0, 0x2f);
    }
    EXPECT_EQ(24, GetEqBand(0));
}

TEST_F(EqMode, EncodersControlTheChosenBand)
{
    StartWithEqs();
    Select(1);
    FakeEffect* reEq2 = &Track(1)->effects[1];
    GetParameter(reEq2, "Filter2 Mode")->value = 2.;
    Button(0, EQ);
    Button(0, 0x01);
    Wait(1.);
    EXPECT_EQ("Freq   Gain   Q      Type          Range  Thresh Band 2", GetRow(0)) << "no slope for a bell";
    EXPECT_EQ("101    0.0    0.71   Bell          0.0    -24.0  On", GetRow(1));
    TakeOutput(0);

    Encoder(0, 1, 3);
    EXPECT_NEAR(1.5, Raw(reEq2, "Filter2 Gain"), 1e-9);
    Encoder(0, 3, -2);
    EXPECT_EQ(2., Raw(reEq2, "Filter2 Type")) << "a low cut";
    Encoder(0, 4, 1);
    EXPECT_EQ(1., Raw(reEq2, "Filter2 Slope"));
    Encoder(0, 1, 3); // a cut has no gain
    EXPECT_NEAR(1.5, Raw(reEq2, "Filter2 Gain"), 1e-9);
    Encoder(0, 7, -1);
    EXPECT_EQ(1., Raw(reEq2, "Filter2 Mode"));
    Wait(1.);
    EXPECT_EQ("Freq          Q      Type   Slope                Band 2", GetRow(0));
    EXPECT_EQ("101           0.71   LoCut  12                   Off", GetRow(1));
    EXPECT_EQ(1, LastValue(TakeOutput(0), 0xb0, 0x37)) << "the ring of band on or off";
    EXPECT_EQ(0., Raw(reEq2, "Filter1 Mode")) << "other bands stay";
}

TEST_F(EqMode, EqsRefuseMappings)
{
    ResetFakeReaper(0); // no unit is needed
    api = ImportApi();
    const std::string identifiers[] = {
        MakeReaEq().identifier,
        MakeProQ4().identifier,
        MakeReEq2().identifier,
        "ReJJ/Equalizer/ReEQ2.jsfx", // installed in another folder
    };
    for (const std::string& identifier : identifiers)
    {
        SCOPED_TRACE(identifier);
        EXPECT_FALSE(api.setFxMapping(identifier.c_str(), FADER, 0, 1));
        EXPECT_FALSE(api.setFxMapping(identifier.c_str(), ENCODER, 0, -1));
        EXPECT_EQ(-2, api.getFxMapping(identifier.c_str(), FADER, 0));
        EXPECT_EQ(-2, api.getFxMapping(identifier.c_str(), ENCODER, 63));
    }
    EXPECT_TRUE(fakeReaper.savedState.empty());
    EXPECT_TRUE(api.setFxMapping("ReEQ/ReEQ.jsfx", FADER, 0, 1)) << "the older one has no layout";
}

TEST_F(EqMode, SavedMappingsDoNotChangeTheLayout)
{
    StartWithEqs();
    const FakeEffect eqs[] = {MakeReaEq(), MakeProQ4(), MakeReEq2()};
    for (const FakeEffect& eq : eqs)
    {
        ReaMCULive::ParameterMapping mapping = {};
        LoadMapping(&mapping, eq.identifier.c_str()); // has none yet
        mapping.parameters[FADER][0] = 0;
        mapping.parameters[ENCODER][0] = 2;
        mapping.parameters[ENCODER][63] = 2; // on a page that ReaEQ has no band for
        SaveMapping(&mapping, eq.identifier.c_str());
        EXPECT_EQ(-2, api.getFxMapping(eq.identifier.c_str(), FADER, 0));
    }

    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ("Freq   Gain   BW     Type                        Band 1", GetRow(0));
    double width = Raw(ReaEq(), "BW-Low Shelf");
    Encoder(0, 0, 10);
    Fader(0, 0, FaderAt(0.5));
    EXPECT_EQ(width, Raw(ReaEq(), "BW-Low Shelf"));
    EXPECT_NEAR(0.25, Raw(ReaEq(), "Gain-Low Shelf"), 1e-4) << "0 dB";
    Button(0, 0x07);
    EXPECT_EQ(1, GetEqBand(0));

    FakeEffect* proQ4 = &Track(0)->effects[2];
    GetParameter(proQ4, "Band 1 Used")->value = 1.;
    Button(0, 0x1a);
    Fader(0, 0, FaderAt(1.));
    EXPECT_NEAR(0.7, Raw(proQ4, "Band 1 Gain"), 1e-3) << "12 of -30 to 30 dB";
    EXPECT_EQ("Band 1 ", GetStripText(0, 0, 7));

    FakeEffect* reEq2 = &Track(1)->effects[1];
    GetParameter(reEq2, "Filter1 Mode")->value = 2.;
    Select(1);
    double frequency = Raw(reEq2, "Filter1 Frequency");
    Encoder(0, 0, 1);
    EXPECT_LT(frequency, Raw(reEq2, "Filter1 Frequency"));
    EXPECT_EQ("Band 1 ", GetStripText(0, 0, 7));
}

TEST_F(EqMode, TurningTheLastEncoderAddsABand)
{
    StartWithEqs();
    Button(0, EQ);
    Button(0, 0x05);
    Encoder(0, 7, 1);
    Wait(1.);
    EXPECT_EQ(6u, ReaEq()->bandTypes.size());
    EXPECT_EQ("1k     0.0    2.00   Bell                        On", GetRow(1));
    Fader(0, 5, FaderAt(1.));
    EXPECT_EQ("12.0", GetFaderText(0, 5));
    Button(0, 0x06);
    EXPECT_EQ(7, GetEqBand(0)) << "the next one to add";
}

TEST_F(EqMode, WithoutMotorsAFaderHasToReachTheGain)
{
    StartWithEqs("0 9 0 0 8");
    Button(0, EQ);
    Fader(0, 1, FaderAt(0.2));
    Fader(0, 1, FaderAt(0.3));
    EXPECT_EQ(0.25, Raw(ReaEq(), "Gain-Band 2"));
    EXPECT_EQ(1, GetEqBand(0)) << "only a move that counts chooses the band";
    EXPECT_EQ("0.0 ^", GetFaderText(0, 1));
    Fader(0, 1, FaderAt(0.625));
    EXPECT_EQ("3.0", GetFaderText(0, 1));
    EXPECT_EQ(2, GetEqBand(0));
    Button(0, 0x01);
    Encoder(0, 1, -10);
    EXPECT_EQ("-2.0 v", GetFaderText(0, 1));
}

TEST_F(EqMode, AParameterIsHeldWhileItIsTouched)
{
    StartWithEqs();
    Button(0, EQ);
    FakeParameter* gain = GetParameter(ReaEq(), "Gain-Band 2");
    FakeParameter* frequency = GetParameter(ReaEq(), "Freq-Low Shelf");
    Button(0, 0x69); // touches fader 2
    Fader(0, 1, FaderAt(0.6));
    Wait(10.);
    EXPECT_TRUE(gain->isHeld);
    Button(0, 0x69, RELEASE);
    EXPECT_FALSE(gain->isHeld);
    Button(0, 0x00);
    Encoder(0, 0, 1);
    EXPECT_TRUE(frequency->isHeld);
    Wait(4.);
    EXPECT_FALSE(frequency->isHeld);
}

TEST_F(EqMode, OnlyTheLastUnitShowsTheEq)
{
    StartTwoUnits();
    AddEqs();
    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ(1, GetMode(0));
    EXPECT_EQ(0, GetEqBand(0));
    EXPECT_EQ(4, GetMode(1));
    EXPECT_EQ(1, GetEqBand(1));
    EXPECT_EQ(1, LastValue(TakeOutput(0), 0x90, 0x2c)) << "all units have the light";
    EXPECT_EQ(1, LastValue(TakeOutput(1), 0x90, 0x2c));
    Select(2);
    EXPECT_EQ(-1, GetEqBand(1));
    EXPECT_EQ(0, LastValue(TakeOutput(0), 0x90, 0x2c));
    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ(2u, Track(2)->effects.size());
    EXPECT_EQ(1, GetEqBand(1));
    Button(0, EQ);
    EXPECT_EQ(1, GetMode(1));
}

TEST_F(EqMode, AnEqThatIsRemovedOrOfflineIsNotUsed)
{
    StartWithEqs();
    Button(0, EQ);
    Button(0, 0x02);
    ReaEq()->isOffline = true;
    Wait(1.);
    EXPECT_EQ("", GetRow(0));
    Fader(0, 0, 5000);
    ReaEq()->isOffline = false;
    Wait(1.);
    EXPECT_EQ("Band 3 ", GetStripText(0, 0, 7)) << "the same band again";
    EXPECT_EQ(0.25, Raw(ReaEq(), "Gain-Low Shelf"));

    Track(0)->effects.erase(Track(0)->effects.begin() + 1);
    Wait(1.);
    EXPECT_EQ("Unused ", GetStripText(0, 1, 7)) << "the Pro-Q 4 is the first one now";
    Track(0)->effects.pop_back();
    TakeOutput(0);
    Wait(1.);
    EXPECT_EQ("", GetRow(0));
    EXPECT_EQ(0, LastValue(TakeOutput(0), 0x90, 0x2c));
}

TEST_F(EqMode, RemovedBandsAreNotChosen)
{
    StartWithEqs();
    Button(0, EQ);
    Button(0, 0x05);
    ReaEq()->bandTypes.resize(2);
    ReaEq()->areBandsOn.resize(2);
    ReaEq()->parameters.erase(ReaEq()->parameters.begin() + 6, ReaEq()->parameters.begin() + 15);
    Wait(1.);
    EXPECT_EQ(3, GetEqBand(0));
    EXPECT_EQ("Unused ", GetStripText(0, 1, 7));
}

TEST_F(EqMode, NothingHappensWithoutATrack)
{
    StartWithEqs();
    Track(0)->isSelected = false;
    Button(0, EQ);
    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ(4, GetMode(0));
    EXPECT_EQ("", GetRow(0));
    EXPECT_EQ(0u, fakeReaper.undoPoints.size());
    Button(0, PLUGIN);
    EXPECT_EQ(1, GetMode(0));
}

TEST_F(EqMode, EqOnTheMasterTrack)
{
    StartWithEqs();
    SetOnlyTrackSelected((MediaTrack*)&fakeReaper.master);
    Button(0, EQ);
    EXPECT_EQ(1u, fakeReaper.master.effects.size());
    EXPECT_EQ(1, GetEqBand(0));
}

TEST_F(EqMode, ResetUnitsGetTheEqLightBack)
{
    StartWithEqs();
    Button(0, EQ);
    TakeOutput(0);
    api.reset(0);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x2c));
    EXPECT_EQ(1, LastValue(messages, 0x90, 0x5f));
    EXPECT_EQ(1, GetEqBand(0));
}

// Following the effect that has the focus in REAPER

class FocusMode : public PluginMode
{
protected:
    // Track 1 is selected and has the effects A, B and C, track 2 has D and E, track 3
    // has none, and track 4 has a compressor and a ReaEQ.
    void StartWithTracks(const std::vector<std::string>& configs = {"0 9 0 0 0"})
    {
        Start(configs, 20);
        Track(0)->isSelected = true;
        Track(0)->effects = {MakeNamed("A"), MakeNamed("B"), MakeNamed("C")};
        Track(1)->effects = {MakeNamed("D"), MakeNamed("E")};
        Track(3)->effects = {MakeNamed("Comp"), MakeReaEq()};
        Track(3)->effects[1].guid.Data1 = 601;
        fakeReaper.installedEffects = {MakeReaEq()};
        for (int i = 0; i < 4; i++)
        {
            Track(i)->name = std::to_string(i + 1);
        }
    }

    static FakeEffect MakeNamed(const char* name)
    {
        FakeEffect effect = MakeEffect(20);
        effect.name = std::string("VST: ") + name + " (Cockos)";
        return effect;
    }

    void Click(int track, int effect)
    {
        ClickFakeEffect(track, effect);
        Wait(0.05);
    }

    void ClickInChain(int track, int effect)
    {
        ClickFakeEffectInChain(track, effect);
        Wait(0.05);
    }

    void ClickArrangeView()
    {
        ClickFakeArrangeView();
        Wait(0.05);
    }

    void Select(int track)
    {
        SetOnlyTrackSelected(GetFakeTrack(track));
        Wait(0.05);
    }
};

TEST_F(FocusMode, ScriptsReadTheTrackAndTheEffect)
{
    StartWithTracks();
    EXPECT_EQ("", GetEffectName(0)) << "tracks are shown";
    Button(0, PLUGIN);
    EXPECT_EQ("1: A", GetEffectName(0));

    const char* names[][2] = {
        {             "VST3: Pro-Q 4 (FabFilter)",               "1: Pro-Q 4"},
        {             "JS: Delay w/Stereo Bounce", "1: Delay w/Stereo Bounce"},
        {              "VSTi: Two (Mono) (Maker)",            "1: Two (Mono)"},
        {"VSTi: EZdrummer 3 (Toontrack) (32 out)",           "1: EZdrummer 3"},
        {                       "Video processor",       "1: Video processor"},
        {                                 "(odd)",                 "1: (odd)"},
        {                                      "",                      "1: "},
    };
    FakeEffect* effect = &Track(0)->effects[0];
    for (int i = 0; i < 7; i++)
    {
        effect->name = names[i][0];
        EXPECT_EQ(names[i][1], GetEffectName(0));
    }
    effect->newName = "JS: mine (loud)";
    EXPECT_EQ("1: JS: mine (loud)", GetEffectName(0)) << "as the user named it";

    char text[4] = "";
    EXPECT_EQ(18, api.getEffectName(0, text, sizeof(text))) << "the whole length";
    EXPECT_STREQ("1: ", text);
    EXPECT_EQ(-1, api.getEffectName(1, text, sizeof(text)));
    EXPECT_STREQ("", text);
    effect->isOffline = true;
    Wait(1.);
    EXPECT_EQ("1: JS: mine (loud)", GetEffectName(0));
    api.setDefault(0, false);
    EXPECT_EQ("", GetEffectName(0));
    api.setDefault(0, true);
    Track(0)->effects.clear();
    EXPECT_EQ("", GetEffectName(0)) << "before the next RunUnits()";
}

TEST_F(FocusMode, ClickedEffectIsShownAlsoOnAnotherTrack)
{
    for (int i = 0; i < 3; i++)
    {
        SCOPED_TRACE(i);
        StartWithTracks();
        if (i > 0) // before REAPER 7
        {
            GetTouchedOrFocusedFX = nullptr;
        }
        if (i > 1)
        {
            GetFocusedFX2 = nullptr;
        }
        Button(0, PLUGIN);
        Click(0, 2);
        EXPECT_EQ(i > 1 ? "1: A" : "1: C", GetEffectName(0));
        Click(1, 1);
        EXPECT_EQ(i > 1 ? "1: A" : "2: E", GetEffectName(0));
        EXPECT_TRUE(Track(0)->isSelected);
        EXPECT_FALSE(Track(1)->isSelected);
        TearDown();
    }
}

TEST_F(FocusMode, LastThingThatTheUserDidWins)
{
    StartWithTracks();
    Button(0, PLUGIN);
    Click(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0));
    Fader(0, 0, 0);
    EXPECT_EQ(0., Value(1, 0, 0));
    EXPECT_EQ(0.5, Value(0, 0, 0));
    Wait(3.);

    Button(0, 0x19); // select
    EXPECT_EQ("2: E", GetEffectName(0)) << "D keeps the focus, but is not clicked";
    Wait(1.);
    EXPECT_EQ("2: E", GetEffectName(0));
    ClickArrangeView();
    EXPECT_EQ("2: E", GetEffectName(0));
    Click(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0)) << "clicked again";

    ClickArrangeView();
    Select(3);
    EXPECT_EQ("4: Comp", GetEffectName(0));
    Click(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0));
    Track(1)->effects[0].window = nullptr;
    Wait(1.);
    EXPECT_EQ("2: D", GetEffectName(0)) << "closing a window changes nothing";
    Button(0, 0x19);
    Click(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0)) << "opened again";
    Select(1);
    EXPECT_EQ("2: D", GetEffectName(0)) << "is already on the track";
    Select(0);
    EXPECT_EQ("1: A", GetEffectName(0));
}

TEST_F(FocusMode, OnlyPluginModeFollows)
{
    StartWithTracks({"0 9 0 0 0", "8 9 1 1 0"});
    Click(0, 1);
    EXPECT_EQ(1, GetMode(0));
    Fader(0, 0, 0);
    EXPECT_EQ(0.5, Value(0, 1, 0));
    Button(0, PLUGIN); // a split
    Click(1, 1);
    EXPECT_EQ(1, GetMode(0));
    EXPECT_EQ("", GetEffectName(0));
    EXPECT_EQ("2: E", GetEffectName(1));
    Button(0, 0x28);
    Click(1, 0);
    EXPECT_EQ("", GetEffectName(1));
    EXPECT_EQ(1, GetMode(1));
}

TEST_F(FocusMode, OtherModesAskOnceInEachUpdate)
{
    StartOneUnit();
    AddEffects();
    fakeReaper.calls = {};
    for (int i = 0; i < 20; i++)
    {
        fakeReaper.pendingInput[0].push_back({0xe0, 0x00, (unsigned char)i});
    }
    RunUnits();
    EXPECT_LE(fakeReaper.calls.focusedEffect, 1);
}

TEST_F(FocusMode, StartsWithTheEffectThatIsOpenOnTheTrack)
{
    StartWithTracks();
    Click(1, 1);
    Button(0, PLUGIN);
    EXPECT_EQ("1: A", GetEffectName(0)) << "nothing is open on the selected track";
    ClickInChain(0, 2);
    Button(0, 0x18);
    Track(0)->effects[2].isInOpenChain = false;
    ClickArrangeView();
    Select(1);
    EXPECT_EQ("2: D", GetEffectName(0)) << "nothing has the focus, and no chain is open";
    Button(0, PLUGIN);

    ClickInChain(0, 2);
    Click(1, 1);
    Select(0);
    Button(0, PLUGIN);
    EXPECT_EQ("1: C", GetEffectName(0)) << "in the open chain window";
    ClickArrangeView();
    Select(1);
    EXPECT_EQ("2: E", GetEffectName(0)) << "had the focus last";
    Select(0);
    EXPECT_EQ("1: C", GetEffectName(0));
    Click(0, 1);
    Button(0, PLUGIN);
    Button(0, PLUGIN);
    EXPECT_EQ("1: B", GetEffectName(0)) << "has the focus";
}

TEST_F(FocusMode, ATouchedFaderDelaysTheChange)
{
    StartWithTracks();
    Button(0, PLUGIN);
    Button(0, 0x6a, PRESS); // touch
    Click(1, 0);
    Click(1, 1);
    EXPECT_EQ("1: A", GetEffectName(0));
    Fader(0, 2, 0);
    EXPECT_EQ(0., Value(0, 0, 2));
    ClickArrangeView();
    Wait(10.);
    EXPECT_EQ("1: A", GetEffectName(0));
    Button(0, 0x6a, RELEASE);
    EXPECT_EQ("2: E", GetEffectName(0)) << "the change is not lost";
    EXPECT_FALSE(Parameter(0, 0, 2)->isHeld);

    Button(0, 0x6a, PRESS);
    Click(0, 1);
    Track(0)->effects[1].window = nullptr;
    Wait(1.);
    Button(0, 0x6a, RELEASE);
    EXPECT_EQ("1: B", GetEffectName(0)) << "also when the window is closed again";

    Button(0, 0x6a, PRESS);
    Click(1, 1);
    Button(0, 0x1a); // select, which is the last choice
    Button(0, 0x6a, RELEASE);
    EXPECT_EQ("1: C", GetEffectName(0));
    Button(0, 0x6a, PRESS);
    Click(1, 0);
    Select(3);
    Button(0, 0x6a, RELEASE);
    EXPECT_EQ("4: Comp", GetEffectName(0));

    Click(0, 0);
    Button(0, 0x6a, PRESS);
    Click(0, 1);
    Select(0);
    Button(0, 0x6a, RELEASE);
    EXPECT_EQ("1: B", GetEffectName(0)) << "selecting its track doesn't change that";
    Select(3);

    Button(0, 0x6a, PRESS);
    Click(0, 1);
    Track(0)->effects.erase(Track(0)->effects.begin() + 1);
    Button(0, 0x6a, RELEASE);
    EXPECT_EQ("4: Comp", GetEffectName(0)) << "is gone";
    Button(0, 0x6a, PRESS);
    Click(0, 1);
    fakeReaper.tracks.erase(fakeReaper.tracks.begin());
    Button(0, 0x6a, RELEASE);
    EXPECT_EQ("4: Comp", GetEffectName(0)) << "is gone with its track";
}

TEST_F(FocusMode, WithoutASensorTheTimeSinceTheLastMoveCounts)
{
    StartWithTracks();
    Button(0, PLUGIN);
    Fader(0, 0, 0);
    Click(1, 0);
    Wait(1.);
    EXPECT_EQ("1: A", GetEffectName(0));
    Wait(2.);
    EXPECT_EQ("2: D", GetEffectName(0));
}

TEST_F(FocusMode, OtherEffectsThanThoseOfATrackAreIgnored)
{
    for (int i = 0; i < 4; i++)
    {
        SCOPED_TRACE(i);
        StartWithTracks();
        if (i == 3)
        {
            GetTouchedOrFocusedFX = nullptr;
        }
        Button(0, PLUGIN);
        Button(0, 0x19);
        Click(1, 1);
        Button(0, 0x18);
        EXPECT_EQ("2: D", GetEffectName(0));
        const int specials[] = {0x1000000, 0x2000001, 0, 0};
        fakeReaper.focus.special = specials[i];
        fakeReaper.focus.item = i < 2 ? -1 : 0;
        Wait(1.);
        EXPECT_EQ("2: D", GetEffectName(0));
        Click(1, 1);
        EXPECT_EQ("2: E", GetEffectName(0)) << "the effect of the track has the focus again";
        TearDown();
    }
}

TEST_F(FocusMode, EffectsOnTheMasterTrackAreShown)
{
    for (int i = 0; i < 2; i++)
    {
        StartWithTracks();
        if (i == 1)
        {
            GetTouchedOrFocusedFX = nullptr;
        }
        fakeReaper.master.effects = {MakeNamed("M")};
        fakeReaper.master.effects[0].window = GetFakeWindow(50);
        Button(0, PLUGIN);
        fakeReaper.focus = {(MediaTrack*)&fakeReaper.master, fakeReaper.master.effects[0].guid, -1, 0, false, true};
        Wait(0.05);
        EXPECT_EQ("MASTER: M", GetEffectName(0));
        TearDown();
    }
}

TEST_F(FocusMode, AFollowedEffectIsNotLost)
{
    StartWithTracks();
    Button(0, PLUGIN);
    Click(1, 0);
    std::swap(Track(1)->effects[0], Track(1)->effects[1]);
    std::swap(fakeReaper.tracks[1], fakeReaper.tracks[2]);
    Wait(1.);
    EXPECT_EQ("2: D", GetEffectName(0)) << "moved with its track";
    EXPECT_EQ(PRESS, LastValue(TakeOutput(0), 0x90, 0x19));

    Track(2)->effects[1].isOffline = true;
    Wait(1.);
    EXPECT_EQ("2: D", GetEffectName(0));
    EXPECT_EQ(std::string(112, ' '), GetDisplay(0));
    Track(2)->effects.pop_back();
    Wait(1.);
    EXPECT_EQ("2: E", GetEffectName(0)) << "the first effect of the same track";
    fakeReaper.tracks.erase(fakeReaper.tracks.begin() + 2);
    Wait(1.);
    EXPECT_EQ("1: A", GetEffectName(0)) << "of the selected track";

    Click(0, 1);
    fakeReaper.project = 2; // another tab
    Wait(1.);
    EXPECT_EQ("", GetEffectName(0));
    fakeReaper.project = 1;
    Wait(1.);
    EXPECT_EQ("1: B", GetEffectName(0)) << "its window is still open";
}

TEST_F(FocusMode, WithoutASelectedTrackAClickedEffectIsShown)
{
    StartWithTracks();
    Track(0)->isSelected = false;
    Button(0, PLUGIN);
    EXPECT_EQ("", GetEffectName(0));
    Click(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0));
    Wait(1.);
    EXPECT_EQ("2: D", GetEffectName(0));
    ClickArrangeView();
    fakeReaper.project = 2;
    Wait(1.);
    EXPECT_EQ("", GetEffectName(0)) << "in another project";
    fakeReaper.project = 1;
    Wait(1.);
    EXPECT_EQ("", GetEffectName(0)) << "an open window without the focus is not clicked";
}

TEST_F(FocusMode, OpenChainWindowFollowsTheUnit)
{
    StartWithTracks();
    std::vector<FakeEffect>& effects = Track(0)->effects;
    ClickInChain(0, 1);
    ClickArrangeView();
    Button(0, PLUGIN);
    EXPECT_EQ("1: B", GetEffectName(0));
    Button(0, 0x1a);
    EXPECT_TRUE(effects[2].isInOpenChain);
    EXPECT_FALSE(effects[1].isInOpenChain);
    EXPECT_FALSE(fakeReaper.focus.isFocused) << "the arrange view keeps the keyboard focus";
    Wait(1.);
    EXPECT_EQ("1: C", GetEffectName(0));

    ClickInChain(0, 0);
    EXPECT_EQ("1: A", GetEffectName(0));
    Button(0, 0x19); // while the chain window has the focus
    Wait(1.);
    EXPECT_EQ("1: B", GetEffectName(0));
    EXPECT_TRUE(effects[1].isInOpenChain);

    ClickArrangeView();
    effects[2].window = GetFakeWindow(100);
    Button(0, 0x1a);
    EXPECT_EQ("1: C", GetEffectName(0));
    EXPECT_FALSE(fakeReaper.focus.isFocused) << "nor does the floating window of the effect get it";
    EXPECT_TRUE(effects[1].isInOpenChain);

    Click(0, 0);
    EXPECT_TRUE(effects[1].isInOpenChain) << "only the unit changes the chain window";
    Button(0, 0x19);
    Click(0, 0);
    Track(0)->effects[0].window = nullptr;
    Button(0, 0x18); // already shown
    EXPECT_TRUE(effects[0].isInOpenChain);

    effects[0].isInOpenChain = false; // closed
    Button(0, 0x19);
    for (int i = 0; i < 3; i++)
    {
        EXPECT_FALSE(effects[i].isInOpenChain) << i;
    }
    EXPECT_EQ(0, fakeReaper.windowCount);
}

TEST_F(FocusMode, ChainWindowStaysInOldVersions)
{
    StartWithTracks();
    fakeReaper.hasChainSelection = false; // before REAPER 7.06
    ClickInChain(0, 1);
    Button(0, PLUGIN);
    Button(0, 0x1a);
    Wait(1.);
    EXPECT_EQ("1: C", GetEffectName(0));
    EXPECT_TRUE(Track(0)->effects[1].isInOpenChain);
    EXPECT_TRUE(fakeReaper.focus.isFocused);
}

TEST_F(FocusMode, WindowsThatTheUnitOpensAreNoNewFocus)
{
    StartWithTracks({"0 9 0 0 16"});
    std::vector<FakeEffect>& effects = Track(0)->effects;
    Button(0, PLUGIN);
    Button(0, 0x19);
    fakeReaper.pendingInput[0] = {
        {0x90, 0x18, PRESS},
        {0x90, 0x1a, PRESS},
    }; // at once
    Wait(1.);
    EXPECT_EQ("1: C", GetEffectName(0));
    EXPECT_FALSE(effects[0].window);
    EXPECT_FALSE(effects[1].window);
    EXPECT_TRUE(effects[2].window);
    EXPECT_EQ(4, fakeReaper.windowCount);

    ClickInChain(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0));
    EXPECT_FALSE(effects[2].window) << "closes with the next effect";
    EXPECT_FALSE(Track(1)->effects[0].window) << "is in the chain window";
    Button(0, 0x19);
    EXPECT_TRUE(Track(1)->effects[1].isInOpenChain);
    EXPECT_FALSE(Track(1)->effects[1].window);
    Wait(1.);
    EXPECT_EQ("2: E", GetEffectName(0));
    EXPECT_EQ(4, fakeReaper.windowCount);
}

TEST_F(FocusMode, UnitsKeepTheirEffectWhenAnotherUnitOpensAWindow)
{
    StartWithTracks({"0 9 0 0 16", "8 9 1 1 16"});
    api.setOption(2, 0xff); // all units change their mode
    Button(0, PLUGIN);
    EXPECT_EQ(4, GetMode(1));
    Button(0, 0x19);
    Wait(1.);
    EXPECT_EQ("1: B", GetEffectName(0));
    EXPECT_EQ("1: A", GetEffectName(1));
    Button(1, 0x6a, PRESS);
    Click(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0));
    EXPECT_EQ("1: A", GetEffectName(1)) << "waits, as its fader is touched";
    Button(0, 0x19);
    Wait(1.);
    EXPECT_EQ("2: E", GetEffectName(0)) << "opens its window";
    Button(1, 0x6a, RELEASE);
    EXPECT_EQ("2: D", GetEffectName(1)) << "the change is not lost";
}

TEST_F(FocusMode, SelectOnAnotherUnitGoesBackToTheSelectedTrack)
{
    StartWithTracks({"0 9 0 0 0", "8 9 1 1 0"});
    Button(0, PLUGIN); // a split
    Click(1, 1);
    EXPECT_EQ("2: E", GetEffectName(1));
    Button(0, 0x18); // the first track, which is still selected
    Wait(0.05);
    EXPECT_EQ("1: A", GetEffectName(1));
}

TEST_F(FocusMode, ChannelButtonsGoOnFromTheShownTrack)
{
    StartWithTracks();
    Button(0, PLUGIN);
    Click(1, 1);
    Button(0, 0x31);
    EXPECT_TRUE(Track(2)->isSelected);
    EXPECT_EQ("", GetEffectName(0)) << "has no effects";
    Button(0, 0x31);
    EXPECT_EQ("4: Comp", GetEffectName(0));
    ClickArrangeView();
    Click(1, 0);
    Button(0, 0x30);
    EXPECT_EQ("1: A", GetEffectName(0));
    Click(1, 0);
    Button(0, 0x30);
    EXPECT_TRUE(Track(0)->isSelected);
    EXPECT_EQ("1: A", GetEffectName(0)) << "also when the track was selected all the time";
}

TEST_F(FocusMode, EqButtonIsForTheShownTrack)
{
    StartWithTracks();
    Button(0, PLUGIN);
    Click(3, 0);
    Button(0, EQ);
    EXPECT_EQ("4: ReaEQ", GetEffectName(0));
    Wait(1.);
    EXPECT_EQ("4: ReaEQ", GetEffectName(0));
    EXPECT_EQ(3u, Track(0)->effects.size());
    Click(1, 0);
    EXPECT_EQ("2: D", GetEffectName(0));
    EXPECT_EQ(0, GetEqBand(0));
    Select(3);
    EXPECT_EQ("4: Comp", GetEffectName(0)) << "clicking another effect has ended EQ";

    Button(0, EQ);
    Click(3, 1);
    Select(0);
    EXPECT_EQ(-1, GetEqBand(0)) << "clicking an EQ goes on with EQs";
    Click(1, 0);
    fakeReaper.installedEffects.clear();
    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ("ReaEQ is not installed", GetDisplay(0).substr(0, 22));
    EXPECT_EQ("", GetEffectName(0));
    Wait(1.);
    EXPECT_EQ("ReaEQ is not installed", GetDisplay(0).substr(0, 22));
}

TEST_F(FocusMode, EqButtonShowsTheEqInTheOpenChainWindow)
{
    StartWithTracks();
    Select(3);
    ClickInChain(3, 0);
    ClickArrangeView();
    Button(0, EQ);
    Wait(1.);
    EXPECT_EQ("4: ReaEQ", GetEffectName(0));
    EXPECT_TRUE(Track(3)->effects[1].isInOpenChain);
    EXPECT_FALSE(fakeReaper.focus.isFocused);
}

TEST_F(FocusMode, TheSettingTurnsBothDirectionsOff)
{
    StartWithTracks({"0 9 0 0 128"});
    EXPECT_STREQ("0 9 0 0 128 400", units[0]->GetConfigString());
    ClickInChain(0, 2);
    Button(0, PLUGIN);
    EXPECT_EQ("1: A", GetEffectName(0));
    Click(0, 1);
    EXPECT_EQ("1: A", GetEffectName(0));
    Button(0, 0x19);
    EXPECT_EQ("1: B", GetEffectName(0));
    EXPECT_TRUE(Track(0)->effects[2].isInOpenChain);
    Click(1, 1);
    Select(1);
    EXPECT_EQ("2: D", GetEffectName(0));
}

// The last-touched parameter on the master fader

#define LAST_TOUCHED 256 // in the configuration

class LastTouched : public MasterFaders
{
protected:
    // Track 1 is selected and has two effects and a ReaEQ. Track 2 and the master track
    // have one effect. The effects have nine parameters and those of REAPER.
    void StartTouched(const std::string& row, int flags = LAST_TOUCHED)
    {
        StartRow(row, flags);
        Track(0)->isSelected = true;
        Track(0)->effects = {MakeWhole(), MakeWhole(), MakeReaEq()};
        Track(0)->effects[2].guid.Data1 = 701;
        Track(1)->effects = {MakeWhole()};
        fakeReaper.master.effects = {MakeWhole()};
        fakeReaper.installedEffects = {MakeReaEq()};
        Button((int)units.size() - 1, PLUGIN);
        Wait(1.);
        for (int i = 0; i < (int)units.size(); i++)
        {
            TakeOutput(i);
        }
    }

    static FakeEffect MakeWhole()
    {
        FakeEffect effect = MakeEffect(9);
        AddReaperParameters(&effect);
        return effect;
    }

    // The user touches it in REAPER.
    void Touch(int track, int effect, int parameter)
    {
        TouchFakeParameter(track, effect, parameter);
        Wait(0.1);
    }

    void SelectEffect(int effect)
    {
        Button((int)units.size() - 1, 0x18 + effect);
        Wait(0.1);
    }

    void Encoder(int unit, int encoder, int steps)
    {
        Receive(unit, {0xb0, (unsigned char)(0x10 + encoder), (unsigned char)(steps < 0 ? 0x40 - steps : steps)});
    }

    void MoveMaster(int unit, int value)
    {
        Button(unit, TOUCH, PRESS);
        Fader(unit, 8, value);
        Button(unit, TOUCH, RELEASE);
        Wait(0.1);
    }

    // Several events that arrive together
    void ReceiveAtOnce(int unit, const std::vector<Bytes>& events)
    {
        fakeReaper.pendingInput[unit] = events;
        fakeReaper.now += 1.;
        RunUnits();
    }

    std::string MasterName(int unit = 0)
    {
        return GetFaderName(unit, 8);
    }

    // Whether the master fader changes the volume, and not the parameter
    void ExpectVolume(int unit = 0)
    {
        EXPECT_EQ("", MasterName(unit));
        fakeReaper.master.volume = 1.;
        MoveMaster(unit, 0);
        EXPECT_NEAR(0.001, fakeReaper.master.volume, 1e-6);
        fakeReaper.master.volume = 1.;
    }
};

TEST_F(LastTouched, TheMasterFaderControlsTheTouchedParameter)
{
    StartTouched("M");
    ExpectVolume();
    Touch(0, 0, 2);
    EXPECT_EQ("P3", MasterName());
    EXPECT_EQ("0.50", GetFaderText(0, 8));
    MoveMaster(0, 16383);
    EXPECT_EQ(1., Value(0, 0, 2));
    EXPECT_EQ(1., fakeReaper.master.volume);

    TakeOutput(0);
    Parameter(0, 0, 2)->value = 0.; // changed in REAPER, such as by automation
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 8));
    TrackList_UpdateAllExternalSurfaces(); // sends the volume
    Wait(1.);
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 8));

    Touch(0, 0, 8);
    EXPECT_EQ("P9", MasterName()) << "also from another page";
    Wait(1.);
    EXPECT_EQ(8192, LastFader(TakeOutput(0), 8));
}

TEST_F(LastTouched, IsOffInOldConfigurations)
{
    StartTouched("M", 255 & ~8);
    Touch(0, 0, 2);
    ExpectVolume();
    EXPECT_EQ(0, fakeReaper.calls.touchedParameter);
    EXPECT_STREQ("0 9 0 0 247 400", units[0]->GetConfigString());
    TearDown();
    StartTouched("M");
    EXPECT_STREQ("0 9 0 0 256 400", units[0]->GetConfigString());
}

struct TouchRow
{
    const char* types;
    int parameter; // the unit whose master fader controls the parameter
    int master;    // the unit whose master fader controls the volume, or -1
};

class LastTouchedRows
    : public LastTouched
    , public ::testing::WithParamInterface<TouchRow>
{
};

INSTANTIATE_TEST_SUITE_P(
    LastTouched,
    LastTouchedRows,
    ::testing::Values(
        TouchRow{"M", 0, -1},
        TouchRow{"MM", 0, 1},
        TouchRow{"MMM", 1, 2},
        TouchRow{"MXM", 0, 2},
        TouchRow{"MMX", 0, 1},
        TouchRow{"MX", 0, -1},
        TouchRow{"XM", 1, -1}
    ),
    [](const ::testing::TestParamInfo<TouchRow>& row) { return std::string(row.param.types); }
);

// What ends the control of a parameter
enum
{
    END_OTHER_EFFECT,
    END_OTHER_TRACK,
    END_OFFLINE,
    END_REMOVED,
    END_TRACK_REMOVED,
    END_MODE,
    END_COUNT,
};

class LastTouchedEnds
    : public LastTouched
    , public ::testing::WithParamInterface<int>
{
protected:
    void EndControl()
    {
        std::vector<FakeEffect>& effects = Track(0)->effects;
        switch (GetParam())
        {
        case END_OTHER_EFFECT:
            Button(0, 0x19);
            break;
        case END_OTHER_TRACK:
            Button(0, 0x31);
            break;
        case END_OFFLINE:
            effects[0].isOffline = true;
            break;
        case END_REMOVED:
            effects.erase(effects.begin());
            break;
        case END_TRACK_REMOVED:
            fakeReaper.tracks.erase(fakeReaper.tracks.begin());
            break;
        case END_MODE:
            Button(0, PLUGIN);
            break;
        default:
            break;
        }
    }

    // Moves the fader on while it is held, and lets it go.
    void ExpectNoVolumeWhileHeld(bool hasSensor)
    {
        for (int position = 4000; position < 16000; position += 1000)
        {
            Fader(0, 8, position);
        }
        EXPECT_EQ(1., fakeReaper.master.volume);
        TakeOutput(0);
        if (hasSensor)
        {
            Button(0, TOUCH, RELEASE);
        }
        Wait(4.);
        EXPECT_EQ("", MasterName());
        EXPECT_EQ(1., fakeReaper.master.volume);
    }
};

static std::string GetEndName(const ::testing::TestParamInfo<int>& end)
{
    const char* names[] = {"OtherEffect", "OtherTrack", "Offline", "Removed", "TrackRemoved", "Mode"};
    return names[end.param];
}

INSTANTIATE_TEST_SUITE_P(LastTouched, LastTouchedEnds, ::testing::Range(0, (int)END_COUNT), GetEndName);

TEST_P(LastTouchedRows, OnlyOneMasterFaderControlsTheParameter)
{
    const TouchRow row = GetParam();
    StartTouched(row.types);
    Touch(0, 0, 2);
    Wait(1.);
    for (int isFlipped = 0; isFlipped < 2; isFlipped++)
    {
        if (isFlipped)
        {
            Button(row.parameter, 0x32);
        }
        for (int unit = 0; unit < (int)units.size(); unit++)
        {
            SCOPED_TRACE(unit);
            EXPECT_EQ(unit == row.parameter ? "P3" : "", MasterName(unit));
            Parameter(0, 0, 2)->value = 0.5;
            fakeReaper.master.volume = 1.;
            fakeReaper.master.pan = 0.;
            MoveMaster(unit, 1000);
            EXPECT_EQ(unit == row.parameter, Value(0, 0, 2) < 0.1);
            EXPECT_EQ(unit == row.master, fakeReaper.master.volume < 0.1);
            EXPECT_EQ(0., fakeReaper.master.pan);
        }
    }
    TakeOutput(row.parameter);
    Parameter(0, 0, 2)->value = 1.;
    Wait(1.);
    EXPECT_EQ(16383, LastFader(TakeOutput(row.parameter), 8));

    Button((int)units.size() - 1, 0x28); // no unit is in plug-in mode anymore
    Wait(1.);
    EXPECT_EQ("", MasterName(row.parameter));
    if (row.master >= 0)
    {
        EXPECT_EQ(0, LastFader(TakeOutput(row.parameter), 8)) << "down";
    }
}

TEST_F(LastTouched, OnlyTheSettingOfItsOwnUnitCounts)
{
    ResetFakeReaper(64);
    api = ImportApi();
    AddToRow('M');
    AddToRow('M', LAST_TOUCHED);
    ShowTracks();
    Track(0)->isSelected = true;
    Track(0)->effects = {MakeWhole()};
    Button(1, PLUGIN);
    Touch(0, 0, 2);
    EXPECT_EQ("", MasterName(0));
    EXPECT_FALSE(Controls(0, &fakeReaper.master));
    ExpectVolume(1);
}

TEST_P(LastTouchedEnds, TheFaderGoesBackToTheVolume)
{
    StartTouched("M");
    Parameter(0, 0, 2)->value = 0.;
    Touch(0, 0, 2);
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 8));
    EndControl();
    Wait(1.);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));
    ExpectVolume();
}

TEST_F(LastTouched, AFlippedFaderGoesBackToThePan)
{
    StartTouched("MX");
    Button(0, 0x32);
    Touch(0, 0, 2);
    Parameter(0, 0, 2)->value = 0.;
    Wait(1.);
    EXPECT_EQ(0, LastFader(TakeOutput(0), 8));
    SelectEffect(1);
    Wait(1.);
    EXPECT_EQ(8192, LastFader(TakeOutput(0), 8));
}

TEST_F(LastTouched, AMotorThatWaitsForTheVolumeGoesToTheParameter)
{
    StartTouched("M");
    units[0]->SetSurfaceVolume(GetMasterTrack(nullptr), 0.001);
    RunUnits();
    fakeReaper.now += 0.399;
    RunUnits();
    TouchFakeParameter(0, 0, 2);
    fakeReaper.now += 0.002; // the motor would go to the volume now
    RunUnits();
    Wait(1.);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(1, CountFaderMoves(messages, 8));
    EXPECT_EQ(8192, LastFader(messages, 8));
}

TEST_F(LastTouched, TheTouchIsRemembered)
{
    StartTouched("M");
    Touch(0, 0, 2);
    SelectEffect(1);
    EXPECT_EQ("", MasterName());
    SelectEffect(0);
    EXPECT_EQ("P3", MasterName());
    Track(0)->effects[0].isOffline = true;
    Wait(0.1);
    EXPECT_EQ("", MasterName());
    Track(0)->effects[0].isOffline = false;
    Wait(0.1);
    EXPECT_EQ("P3", MasterName());
    std::swap(Track(0)->effects[0], Track(0)->effects[1]);
    Wait(0.1);
    EXPECT_EQ("P3", MasterName()) << "the effects were moved";

    SelectEffect(0);
    Touch(0, 0, 4);
    EXPECT_EQ("P5", MasterName());
    SelectEffect(1);
    EXPECT_EQ("", MasterName()) << "only the last one is remembered";
}

TEST_F(LastTouched, TouchesInOtherEffectsAreIgnored)
{
    StartTouched("M");
    Touch(0, 0, 2);
    Touch(0, 1, 4);
    Touch(1, 0, 5);
    EXPECT_EQ("P3", MasterName());
    SelectEffect(1);
    EXPECT_EQ("", MasterName());
    SelectEffect(0);
    EXPECT_EQ("P3", MasterName());
}

TEST_F(LastTouched, ATouchFromBeforeTheEffectIsShownCounts)
{
    StartTouched("M");
    Button(0, PLUGIN);
    Touch(0, 0, 2);
    ExpectVolume();
    Button(0, PLUGIN);
    EXPECT_EQ("P3", MasterName());

    TouchFakeParameter(1, 0, 4);
    ClickFakeEffect(1, 0); // a knob of the other effect, which the unit follows
    Wait(0.1);
    EXPECT_EQ("P5", MasterName());
}

TEST_F(LastTouched, EffectsThatCanNotBeShownAreIgnored)
{
    StartTouched("M");
    MediaTrack* track = GetFakeTrack(0);
    const FakeTouch touches[] = {
        {track, {},  0,         0, 2}, // the first effect of an item
        {track, {}, -1, 0x1000000, 2}, // an input effect
        {track, {}, -1, 0x2000005, 2}, // in a container
    };
    for (const FakeTouch& touch : touches)
    {
        fakeReaper.touch = touch;
        Wait(0.1);
        ExpectVolume();
    }
}

TEST_F(LastTouched, EffectsOnTheMasterTrackWork)
{
    StartTouched("M");
    SetOnlyTrackSelected(GetMasterTrack(nullptr));
    fakeReaper.touch = {GetMasterTrack(nullptr), fakeReaper.master.effects[0].guid, -1, 0, 2};
    Wait(0.1);
    EXPECT_EQ("P3", MasterName());
    MoveMaster(0, 0);
    EXPECT_EQ(0., GetNormalized(fakeReaper.master.effects[0].parameters[2]));
    EXPECT_EQ(1., fakeReaper.master.volume);
}

TEST_F(LastTouched, AnotherProjectHasItsOwnTouch)
{
    StartTouched("M");
    Touch(0, 0, 2);
    Encoder(0, 0, 1); // REAPER's answer is now P1
    Wait(4.);
    fakeReaper.project = 2;
    Wait(0.1);
    ExpectVolume();
    fakeReaper.project = 1;
    Wait(0.1);
    EXPECT_EQ("P3", MasterName());

    fakeReaper.touch.item = 0; // an effect on an item
    Wait(0.1);
    Touch(0, 0, 0);
    EXPECT_EQ("P1", MasterName()) << "now in REAPER";
}

TEST_F(LastTouched, OlderVersionsKeepTheVolume)
{
    StartTouched("M");
    GetTouchedOrFocusedFX = nullptr;
    Touch(0, 0, 2);
    ExpectVolume();
}

TEST_F(LastTouched, BypassIsIgnored)
{
    StartTouched("M");
    Parameter(0, 0, 9)->name = "Ohitus"; // translated
    MediaTrack* track = GetFakeTrack(0);
    TrackFX_SetEnabled(track, 0, false); // clicked in the window
    Wait(0.1);
    EXPECT_EQ(9, fakeReaper.touch.parameter);
    ExpectVolume();
    Touch(0, 0, 2);
    TrackFX_SetEnabled(track, 0, true);
    Wait(0.1);
    EXPECT_EQ("P3", MasterName());
    TouchFakeParameter(1, 0, 0);
    TrackFX_SetPresetByIndex(track, 0, -2);
    Wait(0.1);
    EXPECT_EQ(9, fakeReaper.touch.parameter);
    EXPECT_EQ("P3", MasterName());
    Track(0)->effects[0].isOffline = true; // REAPER doesn't tell the number of the bypass now
    Wait(0.1);
    Track(0)->effects[0].isOffline = false;
    Wait(0.1);
    EXPECT_EQ("P3", MasterName());
    Touch(0, 0, 10);
    EXPECT_EQ("Wet", MasterName());
}

// REAPER counts all of these as a touch.
TEST_F(LastTouched, ChangesOnTheUnitsDoNotCount)
{
    for (const char* row : {"M", "MM", "MX"})
    {
        SCOPED_TRACE(row);
        StartTouched(row);
        int last = (int)units.size() - 1; // is in plug-in mode
        Touch(0, 0, 2);
        Fader(last, 0, 9000);
        EXPECT_EQ("P3", MasterName());
        Encoder(last, 4, 3);
        EXPECT_EQ("P3", MasterName());
        Wait(4.); // both are released
        EXPECT_FALSE(Parameter(0, 0, 0)->isHeld);
        EXPECT_NE(2, fakeReaper.touch.parameter);
        EXPECT_EQ("P3", MasterName());
        for (int mute = 0x10; mute < 0x13; mute++)
        {
            Button(last, mute);
            Wait(0.1);
            EXPECT_EQ("P3", MasterName());
        }
        MoveMaster(0, 5000);
        Wait(4.);
        EXPECT_EQ("P3", MasterName());
        Touch(0, 0, 0);
        EXPECT_EQ("P1", MasterName()) << "touched in REAPER after the unit had moved it";
        TearDown();
    }
}

TEST_F(LastTouched, ChangesOnTheUnitDoNotCountWhenTheEffectIsShownLater)
{
    StartTouched("M");
    Encoder(0, 0, 1);
    Wait(4.);
    EXPECT_EQ(0, fakeReaper.touch.parameter);
    EXPECT_EQ("", MasterName());
    SelectEffect(1);
    SelectEffect(0);
    EXPECT_EQ("", MasterName());
    Button(0, PLUGIN);
    Button(0, PLUGIN);
    EXPECT_EQ("", MasterName());

    Encoder(0, 1, 1); // is released when the unit goes to another effect
    SelectEffect(1);
    SelectEffect(0);
    EXPECT_EQ("", MasterName());

    Encoder(0, 4, 1);
    Encoder(0, 3, 1);
    delete units[0]; // as after a change of the settings; releases the parameters in their order
    units.clear();
    EXPECT_EQ(4, fakeReaper.touch.parameter);
    AddToRow('M', LAST_TOUCHED);
    ShowTracks();
    Button(0, PLUGIN);
    Wait(0.1);
    EXPECT_EQ("", MasterName());
}

TEST_F(LastTouched, ChangesOnTheUnitDoNotCountWhenTheOptionIsTurnedOnLater)
{
    StartTouched("M", 0);
    Encoder(0, 3, 1);
    delete units[0];
    units.clear();
    AddToRow('M', LAST_TOUCHED);
    ShowTracks();
    Button(0, PLUGIN);
    Wait(0.1);
    EXPECT_EQ("", MasterName());
    Touch(0, 0, 2);
    EXPECT_EQ("P3", MasterName());
}

TEST_F(LastTouched, ChangesRightBeforeTheUnitIsDeletedDoNotCount)
{
    static std::vector<IReaperControlSurface*>* deleted = nullptr;
    deleted = &units;
    StartTouched("M");
    api.map(0, 0x59, 40000, false);
    fakeReaper.onCommand = []
    {
        fakeReaper.surfaces.clear();
        for (IReaperControlSurface* unit : *deleted)
        {
            delete unit;
        }
        deleted->clear();
    };
    fakeReaper.pendingInput[0] = {
        {0xb0, 0x13,  0x01},
        {0x90, 0x59, PRESS},
    };
    RunRealtime(units[0]);
    EXPECT_EQ(3, fakeReaper.touch.parameter);
    fakeReaper.pendingInput.clear();
    AddToRow('M', LAST_TOUCHED);
    ShowTracks();
    Button(0, PLUGIN);
    Wait(0.1);
    EXPECT_EQ("", MasterName());
}

TEST_F(LastTouched, AWindowThatTheUnitClosesDoesNotCount)
{
    StartTouched("M", LAST_TOUCHED | 16);
    SelectEffect(2);
    TrackFX_SetEQParam(GetFakeTrack(0), 2, 2, 0, 1, 0.4, true); // by a script
    Touch(0, 2, 0);
    SelectEffect(1);
    EXPECT_EQ(4, fakeReaper.touch.parameter) << "the gain of band 2, when ReaEQ closes";
    SelectEffect(2);
    EXPECT_EQ("Freq-Low Shelf", MasterName());
}

TEST_F(LastTouched, ATouchRightBeforeAChangeOnAUnitCounts)
{
    for (const char* row : {"M", "MX", "XM"}) // the units run from left to right
    {
        SCOPED_TRACE(row);
        StartTouched(row);
        int master = row[0] == 'X' ? 1 : 0;
        for (int unit = 0; unit < (int)units.size(); unit++)
        {
            Touch(0, 0, 2);
            TouchFakeParameter(0, 0, 4); // since the last RunUnits()
            if (unit == master)
            {
                MoveMaster(unit, 9000);
            }
            else
            {
                Encoder(unit, 0, 1);
            }
            Wait(4.);
            EXPECT_EQ("P5", MasterName(master)) << unit;
        }
        TearDown();
    }
}

TEST_F(LastTouched, WorksWithAnEq)
{
    StartTouched("M");
    SelectEffect(2);
    int gain = FindParameter(Track(0)->effects[2], "Gain-Band 2");
    Touch(0, 2, gain);
    EXPECT_EQ("Gain-Band 2", MasterName());
    Encoder(0, 0, 1);  // frequency
    Encoder(0, 3, 1);  // type
    Encoder(0, 7, -1); // off
    Fader(0, 2, 9000); // gain of another band
    Button(0, 0x05);   // the unused band
    Encoder(0, 7, 1);  // adds it
    Wait(4.);
    EXPECT_EQ(6u, Track(0)->effects[2].bandTypes.size());
    EXPECT_EQ("Gain-Band 2", MasterName());
    MoveMaster(0, 0);
    EXPECT_EQ(0., GetNormalized(Track(0)->effects[2].parameters[gain]));
    EXPECT_EQ(1., fakeReaper.master.volume);
}

TEST_F(LastTouched, AnInsertedEqStartsWithTheVolume)
{
    StartTouched("M");
    Touch(0, 0, 2);
    Track(0)->effects.pop_back();
    Button(0, 0x2c);
    Wait(4.);
    EXPECT_EQ(3u, Track(0)->effects.size());
    ExpectVolume();
    SelectEffect(0);
    EXPECT_EQ("P3", MasterName());
}

TEST_P(LastTouchedEnds, AHeldFaderNeverChangesTheVolume)
{
    StartTouched("M");
    Touch(0, 0, 2);
    Button(0, TOUCH, PRESS);
    Fader(0, 8, 3000);
    EndControl();
    ExpectNoVolumeWhileHeld(true);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));
}

TEST_P(LastTouchedEnds, AFaderThatMovedNeverChangesTheVolume)
{
    StartTouched("M");
    Touch(0, 0, 2);
    Fader(0, 8, 3000); // no sensor tells when it is let go
    EndControl();
    ExpectNoVolumeWhileHeld(false);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));
}

TEST_P(LastTouchedEnds, WithoutMotorsAHeldFaderNeverChangesTheVolume)
{
    for (int isAway = 0; isAway < 2; isAway++)
    {
        SCOPED_TRACE(isAway);
        StartTouched("M", LAST_TOUCHED | 8);
        Touch(0, 0, 2);
        Button(0, TOUCH, PRESS);
        Fader(0, 8, 9000);
        Fader(0, 8, 3000);
        EXPECT_LT(Value(0, 0, 2), 0.2);
        if (isAway)
        {
            Parameter(0, 0, 2)->value = 0.9; // by automation
        }
        EndControl();
        ExpectNoVolumeWhileHeld(true);
        TearDown();
    }
}

TEST_F(LastTouched, AHeldFaderKeepsItsParameterWhenAnotherIsTouched)
{
    StartTouched("M");
    Touch(0, 0, 2);
    Button(0, TOUCH, PRESS);
    Touch(0, 0, 4);
    Fader(0, 8, 0);
    EXPECT_EQ(0., Value(0, 0, 2));
    EXPECT_EQ(0.5, Value(0, 0, 4));
    Button(0, TOUCH, RELEASE);
    Wait(0.1);
    EXPECT_EQ("P5", MasterName());
}

// Units can send moves shortly after the release, before the motor has arrived.
TEST_F(LastTouched, MovesAfterTheReleaseDoNotChangeWhatComesNext)
{
    const Bytes select = {0x90, 0x19, PRESS}; // another effect
    const Bytes release = {0x90, TOUCH, RELEASE};
    const Bytes move = {0xe8, 0x00, 0x08};
    for (const char* row : {"M", "MM"})
    {
        for (int isSameBatch = 0; isSameBatch < 2; isSameBatch++)
        {
            SCOPED_TRACE(row + std::to_string(isSameBatch));
            StartTouched(row);
            int last = (int)units.size() - 1;
            Touch(0, 0, 2);
            Button(0, TOUCH, PRESS);
            Fader(0, 8, 3000);
            Receive(last, select);
            if (isSameBatch)
            {
                ReceiveAtOnce(0, {release, move, move});
            }
            else
            {
                Receive(0, release);
            }
            fakeReaper.now -= 0.98; // 20 ms after the release, as Receive() waits a second
            Receive(0, move);
            EXPECT_EQ("", MasterName());
            EXPECT_EQ(1., fakeReaper.master.volume);
            Wait(1.);
            EXPECT_EQ(last ? 0 : UNITY, LastFader(TakeOutput(0), 8));

            // From there to a parameter
            Button(0, TOUCH, PRESS);
            Touch(0, 1, 4);
            Fader(0, 8, 3000);
            fakeReaper.master.volume = 1.;
            if (isSameBatch)
            {
                ReceiveAtOnce(0, {release, move, move});
            }
            else
            {
                Receive(0, release);
            }
            double volume = fakeReaper.master.volume;
            fakeReaper.now -= 0.98; // 20 ms after the release
            Receive(0, move);
            EXPECT_EQ("P5", MasterName());
            EXPECT_EQ(0.5, Value(0, 1, 4));
            EXPECT_EQ(volume, fakeReaper.master.volume);
            Wait(1.);
            EXPECT_EQ(8192, LastFader(TakeOutput(0), 8));

            Button(0, TOUCH, PRESS);
            TakeOutput(0);
            Fader(0, 8, 9000);
            EXPECT_NEAR(9000 / 16383., Value(0, 1, 4), 1e-6) << "touched again";
            EXPECT_EQ(9000, LastFader(TakeOutput(0), 8));
            TearDown();
        }
    }
}

// A reset makes the unit forget its touches, but the hand can still be on the fader.
TEST_F(LastTouched, AResetWhileTheFaderIsHeldDoesNotChangeTheVolume)
{
    for (int hasMotors = 0; hasMotors < 2; hasMotors++)
    {
        for (int hasSensor = 0; hasSensor < 2; hasSensor++)
        {
            SCOPED_TRACE(std::to_string(hasMotors) + std::to_string(hasSensor));
            StartTouched("M", hasMotors ? LAST_TOUCHED : LAST_TOUCHED | 8);
            Touch(0, 0, 2);
            if (hasSensor)
            {
                Button(0, TOUCH, PRESS);
            }
            Fader(0, 8, 9000);
            Fader(0, 8, 3000);
            EXPECT_LT(Value(0, 0, 2), 0.2);
            Button(0, 0x19); // another effect
            api.reset(0);
            Wait(0.5);
            Fader(0, 8, 9000);
            Fader(0, 8, 16383);
            EXPECT_EQ(1., fakeReaper.master.volume);
            TakeOutput(0);
            if (hasSensor)
            {
                Button(0, TOUCH, RELEASE);
            }
            Wait(4.);
            EXPECT_EQ(hasMotors ? UNITY : -1, LastFader(TakeOutput(0), 8));
            ExpectVolume();
            TearDown();
        }
    }
}

TEST_F(LastTouched, AResetByAScriptThatEndsDoesNotChangeTheVolume)
{
    for (int hasMotors = 0; hasMotors < 2; hasMotors++)
    {
        SCOPED_TRACE(hasMotors);
        StartTouched("M", hasMotors ? LAST_TOUCHED : LAST_TOUCHED | 8);
        api.setDefault(0, false);
        Button(0, TOUCH, PRESS);
        Fader(0, 8, 3000);
        api.reset(0);
        api.setDefault(0, true);
        Wait(1.);
        Fader(0, 8, 9000);
        Fader(0, 8, 16383);
        EXPECT_EQ(1., fakeReaper.master.volume);
        Button(0, TOUCH, RELEASE);
        Wait(1.);
        ExpectVolume();
        TearDown();
    }
}

TEST_F(LastTouched, WithoutASensorMovesCountOnceTheMotorHadTime)
{
    StartTouched("M");
    Touch(0, 0, 2);
    Fader(0, 8, 3000);
    Button(0, 0x19);
    fakeReaper.now += 1.99; // counts as held for three seconds after the move
    RunUnits();
    TakeOutput(0);
    fakeReaper.now += 0.02;
    RunUnits();
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));
    fakeReaper.now -= 0.95; // the move comes after 50 ms, before the motor has arrived
    Fader(0, 8, 4000);
    EXPECT_EQ(1., fakeReaper.master.volume);
    Wait(1.);
    EXPECT_EQ(UNITY, LastFader(TakeOutput(0), 8));
    Fader(0, 8, 0);
    EXPECT_NEAR(0.001, fakeReaper.master.volume, 1e-6);
}

TEST_F(LastTouched, WithoutMotorsMovesAfterTheReleaseHaveToReachTheValue)
{
    for (const char* row : {"M", "MM"})
    {
        SCOPED_TRACE(row);
        StartTouched(row, LAST_TOUCHED | 8);
        int last = (int)units.size() - 1;
        Touch(0, 0, 2);
        Button(0, TOUCH, PRESS);
        Fader(0, 8, 9000);
        Fader(0, 8, 3000);
        EXPECT_LT(Value(0, 0, 2), 0.2);
        TakeOutput(0);
        Button(last, 0x19);
        ReceiveAtOnce(
            0,
            {
                {0x90, TOUCH, RELEASE},
                {0xe8,  0x00,    0x10},
        }
        );
        Fader(0, 8, 1000);
        EXPECT_EQ(1., fakeReaper.master.volume);
        EXPECT_EQ("", MasterName());
        Fader(0, 8, 16383);
        EXPECT_EQ(1., fakeReaper.master.volume) << "not touched again";
        Fader(0, 8, 1000);
        Button(0, TOUCH, PRESS);
        Fader(0, 8, 2000);
        EXPECT_EQ(1., fakeReaper.master.volume);
        Fader(0, 8, 16383);
        EXPECT_EQ(last == 0, fakeReaper.master.volume > 1.) << "reached it";
        Button(0, TOUCH, RELEASE);

        fakeReaper.master.volume = 1.;
        Touch(0, 1, 4);
        EXPECT_EQ("P5", MasterName());
        Button(0, TOUCH, PRESS);
        Fader(0, 8, 12000);
        EXPECT_EQ(0.5, Value(0, 1, 4));
        Fader(0, 8, 8000);
        EXPECT_NEAR(8000 / 16383., Value(0, 1, 4), 1e-6);
        EXPECT_EQ(1., fakeReaper.master.volume);
        EXPECT_EQ(8000, LastFader(TakeOutput(0), 8)) << "only the moves of the user";
        TearDown();
    }
}

// Only a script can set this up.
TEST_F(LastTouched, TheFaderFollowsItsOwnUnitWhenTwoShowEffects)
{
    StartRow("MM", LAST_TOUCHED);
    Track(0)->isSelected = true;
    Track(0)->effects = {MakeWhole(), MakeWhole()};
    api.setOption(2, 0xff); // the modes are for all units
    Button(1, PLUGIN);
    EXPECT_EQ(4, GetMode(0));
    EXPECT_EQ(4, GetMode(1));
    Button(1, 0x19);
    Touch(0, 1, 4);
    EXPECT_EQ("", MasterName(0)) << "shown by the other unit";
    Touch(0, 0, 2);
    EXPECT_EQ("P3", MasterName(0));
    EXPECT_EQ("", MasterName(1));
    Encoder(1, 0, 1);
    Wait(4.);
    EXPECT_EQ("P3", MasterName(0));
    ExpectVolume(1);
}

TEST_F(LastTouched, AFaderHeldWithinOneUpdateNeverChangesTheVolume)
{
    const Bytes move = {0xe8, 0x00, 0x20};
    for (const char* row : {"M", "MX"})
    {
        SCOPED_TRACE(row);
        StartTouched(row);
        Touch(0, 0, 2);
        std::vector<Bytes> events = {
            {0x90, TOUCH, PRESS},
            move,
        };
        if (units.size() == 1)
        {
            events = {
                {0x90,  TOUCH, PRESS},
                {0x90,   0x19, PRESS},
                move,
                {0x90, PLUGIN, PRESS},
                move,
            };
        }
        else
        {
            fakeReaper.pendingInput[1] = {
                {0x90, PLUGIN, PRESS},
            };
        }
        ReceiveAtOnce(0, events);
        Fader(0, 8, 5000);
        EXPECT_EQ(1., fakeReaper.master.volume);
        Button(0, TOUCH, RELEASE);
        Wait(1.);
        ExpectVolume();
        TearDown();
    }
}

TEST_F(LastTouched, TouchingTheFaderTouchesNoTrack)
{
    StartTouched("M");
    Touch(0, 0, 2);
    MediaTrack* master = GetMasterTrack(nullptr);
    Button(0, TOUCH, PRESS);
    Fader(0, 8, 3000);
    EXPECT_FALSE(units[0]->GetTouchState(master, 0));
    EXPECT_FALSE(units[0]->GetTouchState(master, 1));
    EXPECT_TRUE(Parameter(0, 0, 2)->isHeld);
    Wait(5.);
    EXPECT_TRUE(Parameter(0, 0, 2)->isHeld);
    Button(0, TOUCH, RELEASE);
    EXPECT_FALSE(Parameter(0, 0, 2)->isHeld) << "REAPER hears of it";
}

TEST_F(LastTouched, TheParameterIsReleasedWhateverEndsTheControl)
{
    for (int end = 0; end < 3; end++)
    {
        SCOPED_TRACE(end);
        StartTouched("M");
        Touch(0, 0, 2);
        Button(0, TOUCH, PRESS);
        Fader(0, 8, 3000);
        if (end == 0)
        {
            Button(0, PLUGIN);
            Button(0, TOUCH, RELEASE);
        }
        else if (end == 1)
        {
            api.setDefault(0, false);
            RunUnits();
            EXPECT_EQ("", MasterName());
        }
        else
        {
            delete units[0];
            units.clear();
            fakeReaper.surfaces.clear();
        }
        EXPECT_FALSE(Parameter(0, 0, 2)->isHeld);
        TearDown();
    }
}

TEST_F(LastTouched, AParameterOnTwoFadersIsReleasedAfterTheLast)
{
    StartTouched("MX");
    Touch(0, 0, 2);
    Button(0, TOUCH, PRESS);
    Fader(0, 8, 3000);
    Button(1, 0x6a, PRESS);
    Fader(1, 2, 4000);
    Button(0, TOUCH, RELEASE);
    EXPECT_TRUE(Parameter(0, 0, 2)->isHeld);
    Button(0, TOUCH, PRESS);
    Fader(0, 8, 3000);
    Button(1, 0x6a, RELEASE);
    EXPECT_TRUE(Parameter(0, 0, 2)->isHeld);
    Button(0, TOUCH, RELEASE);
    EXPECT_FALSE(Parameter(0, 0, 2)->isHeld);
}

TEST_F(LastTouched, AScriptGetsTheFaderAndGivesItBack)
{
    StartTouched("M");
    Touch(0, 0, 2);
    api.setDefault(0, false);
    MoveMaster(0, 3000);
    EXPECT_EQ(0.5, Value(0, 0, 2));
    EXPECT_EQ("", MasterName());
    api.setDefault(0, true);
    Wait(0.1);
    EXPECT_EQ("P3", MasterName());
}

TEST_F(LastTouched, WithoutMotorsTheFaderHasToReachTheValue)
{
    StartTouched("M", LAST_TOUCHED | 8);
    Fader(0, 8, 14000);
    Wait(4.);
    Touch(0, 0, 2);
    EXPECT_EQ("0.50 v", GetFaderText(0, 8));
    Fader(0, 8, 12000);
    EXPECT_EQ(0.5, Value(0, 0, 2));
    Fader(0, 8, 8000);
    EXPECT_NEAR(8000 / 16383., Value(0, 0, 2), 1e-6);
    Fader(0, 8, 3000);
    EXPECT_NEAR(3000 / 16383., Value(0, 0, 2), 1e-6);
    EXPECT_EQ(1., fakeReaper.master.volume);

    Button(0, PLUGIN);
    Wait(4.);
    EXPECT_EQ("0.0 ^", GetFaderText(0, 8));
    Fader(0, 8, 9000);
    EXPECT_EQ(1., fakeReaper.master.volume);
    Fader(0, 8, 14000);
    EXPECT_GT(fakeReaper.master.volume, 1.);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(14000, LastFader(messages, 8)) << "only the moves of the user";
}

TEST_F(LastTouched, TheOutputTrackComesBack)
{
    StartTouched("M");
    Track(40)->name = "mcu live";
    TrackList_UpdateAllExternalSurfaces();
    Touch(0, 0, 2);
    MoveMaster(0, 0);
    EXPECT_EQ(1., Track(40)->volume);
    Button(0, PLUGIN);
    Wait(0.1);
    MoveMaster(0, 0);
    EXPECT_NEAR(0.001, Track(40)->volume, 1e-6);
    EXPECT_EQ(1., fakeReaper.master.volume);
}

TEST_F(LastTouched, ScriptsReadTheNamesOfTheFaders)
{
    StartTouched("M");
    EXPECT_EQ("P1", GetFaderName(0, 0));
    EXPECT_EQ("P8", GetFaderName(0, 7));
    Parameter(0, 0, 2)->name = "A name longer than a strip";
    Touch(0, 0, 2);
    EXPECT_EQ("A name longer than a strip", MasterName());
    EXPECT_EQ("", GetFaderName(0, 9)) << "the MCU has no such fader";
    SelectEffect(2);
    EXPECT_EQ("Gain", GetFaderName(0, 0));
    EXPECT_EQ("", GetFaderName(0, 7)) << "an unused band";
    Button(0, PLUGIN);
    EXPECT_EQ("", GetFaderName(0, 0)) << "a track";

    char text[8] = "x";
    EXPECT_EQ(-1, api.getFaderName(1, 8, text, sizeof(text)));
    EXPECT_STREQ("", text);
    EXPECT_EQ(-1, api.getFaderName(0, 16, text, sizeof(text)));
    EXPECT_EQ(-1, api.getFaderName(0, -1, text, sizeof(text)));
    Button(0, PLUGIN);
    SelectEffect(0);
    EXPECT_EQ(26, api.getFaderName(0, 8, text, sizeof(text)));
    EXPECT_STREQ("A name ", text);
}

// Calls from ReaScript, which REAPER makes through the APIvararg_ functions

static void* CallFromScript(const std::string& name, std::vector<void*> arguments)
{
    typedef void* (*Function)(void** arguments, int count);
    Function function = (Function)fakeReaper.registered["APIvararg_MCULive_" + name];
    if (!function)
    {
        ADD_FAILURE() << name << " is not registered";
        return nullptr;
    }
    return function(arguments.data(), (int)arguments.size());
}

TEST_F(Surface, ReaScriptsCallTheFunctions)
{
    StartTwoUnits();
    void* unit = (void*)1;
    void* fader = (void*)2;
    void* linear = nullptr;
    double value = 0.5;
    EXPECT_EQ((void*)8192, CallFromScript("SetFaderValue", {unit, fader, &value, linear}));
    EXPECT_EQ(8192, LastFader(TakeOutput(1), 2));
    Fader(1, 2, 1000);
    EXPECT_EQ(&value, CallFromScript("GetFaderValue", {unit, fader, nullptr, &value}));
    EXPECT_EQ(1000., value);
}

TEST_F(Surface, ReaScriptsCanCallEveryFunctionThatIsDefined)
{
    StartOneUnit();
    const std::string prefix = "APIdef_MCULive_";
    const std::map<std::string, void*> registered = fakeReaper.registered;
    int functionCount = 0;
    for (const auto& entry : registered)
    {
        if (entry.first.compare(0, prefix.size(), prefix))
        {
            continue;
        }
        const char* result = (const char*)entry.second;
        std::string types = result + strlen(result) + 1;
        int neededCount = 1 + (int)std::count(types.begin(), types.end(), ',') + (strcmp(result, "double") ? 0 : 1);
        std::string name = entry.first.substr(prefix.size());
        EXPECT_EQ(nullptr, CallFromScript(name, std::vector<void*>(neededCount - 1))) << name << " needs more";
        functionCount++;
    }
    EXPECT_EQ(24, functionCount);
}
