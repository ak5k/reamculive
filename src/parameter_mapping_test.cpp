#include "parameter_mapping.h"
#include "testing/fake_reaper.h"

#include <gtest/gtest.h>

#include <reaper_plugin_functions.h>

using namespace ReaMCULive;

#define REACOMP "C:\\Program Files\\REAPER (x64)\\Plugins\\FX\\reacomp.dll<1919247213"
#define VOLUME  "utility/volume" // a JSFX

class ParameterMappingTest : public ::testing::Test
{
protected:
    void SetUp() override
    {
        ResetFakeReaper(0);
    }

    static void Map(const char* identifier, int control, int number, int parameter)
    {
        ParameterMapping mapping = {};
        LoadMapping(&mapping, identifier);
        mapping.parameters[control][number] = parameter;
        SaveMapping(&mapping, identifier);
    }

    static int Get(const char* identifier, int control, int number)
    {
        ParameterMapping mapping = {};
        LoadMapping(&mapping, identifier);
        return GetMappedParameter(&mapping, control, number);
    }
};

TEST_F(ParameterMappingTest, MappingsOfEachPluginAreKeptAfterARestart)
{
    Map(REACOMP, CONTROL_FADER, 0, 4);
    Map(REACOMP, CONTROL_ENCODER, 2, 9);
    Map(REACOMP, CONTROL_ENCODER, 63, 0);
    Map(VOLUME, CONTROL_FADER, 0, 1);
    for (int i = 0; i < 2; i++)
    {
        SCOPED_TRACE(i);
        EXPECT_EQ(4, Get(REACOMP, CONTROL_FADER, 0));
        EXPECT_EQ(9, Get(REACOMP, CONTROL_ENCODER, 2));
        EXPECT_EQ(0, Get(REACOMP, CONTROL_ENCODER, 63));
        EXPECT_EQ(-1, Get(REACOMP, CONTROL_ENCODER, 0)) << "only its fader is mapped";
        EXPECT_EQ(1, Get(VOLUME, CONTROL_FADER, 0));
        EXPECT_EQ(-1, Get(VOLUME, CONTROL_ENCODER, 2));
        EXPECT_EQ(-1, Get("loser/3BandEQ", CONTROL_FADER, 0));
        RestartFakeReaper();
    }
}

TEST_F(ParameterMappingTest, ClearingTheLastMappingDeletesTheEntry)
{
    Map(REACOMP, CONTROL_FADER, 0, 4);
    Map(REACOMP, CONTROL_ENCODER, 2, 9);
    Map(REACOMP, CONTROL_FADER, 0, -1);
    EXPECT_EQ(-1, Get(REACOMP, CONTROL_FADER, 0));
    EXPECT_EQ(9, Get(REACOMP, CONTROL_ENCODER, 2));
    Map(REACOMP, CONTROL_ENCODER, 2, -1);
    EXPECT_TRUE(fakeReaper.state.empty());
    RestartFakeReaper();
    EXPECT_TRUE(fakeReaper.state.empty());
}

TEST_F(ParameterMappingTest, EveryControlCanBeMapped)
{
    ParameterMapping mapping = {};
    for (int i = 0; i < 64; i++)
    {
        mapping.parameters[CONTROL_FADER][i] = 2147483647 - i;
        mapping.parameters[CONTROL_ENCODER][i] = 1000000000 + i;
    }
    SaveMapping(&mapping, REACOMP);
    RestartFakeReaper();
    for (int i = 0; i < 64; i++)
    {
        EXPECT_EQ(2147483647 - i, Get(REACOMP, CONTROL_FADER, i));
        EXPECT_EQ(1000000000 + i, Get(REACOMP, CONTROL_ENCODER, i));
    }
    EXPECT_EQ(-1, Get(REACOMP, CONTROL_FADER, 64));
    EXPECT_EQ(-1, Get(REACOMP, CONTROL_FADER, -1));
    EXPECT_EQ(-1, Get(REACOMP, -1, 0));
    EXPECT_EQ(-1, Get(REACOMP, 2, 0));
}

TEST_F(ParameterMappingTest, IdentifiersThatAnIniFileCannotHoldAreKeptAfterARestart)
{
    // JSFX are files that the user can name.
    const char* identifiers[] = {
        "my/a=b",
        "=",
        "[old]/comp",
        ";comp",
        " my effects/comp",
        "my/comp ",
        "my/two\nlines",
        "\ttabbed",
        "C:\\Pl\xc3\xa4gins\\[x];y\\\xc3\xa4.dll<1",
    };
    for (int i = 0; i < 9; i++)
    {
        Map(identifiers[i], CONTROL_FADER, 0, i);
    }
    RestartFakeReaper();
    for (int i = 0; i < 9; i++)
    {
        EXPECT_EQ(i, Get(identifiers[i], CONTROL_FADER, 0)) << identifiers[i];
    }
}

TEST_F(ParameterMappingTest, MalformedEntriesAreIgnored)
{
    Map(REACOMP, CONTROL_FADER, 0, 4);
    ASSERT_EQ(1u, fakeReaper.state.size());
    std::string* text = &fakeReaper.state.begin()->second;
    const char* malformed[] = {
        "f",
        "f1",
        "f1:",
        "f1:x",
        "f1:5x",
        "f1 :5",
        "f:5",
        "x1:5",
        "F1:5",
        "1:5",
        "f64:5",
        "f-1:5",
        "f1:-5",
        "f+1:5",
        "f1:+5",
        "f1:99999999999999999999",
        "f4294967297:5",
        "f1:4294967296",
        "f1::5",
        ":",
        "ff1:5",
        "\xc3\xa4",
    };
    for (const char* entry : malformed)
    {
        SCOPED_TRACE(entry);
        *text = std::string("  v2:9 ") + entry + "  f7:3 ";
        EXPECT_EQ(9, Get(REACOMP, CONTROL_ENCODER, 2));
        EXPECT_EQ(3, Get(REACOMP, CONTROL_FADER, 7));
        EXPECT_EQ(-1, Get(REACOMP, CONTROL_FADER, 1));
        *text = std::string("f1:8 ") + entry;
        EXPECT_EQ(8, Get(REACOMP, CONTROL_FADER, 1)) << "from the valid entry before it";
        *text = entry;
        for (int i = 0; i < 64; i++)
        {
            EXPECT_EQ(-1, Get(REACOMP, CONTROL_FADER, i));
            EXPECT_EQ(-1, Get(REACOMP, CONTROL_ENCODER, i));
        }
    }
}
