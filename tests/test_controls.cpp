// SPDX-License-Identifier: AGPL-3.0-or-later
// The controller box sources and destinations through the CLAP ABI: a parameter modulation on a destination sounds as the
// linear box that would move it as far; the ribbon and switch parameters, the mod wheel, breath, pitch bend and pressure
// drive their boxes; the controllers a host never passes (the ribbon's and the switches' CCs) do nothing.
#include <oscairn-clap/ui.h>
#include "host.h"

namespace {
// A saw through LPF24 at 500, one voice, filter 2 thru (a box on 142 would move it too): a box on the cutoff moves it audibly.
const std::string kBase = "VoltageDrift=0 Osc2OscillatorOutLevel=0 Osc3OscillatorOutLevel=0 Filter1FilterCutoff=500 Filter1FilterResonance=0 Filter2FilterType=0 "
                          "AmplitudeEGSustainLevel=511 AmplitudeEGDecayTime=255 PartReceivePitchBend=0 ";  // the bend only as a box source
std::string box(int source, int ratio = 136) {
    return " Box1ControllerSetSwitch=1 Box1ControllerSetSource=" + std::to_string(source) +
           " Box1ControllerSetDestination=142 Box1ControllerSetPolarity=0 Box1ControllerSetRatio=" + std::to_string(ratio);
}
inline Bytes mod(uint32_t t, clap_id id, double amount, int16_t ch = -1, int32_t note = -1) {
    clap_event_param_mod_t e{};
    e.header = {sizeof e, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_MOD, 0};
    e.param_id = id; e.note_id = note; e.port_index = -1; e.channel = ch; e.key = -1; e.amount = amount;
    return bytes(e);
}
inline Bytes pressure(uint32_t t, int16_t ch, int16_t key, double v) {
    clap_event_note_expression_t e{};
    e.header = {sizeof e, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0};
    e.expression_id = CLAP_NOTE_EXPRESSION_PRESSURE; e.note_id = -1; e.port_index = 0; e.channel = ch; e.key = key; e.value = v;
    return bytes(e);
}
// One note of 0.5 s on a fresh instance whose default sound is `text`, after the events `pre` (a block of their own).
std::vector<float> play(const std::string& text, const std::vector<Bytes>& pre) {
    Inst a;
    if (!a.state) return {};
    CHECK(a.load("oscairn-va-state 4\n1 0 1" + std::string(kKnobs) + " \"vcore-patch/1 " + text + "\"\n"));
    a.block(128, pre);
    a.clearAudio();
    a.block(128, {on(0, 1, 0, 60, 0.8)});
    a.run(24000);
    return a.L;
}
double rmsDiff(const std::vector<float>& x, const std::vector<float>& y) {
    double d = 0, s = 0;
    for (size_t i = 0; i < std::min(x.size(), y.size()); ++i) { d += double(x[i] - y[i]) * (x[i] - y[i]); s += double(x[i]) * x[i]; }
    return x.empty() || y.size() != x.size() ? 1e9 : std::sqrt(d / (s + 1e-30));
}
}  // namespace

// A modulation of a raw steps on the cutoff parameter (id 18) sounds as a linear box moving the cutoff a steps: the mod wheel
// at 127 through a unipolar box of ratio +8 gives (1024 x 8 / 8) = 1024 of 8192, 127.875 raw steps (toward zero: 127).
TEST(param_mod_on_a_destination_equals_the_linear_box) {
    const auto withBox = play(kBase + box(1), {midi(0, 0xB0, 1, 127)});
    const auto withMod = play(kBase, {mod(0, 18, 127.875)});
    const auto none = play(kBase, {});
    const double same = rmsDiff(withBox, withMod), moved = rmsDiff(withBox, none);
    std::printf("  box against modulation: %.2e relative; against neither: %.2e\n", same, moved);
    CHECK(same < 1e-6 && moved > 0.1);
    const auto perNote = play(kBase, {mod(0, 18, 127.875, -1, 7)});  // a per-note modulation is not applied
    CHECK(rmsDiff(perNote, none) < 1e-6);
    const auto absolute = play(kBase, {param(0, 18, 627)});  // a value event sets the destination: 500 + 127
    CHECK(rmsDiff(absolute, withBox) < 1e-6);
}

// The wave parameters (ids 40-42) are destinations as the others: a modulation of +0.5 raw step on Osc 1 Wave (id 40) rounds half
// away from zero to the next wave, as a box of +1024 would (va-round7 A2), and a value event sets the wave.
TEST(wave_parameters_are_destinations) {
    const std::string saw = kBase + "Osc1OscillatorWave=0", saw2 = kBase + "Osc1OscillatorWave=1";
    const auto ref = play(saw2, {}), none = play(saw, {});
    const double m = rmsDiff(play(saw, {mod(0, 40, 0.5)}), ref), v = rmsDiff(play(saw, {param(0, 40, 1)}), ref);
    std::printf("  wave modulation +0.5 against wave 1: %.2e; value 1: %.2e; saw against wave 1: %.2e\n", m, v, rmsDiff(none, ref));
    CHECK(m < 1e-6 && v < 1e-6 && rmsDiff(none, ref) > 0.1);
}

// Every live source the host passes, at the same 7-bit value, drives its box as the mod wheel does: breath (CC 2), pitch bend
// (8192: the box sees 8192 / 16 = 512, as CC value 64 through the 7-bit map), pressure (64 / 127), and the ribbon, switch, foot, motion lane and envelope follower parameters. The ribbon's and the
// switches' CCs (16, 86, 87) never reach a plugin in the host and move nothing.
TEST(sources_drive_their_boxes) {
    const auto wheel = play(kBase + box(1), {midi(0, 0xB0, 1, 64)});
    const auto none = play(kBase + box(1), {});
    CHECK(rmsDiff(wheel, none) > 0.05);
    const struct { const char* what; int source; std::vector<Bytes> ev; } cases[] = {
        {"breath", 7, {midi(0, 0xB0, 2, 64)}}, {"pitch bend", 0, {midi(0, 0xE0, 0, 64)}}, {"pressure", 2, {pressure(0, 0, -1, 64 / 127.0)}},
        {"channel pressure", 2, {midi(0, 0xD0, 64, 0)}}, {"ribbon", 6, {param(0, 11, 64 / 127.0)}},
        {"foot controller 2", 4, {param(0, 38, 64 / 127.0)}},
        {"motion lane 4", 21, {param(0, 89, 512 / 1023.0)}}, {"envelope follower 1", 22, {param(0, 110, 512 / 1023.0)}}, {"envelope follower 16", 37, {param(0, 125, 512 / 1023.0)}}};
    for (const auto& c : cases) {
        const double d = rmsDiff(play(kBase + box(c.source), c.ev), wheel);
        std::printf("  %s against the mod wheel: %.2e\n", c.what, d);
        CHECK(d < 1e-6);
    }
    const auto sw = play(kBase + box(16), {param(0, 12, 1.0)}), wheelTop = play(kBase + box(1), {midi(0, 0xB0, 1, 127)});
    CHECK(rmsDiff(sw, wheelTop) < 1e-6 && rmsDiff(play(kBase + box(17), {param(0, 13, 1.0)}), wheelTop) < 1e-6);
    CHECK(rmsDiff(play(kBase + box(5), {param(0, 39, 1.0)}), wheelTop) < 1e-6);  // the foot switch
    CHECK(rmsDiff(play(kBase + box(4), {}), wheelTop) < 1e-6);                    // foot controller 2 rests at the top
    const auto off = play(kBase + box(6), {});
    CHECK(rmsDiff(play(kBase + box(6), {midi(0, 0xB0, 16, 127)}), off) < 1e-6);
    CHECK(rmsDiff(play(kBase + box(16), {midi(0, 0xB0, 86, 127)}), off) < 1e-6);
}

// Oscillator 3's LFO moves its pulse width, sync pitch and wave shaper as oscillator 1's does, also through a box and the parameter (ids 73, 78).
TEST(oscillator_3_has_oscillator_1s_lfo) {
    const auto sound = [](int n, const std::string& what) {
        std::string text = "OSCReset=1 VoltageDrift=0 Filter1FilterType=0 Filter2FilterType=0 ", o = "Osc" + std::to_string(n) + "Oscillator", rest = what;
        for (int k = 1; k <= 3; ++k)
            if (k != n) text += "Osc" + std::to_string(k) + "OscillatorOutLevel=0 ";
        for (size_t at; (at = rest.find('@')) != std::string::npos;) rest.replace(at, 1, o);
        return text + o + "LFOKeyOnReset=1 " + o + "LFOWave=3 " + o + "LFOSpeed=200 " + rest;
    };
    const std::string wheel = " Box1ControllerSetSwitch=1 Box1ControllerSetSource=1 Box1ControllerSetDestination=127 Box1ControllerSetRatio=160";
    for (const std::string& what : {std::string("@Wave=2 @PulseWidthLFODepth=192"), std::string("@Wave=4 @SelfSyncPitch=64 @SelfSyncLFODepth=384"),
                                    std::string("@Wave=4 @WaveShaper=100 @WaveShaperLFODepth=190"), "@Wave=2" + wheel}) {
        const std::vector<Bytes> up = {midi(0, 0xB0, 1, 127)};
        const auto one = play(sound(1, what), up), three = play(sound(3, what), up);
        const double d = rmsDiff(three, one);
        std::printf("  %s: %.2e\n", what.c_str(), d);
        CHECK(peak(one) > 0.01f && d < 1e-4);
    }
    const std::string pwm = "@Wave=2 @PulseWidthLFODepth=192";
    CHECK(rmsDiff(play(sound(3, pwm), {param(0, 78, 150)}), play(sound(1, pwm), {param(0, 73, 150)})) < 1e-4);
}

// The part's offsets (ids 79-85), set before a note or during it, sound as the patch's own raw values do; they are saved in them, and 0 is the
// patch without them. An offset past the parameter's stop comes back whole.
TEST(part_offsets_are_the_patchs) {
    const std::string base = kBase + "Filter1FilterResonance=100 Filter1FilterCutoffEGDepth=320 FilterCutoffEGSustainLevel=256 AmplitudeEGAttackTime=120 "
                                     "AmplitudeEGDecayTime=130 AmplitudeEGSustainLevel=300 AmplitudeEGReleaseTime=130 ";
    // a note of 0.3 s and its release; `pre` before it, `mid` at 0.2 s
    const auto note = [](const std::string& text, const std::vector<Bytes>& pre, const std::vector<Bytes>& mid = {}) {
        Inst a;
        CHECK(a.load("oscairn-va-state 4\n1 0 1" + std::string(kKnobs) + " \"vcore-patch/1 " + text + "\"\n"));
        a.block(128, pre);
        a.clearAudio();
        a.block(128, {on(0, 1, 0, 60, 0.8)});
        a.run(9600);
        a.block(128, mid);
        a.run(4800);
        a.block(128, {off(0, 1, 0, 60)});
        a.run(9600);
        return a.L;
    };
    const auto none = note(base, {});
    const struct { clap_id id; const char* raw; int value; } offsets[] = {
        {79, "PartFilterCutoffFrequency", 9}, {80, "PartFilterResonanceWidth", 20}, {81, "PartFEGDepth", -10}, {82, "PartAEGAttackTime", 12},
        {83, "PartAEGDecayTime", -9}, {84, "PartAEGSustainLevel", -25}, {85, "PartAEGReleaseTime", 15}};
    for (const auto& o : offsets) {
        const std::string text = base + o.raw + "=" + std::to_string(64 + o.value);
        const auto patch = note(text, {});
        const double same = rmsDiff(note(base, {param(0, o.id, o.value)}), patch), moved = rmsDiff(none, patch);
        const double back = rmsDiff(note(text, {param(0, o.id, o.value > 0 ? 63 : -64), param(0, o.id, 0)}), none);
        const double live = rmsDiff(note(base, {}, {param(0, o.id, o.value)}), none);
        std::printf("  %s: against the patch's %.2e, back at 0 %.2e; during a note %.2e; moved %.2e\n", o.raw, same, back, live, moved);
        CHECK(same < 1e-4 && back < 1e-4 && moved > 0.01);
        CHECK(o.id == 82 || live > 0.01);  // (at 0.2 s the attack is over)
        Inst a, b;
        const std::string before = a.save();
        a.block(128, {param(0, o.id, o.value)});
        const std::string s = a.save();
        CHECK(s.find(std::string(o.raw) + "=" + std::to_string(64 + o.value)) != std::string::npos);
        CHECK(b.load(s) && b.value(o.id) == o.value && b.save() == s);
        a.block(128, {param(0, o.id, 0)});
        CHECK(a.save() == before);
    }
}

// The motion sequence lanes 1-4 (ids 86-89) are box sources 18-21 on the knobs' scale; at rest at 0, and not saved.
TEST(motion_lanes_drive_their_boxes_and_are_not_saved) {
    const auto none = play(kBase + box(18), {});
    for (int lane = 0; lane < 4; ++lane)
        for (double x : {0.3, 1.0}) {
            const auto knob = play(kBase + box(8), {param(0, 3, x)});
            CHECK(rmsDiff(play(kBase + box(18 + lane), {param(0, 86 + lane, x)}), knob) < 1e-6);
            CHECK(rmsDiff(none, knob) > 0.02);
        }
    CHECK(rmsDiff(none, play(kBase, {})) < 1e-6);
    Inst a;
    const std::string before = a.save();
    a.block(128, {param(0, 86, 0.5), param(0, 110, 0.5)});  // nor is an envelope follower
    CHECK(a.value(86) == 0.5 && a.value(110) == 0.5 && a.save() == before);
}

// The ribbon and switches are saved with the sound; a modulation is not (only the value).
TEST(panel_controls_saved_modulation_not) {
    Inst a;
    if (!a.state) return;
    const std::string before = a.save();
    a.block(128, {param(0, 11, 0.5), param(0, 12, 1.0), mod(0, 18, -40)});
    const std::string s = a.save();
    CHECK(s != before && s.find(" 0.5 1 0 ") != std::string::npos);
    Inst b;
    CHECK(b.load(s) && b.save() == s && std::fabs(b.value(11) - 0.5) < 1e-6 && b.value(12) == 1.0);
    a.block(128, {param(0, 11, 0), param(0, 12, 0)});
    CHECK(a.save() == before);  // the modulation left no trace
}

// oscairn.ui: a hint for every parameter, the roles the panel's banks need, two envelope views.
TEST(ui_hints) {
    Inst a(false);
    const auto* ui = static_cast<const oscairn_plugin_ui_t*>(a.p->get_extension(a.p, OSCAIRN_EXT_UI));
    CHECK(ui && ui->param_hint);
    if (!ui) return;
    int roles[64] = {}, views = 0;
    for (uint32_t i = 0; i < a.params->count(a.p); ++i) {
        clap_param_info_t info{}; a.params->get_info(a.p, i, &info);
        oscairn_param_hint_t h{};
        CHECK(ui->param_hint(a.p, info.id, &h));
        if (h.role < 64) ++roles[h.role];
        views += h.view != 0;
    }
    CHECK(roles[OSCAIRN_ROLE_CUTOFF] == 1 && roles[OSCAIRN_ROLE_RESONANCE] == 1 && roles[OSCAIRN_ROLE_FILTER_ENVELOPE] == 1);
    CHECK(roles[OSCAIRN_ROLE_ATTACK] == 1 && roles[OSCAIRN_ROLE_RELEASE] == 1 && roles[OSCAIRN_ROLE_LEVEL] == 1 && views == 6);
    oscairn_param_hint_t h{};
    CHECK(!ui->param_hint(a.p, 999, &h));
}
