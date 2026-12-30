#include "testing/fake_reaper.h"
//
#include "csurf.h"

#include <gtest/gtest.h>

#include <chrono>
#include <math.h>
#include <string.h>

#include <reaper_plugin_functions.h>

#define PRESS   0x7f
#define RELEASE 0
#define UNITY   13653 // fader position of 0 dB on the fake's volume curve

// The registered script functions
struct ScriptApi
{
    int (*getButtonValue)(int, int);
    int (*getDevice)(int, int);
    int (*getDisplay)(int, char*, int);
    double (*getEncoderValue)(int, int, int);
    int (*getFaderText)(int, int, char*, int);
    double (*getFaderValue)(int, int, int);
    int (*getMidiMessage)(int, int, int*, int*, int*, int*, char*, int);
    int (*getMode)(int, bool*);
    int (*map)(int, int, int, bool);
    int (*reset)(int);
    int (*sendMidiMessage)(int, int, int, int, const char*, int);
    int (*setButtonPassthrough)(int, int, bool);
    int (*setButtonPressOnly)(int, int, bool);
    int (*setButtonValue)(int, int, int);
    void (*setDefault)(int, bool);
    void (*setDisplay)(int, int, const char*, int);
    int (*setEncoderValue)(int, int, double, int);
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
    Import(&api.getEncoderValue, "API_MCULive_GetEncoderValue");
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

    void Start(std::vector<std::string> configs, int trackCount = 64)
    {
        ResetFakeReaper(trackCount);
        api = ImportApi();
        for (const std::string& config : configs)
        {
            const reaper_csurf_reg_t* type = units.empty() ? &ReaMCULive::csurf_mcu_reg : &ReaMCULive::csurf_mcuex_reg;
            int errors = 0;
            units.push_back(type->create(type->type_string, config.c_str(), &errors));
            EXPECT_EQ(0, errors);
        }
        fakeReaper.surfaces = units;
        TrackList_UpdateAllExternalSurfaces();
        Run();
        for (int i = 0; i < (int)units.size(); i++)
            TakeOutput(i);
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
        Run();
    }

    void TearDown() override
    {
        fakeReaper.surfaces.clear();
        for (IReaperControlSurface* unit : units)
            delete unit;
    }

    void Run()
    {
        for (IReaperControlSurface* unit : units)
            RunRealtime(unit);
    }

    void Receive(int unit, Bytes bytes)
    {
        fakeReaper.pendingInput[unit].push_back(bytes);
        fakeReaper.now += 1.; // too slow for a double click
        Run();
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
    std::vector<Bytes> TakeOutput(int unit)
    {
        const Bytes marker = {0x90, 0x7f, 0x55};
        api.setButtonValue(unit, 0x7f, 0x55);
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
            messages.pop_back();
        return messages;
    }

    InputMessage GetMessage(int device, int index)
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

    std::string GetDisplay(int device)
    {
        char text[1024] = "";
        EXPECT_EQ(112, api.getDisplay(device, text, sizeof(text)));
        EXPECT_EQ(112u, strlen(text));
        return text;
    }

    std::string GetFaderText(int device, int fader)
    {
        char text[1024] = "";
        int length = api.getFaderText(device, fader, text, sizeof(text));
        EXPECT_EQ((int)strlen(text), length);
        return text;
    }

    int GetMode(int device)
    {
        bool isFlip = false;
        return api.getMode(device, &isFlip);
    }

    bool IsFlipped(int device)
    {
        bool isFlip = false;
        api.getMode(device, &isFlip);
        return isFlip;
    }

    // The seven characters of a strip, on the first or second row
    std::string GetStripText(int device, int row, int strip)
    {
        return GetDisplay(device).substr(row * 56 + strip * 7, 7);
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
        if (message.size() == 3 && message[0] == status && message[1] == data1)
            value = message[2];
    return value;
}

static int LastFader(const std::vector<Bytes>& messages, int fader)
{
    int value = -1;
    for (const Bytes& message : messages)
        if (message[0] == 0xe0 + fader)
            value = message[1] | message[2] << 7;
    return value;
}

static std::string LastText(const std::vector<Bytes>& messages, int position)
{
    std::string text;
    for (const Bytes& message : messages)
        if (message.size() > 8 && message[5] == 0x12 && message[6] == position)
            text = std::string(message.begin() + 7, message.end() - 1);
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
        EXPECT_EQ(-1, api.getMode(device, &isFlip));
        EXPECT_FALSE(isFlip);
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
            continue;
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
    Run();
    EXPECT_EQ(2, fakeReaper.arrowCount);
    Button(0, 0x60, RELEASE);
    fakeReaper.now += 1.;
    Run();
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
    Run();
    fakeReaper.now += 1.;
    Run();
    EXPECT_EQ(16383, LastFader(TakeOutput(0), 1));
}

TEST_F(Surface, TouchModeIgnoresAndRestoresUntouchedFaders)
{
    Start({"0 9 0 0 1"});
    Fader(0, 0, 0);
    EXPECT_EQ(1., Track(0)->volume);
    TakeOutput(0);
    fakeReaper.now += 1.;
    Run();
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

TEST_F(Surface, MasterFaderReturnsToTheMasterWhenTheOutputTrackIsDeleted)
{
    StartOneUnit(20);
    Track(10)->name = "mcu live";
    TrackList_UpdateAllExternalSurfaces();
    fakeReaper.tracks.erase(fakeReaper.tracks.begin() + 10);
    Fader(0, 8, 0);
    EXPECT_NEAR(0.001, fakeReaper.master.volume, 1e-6);
}

// Motors

static int CountFaderMoves(const std::vector<Bytes>& messages, int fader)
{
    int count = 0;
    for (const Bytes& message : messages)
        if (message[0] == 0xe0 + fader)
            count++;
    return count;
}

TEST_F(Surface, MotorsWaitUntilAValueSettles)
{
    StartOneUnit();
    for (int i = 0; i < 20; i++)
    {
        units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.5 + 0.02 * i);
        fakeReaper.now += 0.1;
        Run();
    }
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 0));

    units[0]->SetSurfaceVolume(GetFakeTrack(0), pow(10., 12. / 20.));
    Run();
    fakeReaper.now += 0.39;
    Run();
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 0));
    fakeReaper.now += 0.02;
    Run();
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
        units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.5 + 0.02 * i);
        Run();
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
    Run();
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 1.);
    fakeReaper.now += 1.;
    Run();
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
    Run();
    EXPECT_EQ(0, CountFaderMoves(TakeOutput(0), 1));
}

TEST_F(Surface, MotorsDoNotPullAgainstAHand)
{
    StartOneUnit();
    Button(0, 0x68, PRESS);
    units[0]->SetSurfaceVolume(GetFakeTrack(0), 0.001);
    fakeReaper.now += 5.;
    Run();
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
        if ((message[0] & 0xf0) == 0xe0)
            count++;
    return count;
}

static double VolumeAt(int faderPosition)
{
    return pow(10., (faderPosition / 16383. * 72. - 60.) / 20.); // the fake's curve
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
        Run();
        EXPECT_EQ(hasMotors[i] ? 1 : 0, CountAllFaderMoves(TakeOutput(i))) << i;
    }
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
        Button(0, button);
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
        Run();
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
                Run();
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
    EXPECT_NEAR(1. - 3000 / 8191.5, Track(0)->pan, 1e-6);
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
    EXPECT_NEAR(1. - 7000 / 8191.5, Track(0)->sends[0].pan, 1e-6);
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
    Run();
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
    Fader(0, 8, UNITY);
    Track(10)->volume = 0.001;
    MediaTrack* master = GetMasterTrack(nullptr);
    EXPECT_FALSE(units[0]->GetTouchState(master, 0)) << "away from the output track";
    fakeReaper.tracks.erase(fakeReaper.tracks.begin() + 10);
    EXPECT_TRUE(units[0]->GetTouchState(master, 0)) << "before the next Run()";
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
    Run();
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
        {   0.,  "0.0 v"},
        { -99.9, "-99.9v"},
        {-120.3, "-120 v"},
        {-150.,  "-inf v"}
    };
    for (int i = 0; i < 4; i++)
    {
        Track(0)->volume = pow(10., cases[i].db / 20.);
        EXPECT_EQ(cases[i].text, GetFaderText(0, 0));
    }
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
        for (int i = 1; i < (int)message.size() - 1; i++)
            EXPECT_LT(message[i], 0x80);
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
    Run();
    EXPECT_EQ(-1, LastValue(TakeOutput(0), 0xb0, 0x40));
    fakeReaper.now += 2.;
    Run();
    EXPECT_EQ('0', LastValue(TakeOutput(0), 0xb0, 0x40));
}

// The strips whose values on the second row were sent
static int CountValueTexts(const std::vector<Bytes>& messages)
{
    int count = 0;
    for (const Bytes& message : messages)
        if (message.size() > 8 && message[5] == 0x12 && message[6] >= 56)
            count += ((int)message.size() - 8) / 7;
    return count;
}

TEST_F(Surface, SecondRowShowsTheValuesOnTheEncoders)
{
    StartOneUnit(9);
    AddSend(0, 8, 0.5); // panned 0.25 to the right
    Track(0)->pan = -0.5;
    fakeReaper.now += 1.;
    Run();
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
    Run();
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    EXPECT_EQ("25R    ", GetStripText(0, 1, 0));
    Button(0, 0x32);
    Run();
    EXPECT_EQ("-6.0   ", GetStripText(0, 1, 0));
}

TEST_F(Surface, SecondRowChangesTogetherWithTheTracks)
{
    StartOneUnit(9);
    Track(8)->pan = 1.;
    api.setDisplay(0, 56, "Hello  Hello", 14);
    fakeReaper.pendingInput[0].push_back({0x90, 0x2f, PRESS});
    fakeReaper.now += 0.04;
    Run();
    fakeReaper.now += 0.04;
    Run();
    EXPECT_EQ("100R   ", GetStripText(0, 1, 0));
    EXPECT_EQ("       ", GetStripText(0, 1, 1)) << "no track";
}

TEST_F(Surface, NamesAndValuesReturnAfterAScriptOrAReset)
{
    StartOneUnit();
    api.setDefault(0, false);
    api.setDisplay(0, 0, "Hello", 112);
    api.setDefault(0, true);
    Run();
    fakeReaper.now += 0.04;
    Run();
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    EXPECT_EQ("C      ", GetStripText(0, 1, 0));

    api.reset(0);
    Run();
    fakeReaper.now += 0.04;
    Run();
    EXPECT_EQ("Track  ", GetStripText(0, 0, 0));
    EXPECT_EQ("C      ", GetStripText(0, 1, 0));

    fakeReaper.refreshCount = 0;
    api.setDefault(0, true); // as it was
    Run();
    EXPECT_EQ(0, fakeReaper.refreshCount);
}

TEST_F(Surface, SecondRowSendsOnlyChangesAndNotMoreThanFiveTimesASecond)
{
    StartOneUnit();
    fakeReaper.now += 10.;
    Run();
    EXPECT_EQ(0, CountValueTexts(TakeOutput(0)));

    for (int i = 0; i < 100; i++) // one second of pan automation on one track
    {
        Track(3)->pan = i / 100.;
        fakeReaper.now += 0.01;
        Run();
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
    Run();
    EXPECT_EQ("Hello  ", GetStripText(0, 1, 0));
    Track(0)->pan = 1.;
    fakeReaper.now += 1.;
    Run();
    EXPECT_EQ("100R   ", GetStripText(0, 1, 0));

    api.setDefault(0, false);
    api.setDisplay(0, 56, "Hello", 7);
    Track(0)->pan = 0.;
    fakeReaper.now += 1.;
    Run();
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
        { -150.,   "-inf"}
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
    EXPECT_EQ("0.0", GetFaderText(0, 8)) << "before the next Run()";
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

TEST_F(Surface, SeveralChangesInOneRunRefreshOnce)
{
    StartOneUnit();
    fakeReaper.refreshCount = 0;
    for (int button = 1; button < 6; button++)
        fakeReaper.pendingInput[0].push_back({0x90, (unsigned char)button, PRESS});
    Run();
    EXPECT_EQ(1, fakeReaper.refreshCount);
}

// Transport buttons

TEST_F(Surface, TransportButtonsHaveLiveFunctions)
{
    StartOneUnit();
    AddSend(0, 20, 0.5);
    Track(20)->isSelected = true;

    Button(0, 0x5e);
    EXPECT_EQ(std::vector<int>{1134}, fakeReaper.commands) << "tap tempo";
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

TEST_F(Surface, ForwardAndRecordDoNothing)
{
    StartOneUnit();
    Button(0, 0x5c);
    Button(0, 0x5f);
    EXPECT_EQ(std::vector<int>(), fakeReaper.commands);
    EXPECT_EQ(0, fakeReaper.jogSteps);
    std::vector<Bytes> messages = TakeOutput(0);
    EXPECT_EQ(-1, LastValue(messages, 0x90, 0x29)) << "the mode stays";
    EXPECT_EQ(-1, LastValue(messages, 0x90, 0x32)) << "flip stays";
}

TEST_F(Surface, TransportButtonsAreNotPassedToActions)
{
    StartOneUnit();
    const int buttons[] = {0x54, 0x55, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f};
    for (int button : buttons)
        Button(0, button);
    EXPECT_EQ(std::vector<Bytes>(), fakeReaper.actionEvents);
    Button(0, 0x56); // cycle
    EXPECT_EQ(
        (std::vector<Bytes>{
            {0xbf, 0x56, 0}
    }),
        fakeReaper.actionEvents
    );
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
    Run();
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
    Run();
    EXPECT_EQ(-1, LastFader(TakeOutput(0), 0));
    index = 2;
    units[0]->Extended(CSURF_EXT_SETSENDVOLUME, GetFakeTrack(0), &index, &volume);
    fakeReaper.now += 1.;
    Run();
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
