#include "equalizer.h"
#include "testing/fake_equalizers.h"

#include <gtest/gtest.h>

using namespace ReaMCULive;

// One EQ on track 1, after another effect
class EqualizerTest : public ::testing::Test
{
protected:
    Equalizer equalizer = {};

    void Start(const FakeEffect& effect)
    {
        ResetFakeReaper(1);
        FakeEffect other;
        other.guid.Data1 = 1;
        other.identifier = "C:\\Program Files\\REAPER (x64)\\Plugins\\FX\\reacomp.dll<1919247213";
        other.name = "VST: ReaComp (Cockos)";
        fakeReaper.tracks[0]->effects = {other, effect};
        DescribeEq(&equalizer, GetFakeTrack(0), 1);
    }

    static FakeEffect* Effect()
    {
        return &fakeReaper.tracks[0]->effects[1];
    }

    static double Raw(const std::string& name)
    {
        return GetParameter(Effect(), name)->value;
    }

    static void SetRaw(const std::string& name, double value)
    {
        GetParameter(Effect(), name)->value = value;
    }

    EqControl Control(int band, int control)
    {
        return {GetFakeTrack(0), 1, &equalizer, band, control};
    }

    bool Has(int band, int control)
    {
        EqControl eq = Control(band, control);
        return HasEqControl(&eq);
    }

    double Position(int band, int control)
    {
        EqControl eq = Control(band, control);
        return GetEqPosition(&eq);
    }

    std::string Text(int band, int control)
    {
        EqControl eq = Control(band, control);
        char text[EQ_TEXT_SIZE] = "";
        if (HasEqControl(&eq))
        {
            GetEqText(&eq, text);
        }
        return text;
    }

    // The texts of the eight V-Pots
    std::string Texts(int band)
    {
        std::string texts;
        for (int control = 0; control < EQ_CONTROL_COUNT; control++)
        {
            texts += (control ? "|" : "") + Text(band, control);
        }
        return texts;
    }

    std::string Names(int band)
    {
        std::string names;
        for (int i = 0; i < EQ_CONTROL_COUNT; i++)
        {
            EqControl eq = Control(band, i);
            char text[EQ_TEXT_SIZE] = "";
            if (HasEqControl(&eq))
            {
                GetEqControlName(&eq, text);
            }
            names += (i ? "|" : "") + std::string(text);
        }
        return names;
    }

    void Turn(int band, int control, int steps)
    {
        EqControl eq = Control(band, control);
        TurnEqControl(&eq, steps);
        DescribeEq(&equalizer, GetFakeTrack(0), 1);
    }

    void SetGain(int band, double position)
    {
        EqControl eq = Control(band, EQ_GAIN);
        SetEqGain(&eq, position);
    }

    // Turns on band 1 at 1000 Hz.
    void StartProQ4()
    {
        Start(MakeProQ4());
        SetRaw("Band 1 Used", 1.);
    }

    void StartReEq2()
    {
        Start(MakeReEq2());
        SetRaw("Filter1 Mode", 2.);
        SetRaw("Filter1 Gain", 0.);
    }

    // Any of the EQs, with band 1 in use
    void StartWithBand(int index)
    {
        if (index == 0)
        {
            Start(MakeReaEq());
        }
        else if (index == 1)
        {
            StartProQ4();
        }
        else
        {
            StartReEq2();
        }
    }
};

TEST_F(EqualizerTest, FindsTheEqsByTheirIdentifier)
{
    Start(MakeReaEq());
    EXPECT_EQ(EQ_REAEQ, equalizer.kind);
    Start(MakeProQ4());
    EXPECT_EQ(EQ_PRO_Q_4, equalizer.kind);
    EXPECT_EQ(24, equalizer.bandCount);
    Start(MakeReEq2());
    EXPECT_EQ(EQ_REEQ2, equalizer.kind);
    EXPECT_EQ(16, equalizer.bandCount);

    // With another name and folder
    FakeEffect renamed = MakeReEq2();
    renamed.name = "JS: My EQ";
    renamed.identifier = "ReJJ/Equalizer/ReEQ2.jsfx";
    Start(renamed);
    EXPECT_EQ(EQ_REEQ2, equalizer.kind);

    renamed.identifier = "ReEQ/ReEQ.jsfx"; // the older one
    Start(renamed);
    EXPECT_EQ(EQ_NONE, equalizer.kind);
    EXPECT_EQ(-1, FindEq(GetFakeTrack(0)));
    fakeReaper.tracks[0]->effects.push_back(MakeProQ4());
    fakeReaper.tracks[0]->effects.push_back(MakeReaEq());
    EXPECT_EQ(2, FindEq(GetFakeTrack(0)));
}

TEST_F(EqualizerTest, OfflineEqIsKnownByItsNameAndHasNoBands)
{
    for (const FakeEffect& effect : {MakeReaEq(), MakeProQ4(), MakeReEq2()})
    {
        Start(effect);
        int kind = equalizer.kind;
        Effect()->isOffline = true;
        DescribeEq(&equalizer, GetFakeTrack(0), 1);
        EXPECT_EQ(kind, equalizer.kind);
        EXPECT_EQ(0, equalizer.bandCount);
        EXPECT_FALSE(Has(0, EQ_FREQUENCY));
        EXPECT_FALSE(Has(0, EQ_ON));
        EXPECT_EQ(1, FindEq(GetFakeTrack(0)));
    }
}

TEST_F(EqualizerTest, ReaEqShowsItsBands)
{
    Start(MakeReaEq());
    EXPECT_EQ("100|0.0|0.80|LoShlf||||On", Texts(0));
    EXPECT_EQ("Freq|Gain|BW|Type||||Band 1", Names(0));
    EXPECT_EQ("300|0.0|2.00|Bell||||On", Texts(1));
    EXPECT_EQ("1k|0.0|2.00|Bell||||On", Texts(2));
    EXPECT_EQ("5k|0.0|0.80|HiShlf||||On", Texts(3));
    EXPECT_EQ("100||2.00|LoCut||||Off", Texts(4)) << "a cut has no gain";
    EXPECT_EQ("|||||||Unused", Texts(5)) << "a band to add";
    EXPECT_EQ("|||||||Band 6", Names(5));
    EXPECT_EQ("|||||||", Texts(6));
    EXPECT_EQ(6, equalizer.bandCount);

    // As REAPER shows them: 158.9 Hz, 5332.2 Hz and 13161.4 Hz, and -12.0, -28.0 and 9.5 dB
    SetRaw("Freq-Band 2", 0.2);
    EXPECT_EQ("159", Text(1, EQ_FREQUENCY));
    SetRaw("Freq-Band 2", 0.75);
    EXPECT_EQ("5.33k", Text(1, EQ_FREQUENCY));
    SetRaw("Freq-Band 2", 0.9);
    EXPECT_EQ("13.2k", Text(1, EQ_FREQUENCY));
    SetRaw("Gain-Band 2", 0.0625);
    EXPECT_EQ("-12.0", Text(1, EQ_GAIN));
    SetRaw("Gain-Band 2", 0.01);
    EXPECT_EQ("-28.0", Text(1, EQ_GAIN));
    SetRaw("Gain-Band 2", 0.75);
    EXPECT_EQ("9.5", Text(1, EQ_GAIN));
    SetRaw("Gain-Band 2", 0.);
    EXPECT_EQ("-inf", Text(1, EQ_GAIN));
}

TEST_F(EqualizerTest, ReaEqBandsThatTheUserAddedAreShown)
{
    FakeEffect effect = MakeReaEq();
    effect.bandTypes = {6, 7, 5, 9, 10};
    Start(effect);
    EXPECT_EQ("Notch", Text(0, EQ_TYPE));
    EXPECT_EQ("BPass", Text(1, EQ_TYPE));
    EXPECT_EQ("APass", Text(2, EQ_TYPE));
    EXPECT_EQ("BellA", Text(3, EQ_TYPE));
    EXPECT_EQ("ParBP", Text(4, EQ_TYPE));
    const bool hasGain[] = {false, false, false, true, false};
    for (int i = 0; i < 5; i++)
    {
        EXPECT_EQ(hasGain[i], Has(i, EQ_GAIN)) << i;
    }
    Effect()->bandTypes[0] = 3;
    EXPECT_EQ("HiCut", Text(0, EQ_TYPE));
}

TEST_F(EqualizerTest, ProQ4ShowsItsBands)
{
    StartProQ4();
    EXPECT_EQ("1k|0.0|1.00|Bell|12|0.0|-20.0|On", Texts(0));
    EXPECT_EQ("Freq|Gain|Q|Type|Slope|Range|Thresh|Band 1", Names(0));
    EXPECT_EQ("|||||||Unused", Texts(23));
    EXPECT_EQ("|||||||Band24", Names(23));

    // As Pro-Q 4 shows them: 74.008 Hz, 2716.3 Hz, -30, 12 and 0.109, 9.146, 27.66
    SetRaw("Band 1 Frequency", 0.25);
    EXPECT_EQ("74", Text(0, EQ_FREQUENCY));
    SetRaw("Band 1 Frequency", 0.7);
    EXPECT_EQ("2.72k", Text(0, EQ_FREQUENCY));
    SetRaw("Band 1 Gain", 0.);
    EXPECT_EQ("-30.0", Text(0, EQ_GAIN));
    SetRaw("Band 1 Gain", 0.7);
    EXPECT_EQ("12.0", Text(0, EQ_GAIN));
    SetRaw("Band 1 Q", 0.2);
    EXPECT_EQ("0.11", Text(0, EQ_Q));
    SetRaw("Band 1 Q", 0.8);
    EXPECT_EQ("9.15", Text(0, EQ_Q));
    SetRaw("Band 1 Q", 0.95);
    EXPECT_EQ("27.7", Text(0, EQ_Q));
    SetRaw("Band 1 Slope", 1.);
    EXPECT_EQ("Brick", Text(0, EQ_SLOPE));
    SetRaw("Band 1 Threshold", 1.);
    EXPECT_EQ("Auto", Text(0, EQ_THRESHOLD));
    SetRaw("Band 1 Enabled", 0.);
    EXPECT_EQ("Off", Text(0, EQ_ON));

    const char* types[] = {"Bell", "LoShlf", "LoCut", "HiShlf", "HiCut", "Notch", "BPass", "Tilt", "FlatT", "APass"};
    const bool hasGain[] = {true, true, false, true, false, false, false, true, true, false};
    for (int i = 0; i < 10; i++)
    {
        SetRaw("Band 1 Shape", i / 9.);
        EXPECT_EQ(types[i], Text(0, EQ_TYPE));
        EXPECT_EQ(hasGain[i], Has(0, EQ_GAIN)) << types[i];
        EXPECT_EQ(hasGain[i], Has(0, EQ_DYNAMIC_RANGE)) << types[i];
        EXPECT_EQ(hasGain[i], Has(0, EQ_THRESHOLD)) << types[i];
        EXPECT_TRUE(Has(0, EQ_SLOPE)) << types[i];
    }
}

TEST_F(EqualizerTest, NumbersOfThePluginCanHaveADecimalComma)
{
    StartProQ4();
    FakeParameter* threshold = Effect()->parameters.data() + FindParameter(*Effect(), "Band 1 Threshold");
    threshold->format = [](double) -> std::string
    {
        return "-20,5 dB";
    };
    EXPECT_EQ("-20.5", Text(0, EQ_THRESHOLD));
    threshold->format = [](double) -> std::string
    {
        return " -0,46 dB";
    };
    EXPECT_EQ("-0.5", Text(0, EQ_THRESHOLD));
    threshold->format = [](double) -> std::string
    {
        return "+3.2dB";
    };
    EXPECT_EQ("3.2", Text(0, EQ_THRESHOLD));
    threshold->format = [](double) -> std::string
    {
        return "-inf";
    };
    EXPECT_EQ("-inf", Text(0, EQ_THRESHOLD));
}

TEST_F(EqualizerTest, ReEq2ShowsUnits)
{
    StartReEq2();
    EXPECT_EQ("500|0.0|0.71|Bell||0.0|-24.0|On", Texts(0)) << "the dynamics are off";
    EXPECT_EQ("Freq|Gain|Q|Type||Range|Thresh|Band 1", Names(0));
    EXPECT_EQ("|||||||Unused", Texts(1));

    // The scales are in ReEQ2.jsfx: 0 is 10 Hz and 100 is 22050 Hz, and the Q goes from 0.1 to 40.
    SetRaw("Filter1 Frequency", 0.);
    EXPECT_EQ("10", Text(0, EQ_FREQUENCY));
    SetRaw("Filter1 Frequency", 100.);
    EXPECT_EQ("22.1k", Text(0, EQ_FREQUENCY));
    SetRaw("Filter1 Q", 0.);
    EXPECT_EQ("0.10", Text(0, EQ_Q));
    SetRaw("Filter1 Q", 100.);
    EXPECT_EQ("40.0", Text(0, EQ_Q));
    SetRaw("Filter1 Gain", -18.);
    EXPECT_EQ("-18.0", Text(0, EQ_GAIN));
    SetRaw("Filter1 Dynamic", 1.);
    EXPECT_EQ("-6.0", Text(0, EQ_DYNAMIC_RANGE));
    SetRaw("Filter1 Mode", 1.);
    EXPECT_EQ("Off", Text(0, EQ_ON));

    // Step 0 is 6 dB per octave and step 19 is 120.
    SetRaw("Filter1 Type", 2.);
    EXPECT_EQ("22.1k||40.0|LoCut|6|||Off", Texts(0));
    SetRaw("Filter1 Slope", 3.);
    EXPECT_EQ("24", Text(0, EQ_SLOPE));
    SetRaw("Filter1 Slope", 19.);
    EXPECT_EQ("120", Text(0, EQ_SLOPE));

    const char* types[] = {
        "Bell",
        "LoCutL",
        "LoCut",
        "LoShlf",
        "HiShlf",
        "HiCutL",
        "HiCut",
        "Notch",
        "BPass",
        "Tilt",
        "Pultec",
        "APass",
        "VintLo",
        "VintHi",
    };
    const std::string cuts = "LoCutL LoCut HiCutL HiCut";
    const std::string withoutGain = cuts + " Notch BPass APass";
    const std::string dynamic = "Bell LoShlf HiShlf";
    for (int i = 0; i < 14; i++)
    {
        SetRaw("Filter1 Type", i);
        EXPECT_EQ(types[i], Text(0, EQ_TYPE));
        EXPECT_EQ(cuts.find(types[i]) != std::string::npos, Has(0, EQ_SLOPE)) << types[i];
        EXPECT_EQ(withoutGain.find(types[i]) == std::string::npos, Has(0, EQ_GAIN)) << types[i];
        EXPECT_EQ(dynamic.find(types[i]) != std::string::npos, Has(0, EQ_DYNAMIC_RANGE)) << types[i];
    }
}

TEST_F(EqualizerTest, GainPositionIsTheSameForAllEqs)
{
    for (int i = 0; i < 3; i++)
    {
        StartWithBand(i);
        SetGain(0, 0.);
        EXPECT_EQ("-12.0", Text(0, EQ_GAIN)) << i;
        EXPECT_NEAR(0., Position(0, EQ_GAIN), 1e-3) << i;
        SetGain(0, 0.5);
        EXPECT_EQ("0.0", Text(0, EQ_GAIN)) << i;
        EXPECT_NEAR(0.5, Position(0, EQ_GAIN), 1e-3) << i;
        SetGain(0, 1.);
        EXPECT_EQ("12.0", Text(0, EQ_GAIN)) << i;
        EXPECT_NEAR(1., Position(0, EQ_GAIN), 1e-3) << i;
    }
    EXPECT_NEAR(12., Raw("Filter1 Gain"), 1e-9);

    Start(MakeReaEq());
    SetGain(1, 0.);
    EXPECT_NEAR(0.0628, Raw("Gain-Band 2"), 1e-4) << "a quarter of the amplitude";
    StartProQ4();
    SetGain(0, 1.);
    EXPECT_NEAR(0.7, Raw("Band 1 Gain"), 1e-9);
    SetRaw("Band 1 Gain", 1.);
    EXPECT_EQ(1., Position(0, EQ_GAIN)) << "30 dB is outside the range";
}

TEST_F(EqualizerTest, GainTurnsInHalfDecibelsAndNeverJumps)
{
    StartProQ4();
    Turn(0, EQ_GAIN, 1);
    EXPECT_EQ("0.5", Text(0, EQ_GAIN));
    Turn(0, EQ_GAIN, -8);
    EXPECT_EQ("-3.5", Text(0, EQ_GAIN));
    Turn(0, EQ_GAIN, -60);
    EXPECT_EQ("-12.0", Text(0, EQ_GAIN));

    SetRaw("Band 1 Gain", 1.);
    Turn(0, EQ_GAIN, 1);
    EXPECT_EQ("30.0", Text(0, EQ_GAIN)) << "is outside the range already";
    Turn(0, EQ_GAIN, -1);
    EXPECT_EQ("29.5", Text(0, EQ_GAIN));
}

TEST_F(EqualizerTest, FrequencyAndQTurnInSmallSteps)
{
    StartProQ4();
    Turn(0, EQ_FREQUENCY, 2);
    EXPECT_NEAR(0.58518845796585, Raw("Band 1 Frequency"), 1e-9);
    Turn(0, EQ_Q, -200);
    EXPECT_EQ(0., Raw("Band 1 Q"));
    StartReEq2();
    Turn(0, EQ_FREQUENCY, 1);
    EXPECT_NEAR(51.33, Raw("Filter1 Frequency"), 1e-6);
    Turn(0, EQ_FREQUENCY, 200);
    EXPECT_EQ(104., Raw("Filter1 Frequency"));
}

TEST_F(EqualizerTest, TypesTurnInTheSameOrderInAllEqs)
{
    const char* order[] = {"LoCut", "LoShlf", "Bell", "HiShlf", "HiCut", "Notch", "BPass"};
    for (int i = 0; i < 3; i++)
    {
        StartWithBand(i);
        Turn(0, EQ_TYPE, -20);
        for (const char* type : order)
        {
            EXPECT_EQ(type, Text(0, EQ_TYPE)) << i;
            Turn(0, EQ_TYPE, 1);
        }
        Turn(0, EQ_TYPE, 20);
        EXPECT_EQ(1., Position(0, EQ_TYPE)) << i;
    }
}

TEST_F(EqualizerTest, SlopeTurnsToTheNextCommonValue)
{
    StartProQ4();
    const char* slopes[] = {"18", "24", "30", "36", "48", "72", "96", "Brick", "Brick"};
    for (const char* slope : slopes)
    {
        Turn(0, EQ_SLOPE, 1);
        EXPECT_EQ(slope, Text(0, EQ_SLOPE));
    }
    SetRaw("Band 1 Slope", 0.22);
    Turn(0, EQ_SLOPE, 1);
    EXPECT_EQ("18", Text(0, EQ_SLOPE));

    StartReEq2();
    SetRaw("Filter1 Type", 6.);
    Turn(0, EQ_SLOPE, 1);
    EXPECT_EQ("12", Text(0, EQ_SLOPE));
}

TEST_F(EqualizerTest, OnlyTheRangeSwitchesTheDynamicsOn)
{
    StartReEq2();
    Turn(0, EQ_THRESHOLD, -4);
    EXPECT_EQ("-28.0", Text(0, EQ_THRESHOLD));
    EXPECT_EQ(0., Raw("Filter1 Dynamic")) << "the unused -6 dB would be heard at once";
    Turn(0, EQ_DYNAMIC_RANGE, -2);
    EXPECT_EQ(1., Raw("Filter1 Dynamic"));
    EXPECT_NEAR(-1., Raw("Filter1 Dynamic Range"), 1e-9) << "from 0, not from the unused -6 dB";
    EXPECT_FALSE(GetParameter(Effect(), "Filter1 Dynamic")->isHeld) << "leaves automation alone";

    StartProQ4();
    SetRaw("Band 1 Dynamics Enabled", 0.);
    SetRaw("Band 1 Dynamic Range", 0.2);
    EXPECT_EQ("0.0", Text(0, EQ_DYNAMIC_RANGE));
    EXPECT_NEAR(0.5, Position(0, EQ_DYNAMIC_RANGE), 1e-9);
    Turn(0, EQ_DYNAMIC_RANGE, -12);
    EXPECT_EQ("-6.0", Text(0, EQ_DYNAMIC_RANGE));
    EXPECT_EQ(1., Raw("Band 1 Dynamics Enabled"));

    SetRaw("Band 1 Dynamics Auto", 0.);
    EXPECT_EQ("Auto", Text(0, EQ_THRESHOLD));
    Turn(0, EQ_THRESHOLD, -3);
    EXPECT_EQ("-23.0", Text(0, EQ_THRESHOLD));
    EXPECT_EQ(1., Raw("Band 1 Dynamics Auto"));
}

TEST_F(EqualizerTest, BandsAreSwitchedOffAndOn)
{
    const char* switches[] = {"", "Band 1 Enabled", "Filter1 Mode"};
    for (int i = 0; i < 3; i++)
    {
        StartWithBand(i);
        Turn(0, EQ_ON, -1);
        EXPECT_EQ("Off", Text(0, EQ_ON)) << i;
        EXPECT_EQ(0., Position(0, EQ_ON)) << i;
        EXPECT_TRUE(Has(0, EQ_FREQUENCY)) << "is still there";
        if (i == 0)
        {
            EXPECT_FALSE(Effect()->areBandsOn[0]);
        }
        else
        {
            EXPECT_EQ(i - 1., Raw(switches[i]));
        }
        Turn(0, EQ_ON, 1);
        EXPECT_EQ("On", Text(0, EQ_ON)) << i;
        EXPECT_EQ(1., Position(0, EQ_ON)) << i;
    }
}

TEST_F(EqualizerTest, TurningOnAnUnusedBandAddsABellThatDoesNotChangeTheSound)
{
    Start(MakeReaEq());
    Turn(5, EQ_ON, -1);
    EXPECT_EQ(5u, Effect()->bandTypes.size()) << "only turning it on adds it";
    Turn(5, EQ_ON, 1);
    EXPECT_EQ((std::vector<int>{0, 8, 8, 1, 4, 8}), Effect()->bandTypes);
    EXPECT_EQ("1k|0.0|2.00|Bell||||On", Texts(5));
    EXPECT_EQ("Unused", Text(6, EQ_ON));
    SetGain(5, 1.);
    EXPECT_EQ("12.0", Text(5, EQ_GAIN));

    Start(MakeProQ4());
    SetRaw("Band 9 Shape", 2. / 9.); // left from a band that was removed
    SetRaw("Band 9 Gain", 0.7);
    SetRaw("Band 9 Dynamic Range", 0.2);
    SetRaw("Band 9 Enabled", 0.);
    Turn(8, EQ_ON, -1);
    EXPECT_EQ(0., Raw("Band 9 Used"));
    Turn(8, EQ_ON, 1);
    EXPECT_EQ("1k|0.0|1.00|Bell|12|0.0|-20.0|On", Texts(8));

    Start(MakeReEq2()); // the first band starts with 8 dB
    Turn(0, EQ_ON, 1);
    EXPECT_EQ("500|0.0|0.71|Bell||0.0|-24.0|On", Texts(0));
}

TEST_F(EqualizerTest, ReaperNoticesChangesOfReaEqSettings)
{
    Start(MakeReaEq());
    const int controls[] = {EQ_TYPE, EQ_ON};
    for (int control : controls)
    {
        for (int band = 0; band < 6; band++)
        {
            Turn(band, control, control == EQ_ON && band < 5 ? -1 : 1);
            EXPECT_FALSE(Effect()->hasHiddenChange) << "there is an undo step";
        }
    }
    EXPECT_EQ(6u, Effect()->bandTypes.size());

    int setCount = Effect()->setCount;
    Turn(6, EQ_ON, -1); // is unused
    Turn(5, EQ_ON, 1);  // is on
    Turn(0, EQ_TYPE, -20);
    setCount++;
    Turn(0, EQ_TYPE, -1); // is the first type
    EXPECT_EQ(setCount, Effect()->setCount) << "no undo step without a change";
    for (const FakeParameter& parameter : Effect()->parameters)
    {
        EXPECT_FALSE(parameter.isHeld) << parameter.name;
    }
    EXPECT_EQ(1., Raw("Global Gain"));
}

TEST_F(EqualizerTest, ParametersAreThoseOfReaper)
{
    Start(MakeReaEq());
    EqControl control = Control(1, EQ_Q);
    EXPECT_EQ(5, GetEqParameter(&control));
    control = Control(1, EQ_TYPE);
    EXPECT_EQ(-1, GetEqParameter(&control)) << "a setting of ReaEQ";
    Start(MakeReEq2());
    control = Control(6, EQ_THRESHOLD);
    EXPECT_EQ(FindParameter(*Effect(), "Filter7 Dynamic Threshold"), GetEqParameter(&control));
    control = Control(6, EQ_ON);
    EXPECT_EQ(FindParameter(*Effect(), "Filter7 Mode"), GetEqParameter(&control));
}

TEST_F(EqualizerTest, InsertedEqsHaveTheSameEightBands)
{
    const FakeEffect effects[] = {MakeReaEq(), MakeProQ4(), MakeReEq2()};
    const char* bands[] = {
        "80 LoCut Off",
        "100 LoShlf On",
        "250 Bell On",
        "800 Bell On",
        "2.5k Bell On",
        "5k Bell On",
        "10k HiShlf On",
        "16k HiCut Off",
    };
    for (int kind = EQ_REAEQ; kind <= EQ_REEQ2; kind++)
    {
        ResetFakeReaper(1);
        fakeReaper.tracks[0]->effects = {MakeReEq2()};
        fakeReaper.installedEffects = {effects[kind - 1]};
        ASSERT_EQ(1, InsertEq(GetFakeTrack(0), kind));
        EXPECT_EQ(1u, fakeReaper.undoPoints.size()) << "one step";
        EXPECT_EQ(0, fakeReaper.undoBlockDepth);
        EXPECT_TRUE(Effect()->isEnabled);
        DescribeEq(&equalizer, GetFakeTrack(0), 1);
        ASSERT_EQ(kind, equalizer.kind);
        for (int i = 0; i < 8; i++)
        {
            std::string band = Text(i, EQ_FREQUENCY) + " " + Text(i, EQ_TYPE) + " " + Text(i, EQ_ON);
            EXPECT_EQ(bands[i], band) << GetEqKindName(kind);
            EXPECT_TRUE(!Has(i, EQ_GAIN) || Text(i, EQ_GAIN) == "0.0");
            EXPECT_TRUE(!Has(i, EQ_SLOPE) || Text(i, EQ_SLOPE) == "12");
            EXPECT_TRUE(!Has(i, EQ_DYNAMIC_RANGE) || Text(i, EQ_DYNAMIC_RANGE) == "0.0");
        }
        EXPECT_EQ("Unused", Text(8, EQ_ON));
        for (const FakeParameter& parameter : Effect()->parameters)
        {
            EXPECT_FALSE(parameter.isHeld) << parameter.name;
        }
        for (int i = 1; i < 7; i++)
        {
            SetGain(i, 0.75);
            EXPECT_EQ("6.0", Text(i, EQ_GAIN)) << GetEqKindName(kind) << " " << i;
        }
    }
}

TEST_F(EqualizerTest, RenamedEqsAreInsertedByTheirIdentifier)
{
    ResetFakeReaper(1);
    FakeEffect effect = MakeProQ4();
    effect.name = "VST3: My EQ";
    effect.searches = {"VST:<934538646"};
    fakeReaper.installedEffects = {effect};
    EXPECT_EQ(0, InsertEq(GetFakeTrack(0), EQ_PRO_Q_4));
}

TEST_F(EqualizerTest, InsertedEqsIgnoreTheDefaultPresetOfTheUser)
{
    ResetFakeReaper(1);
    FakeEffect proQ4 = MakeProQ4();
    fakeReaper.factoryEffects = {proQ4};
    GetParameter(&proQ4, "Band 9 Used")->value = 1.;
    GetParameter(&proQ4, "Band 9 Gain")->value = 1.;
    GetParameter(&proQ4, "Band 3 Dynamic Range")->value = 0.;
    fakeReaper.installedEffects = {proQ4};
    fakeReaper.tracks[0]->effects = {FakeEffect()};
    ASSERT_EQ(1, InsertEq(GetFakeTrack(0), EQ_PRO_Q_4));
    DescribeEq(&equalizer, GetFakeTrack(0), 1);
    EXPECT_EQ("Unused", Text(8, EQ_ON));
    EXPECT_EQ("0.0", Text(2, EQ_DYNAMIC_RANGE));
}

TEST_F(EqualizerTest, NothingIsInsertedWhenTheEqIsNotInstalled)
{
    ResetFakeReaper(1);
    fakeReaper.installedEffects = {MakeReaEq()};
    EXPECT_EQ(-1, InsertEq(GetFakeTrack(0), EQ_PRO_Q_4));

    // REAPER can still list a JSFX whose file is gone, and then adds one without parameters.
    FakeEffect missing = MakeReEq2();
    missing.parameters.resize(2);
    fakeReaper.installedEffects = {missing};
    EXPECT_EQ(-1, InsertEq(GetFakeTrack(0), EQ_REEQ2));
    EXPECT_EQ(0u, fakeReaper.tracks[0]->effects.size());
    EXPECT_EQ(0u, fakeReaper.undoPoints.size());
}
