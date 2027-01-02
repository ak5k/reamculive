#include "fake_equalizers.h"

#include <stdio.h>

static void AddParameter(
    FakeEffect* effect,
    const std::string& name,
    double value,
    double minimum = 0.,
    double maximum = 1.,
    double step = 0.
)
{
    FakeParameter parameter;
    parameter.name = name;
    parameter.value = value;
    parameter.minimum = minimum;
    parameter.maximum = maximum;
    parameter.middle = (minimum + maximum) / 2.;
    parameter.step = step;
    parameter.grid = step;
    parameter.isToggle = step == maximum - minimum;
    effect->parameters.push_back(parameter);
}

void AddReaperParameters(FakeEffect* effect)
{
    const char* names[] = {"Bypass", "Wet", "Delta"};
    const char* idents[] = {":bypass", ":wet", ":delta"};
    for (int i = 0; i < 3; i++)
    {
        AddParameter(effect, names[i], i == 1 ? 1. : 0.);
        effect->parameters.back().ident = idents[i];
    }
}

FakeEffect MakeReaEq()
{
    FakeEffect effect;
    effect.identifier = "C:\\Program Files\\REAPER (x64)\\Plugins\\FX\\reaeq.dll<1919247729";
    effect.name = "VST: ReaEQ (Cockos)";
    effect.searches = {"ReaEQ", "VST:ReaEQ", "VST:reaeq.dll", "VST:<1919247729"};

    const char* names[] = {"Low Shelf", "Band 2", "Band 3", "High Shelf 4", "High Pass 5"};
    const double frequencies[] = {
        0.14143806695938, // 100 Hz
        0.28950598835945, // 300 Hz
        0.47604861855507, // 1000 Hz
        0.73935085535049, // 5000 Hz
        0.14143806695938,
    };
    const double widths[] = {0.2, 0.5, 0.5, 0.2, 0.5}; // 0.8 and 2 octaves
    for (int i = 0; i < 5; i++)
    {
        AddParameter(&effect, std::string("Freq-") + names[i], frequencies[i]);
        AddParameter(&effect, std::string("Gain-") + names[i], 0.25);
        effect.parameters.back().middle = 0.25;
        AddParameter(&effect, std::string("BW-") + names[i], widths[i]);
    }
    AddParameter(&effect, "Global Gain", 1., 0., 4.);
    effect.parameters.back().middle = 1.;
    AddReaperParameters(&effect);
    effect.bandTypes = {0, 8, 8, 1, 4};
    effect.areBandsOn = {true, true, true, true, false};
    return effect;
}

static std::string Format(const char* format, double value)
{
    char text[32] = "";
    snprintf(text, sizeof(text), format, value);
    return text;
}

static std::string FormatProQ4Slope(double value)
{
    if (value > 0.9001)
    {
        return "Brickwall";
    }
    double slope = value * 60.;
    if (value > 0.7)
    {
        slope = 48. + ((value - 0.7) * 240.);
    }
    else if (value > 0.6)
    {
        slope = 36. + ((value - 0.6) * 120.);
    }
    return Format("%.0f dB/oct", slope);
}

// Only the part above -48 dB
static std::string FormatProQ4Threshold(double value)
{
    return value == 1. ? "Auto" : Format("%.1f dB", (value * 60.) - 60.);
}

FakeEffect MakeProQ4()
{
    FakeEffect effect;
    effect.identifier =
        "C:\\Program Files\\Common Files\\VST3\\FabFilter\\FabFilter Pro-Q 4.vst3<934538646"
        "{ED57BD725C60467EA64DD2F400758B6F";
    effect.name = "VST3: Pro-Q 4 (FabFilter)";
    effect.searches = {"Pro-Q 4", "VST3:Pro-Q 4", "VST:<934538646"};
    for (int i = 1; i <= 24; i++)
    {
        std::string band = "Band " + std::to_string(i) + " ";
        AddParameter(&effect, band + "Used", 0., 0., 1., 1.);
        AddParameter(&effect, band + "Enabled", 1., 0., 1., 1.);
        AddParameter(&effect, band + "Frequency", 0.57518845796585); // 1000 Hz
        AddParameter(&effect, band + "Gain", 0.5);
        AddParameter(&effect, band + "Q", 0.5); // 1
        AddParameter(&effect, band + "Shape", 0., 0., 1., 1. / 9.);
        AddParameter(&effect, band + "Slope", 0.2);
        effect.parameters.back().format = FormatProQ4Slope;
        AddParameter(&effect, band + "Stereo Placement", 0.5, 0., 1., 0.25);
        AddParameter(&effect, band + "Dynamic Range", 0.5);
        AddParameter(&effect, band + "Dynamics Enabled", 1., 0., 1., 1.);
        AddParameter(&effect, band + "Dynamics Auto", 1., 0., 1., 1.); // 1 is manual
        AddParameter(&effect, band + "Threshold", 0.66666668653488);
        effect.parameters.back().format = FormatProQ4Threshold;
    }
    AddParameter(&effect, "Processing Mode", 0.);
    AddReaperParameters(&effect);
    return effect;
}

FakeEffect MakeReEq2()
{
    FakeEffect effect;
    effect.identifier = "ReEQ2/ReEQ2.jsfx";
    effect.name = "JS: ReEQ2 - Parametric Graphic Equalizer";
    effect.searches = {"JS:ReEQ2.jsfx", "JS:ReEQ2/ReEQ2.jsfx", "JS:ReEQ2", "ReEQ2"};
    AddParameter(&effect, "Stereo Mode", 0., 0., 1., 1.);
    AddParameter(&effect, "Gain", 0., -136., 30., 0.01);
    const double frequencies[] = {50.81, 30., 40., 70., 70.};
    for (int i = 1; i <= 16; i++)
    {
        std::string band = "Filter" + std::to_string(i) + " ";
        AddParameter(&effect, band + "Mode", 0., 0., 2., 1.);
        AddParameter(&effect, band + "Group", 0., 0., 4., 1.);
        AddParameter(&effect, band + "Type", 0., 0., 13., 1.);
        AddParameter(&effect, band + "Frequency", i <= 5 ? frequencies[i - 1] : 50., 0., 104., 0.01);
        AddParameter(&effect, band + "Gain", i == 1 ? 8. : 0., -18., 18., 0.01);
        AddParameter(&effect, band + "Q", 32.647, 0., 100., 0.01);
        AddParameter(&effect, band + "Slope", 0., 0., 19., 1.);
    }
    for (int i = 1; i <= 16; i++)
    {
        std::string band = "Filter" + std::to_string(i) + " Dynamic";
        AddParameter(&effect, band, 0., 0., 1., 1.);
        AddParameter(&effect, band + " Threshold", -24., -60., 0., 0.1);
        AddParameter(&effect, band + " Ratio", 4., 1., 20., 0.01);
        AddParameter(&effect, band + " Range", -6., -24., 24., 0.1);
    }
    AddReaperParameters(&effect);
    return effect;
}

int FindParameter(const FakeEffect& effect, const std::string& name)
{
    for (int i = 0; i < (int)effect.parameters.size(); i++)
    {
        if (effect.parameters[i].name == name)
        {
            return i;
        }
    }
    return -1;
}

FakeParameter* GetParameter(FakeEffect* effect, const std::string& name)
{
    return &effect->parameters.at(FindParameter(*effect, name));
}
