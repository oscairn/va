// SPDX-License-Identifier: AGPL-3.0-or-later
// Asset-based models (docs/models.md): built-in Neutral (index 0, id org.oscairn.va.neutral),
// shipped Models/yamaha-an-x.json (id org.oscairn.va.yamaha-an-x), custom user models via
// oscairn.assets (org.oscairn.va.user-models), strict validation, state save/load by model id
// (plus legacy "yamaha-an-x" / "1" aliases and safe fallback to Neutral), and per-note latching.
#include <cmath>
#include <filesystem>
#include <fstream>
#include "host.h"

#ifndef VA_SOURCE_DIR
#define VA_SOURCE_DIR "."
#endif

namespace {
constexpr clap_id kModel = 67;
constexpr double kPi = 3.14159265358979323846;
void play(Inst& a, int key = 12) { a.block(128, {on(0, 1, 0, static_cast<int16_t>(key))}); a.run(24000); }
// y - its one-pole low-pass at fc, the model's high-pass
std::vector<float> highPass(const std::vector<float>& x, double fc) {
    const double k = 1 - std::exp(-2 * kPi * fc / kRate);
    std::vector<float> y(x.size());
    double lp = 0;
    for (size_t i = 0; i < x.size(); ++i) { lp += k * (x[i] - lp); y[i] = float(x[i] - lp); }
    return y;
}
double rms(const std::vector<float>& a, const std::vector<float>& b) {
    double s = 0;
    for (size_t i = 0; i < a.size(); ++i) s += double(a[i] - b[i]) * (a[i] - b[i]);
    return std::sqrt(s / double(a.size()));
}
}  // namespace

// With zero model files installed (no oscairn.assets, no Models/ beside the .clap), Neutral is always available
// at index 0, saves without a model token, and states referencing missing models fall back safely to Neutral.
TEST(neutral_is_built_in_without_assets_and_missing_models_fall_back) {
    Inst a;
    clap_param_info_t info{};
    CHECK(a.params->get_info(a.p, kModel, &info) && !std::strcmp(info.name, "Model") && (info.flags & CLAP_PARAM_IS_STEPPED));
    CHECK(info.min_value == 0 && info.max_value == 0 && info.default_value == 0);
    CHECK_EQ(a.value(kModel), 0.0);
    char t[64] = {}; double v = -1;
    CHECK(a.params->value_to_text(a.p, kModel, 0, t, sizeof t) && !std::strcmp(t, "Neutral"));
    CHECK(a.params->text_to_value(a.p, kModel, "neutral", &v) && v == 0);
    CHECK(a.params->text_to_value(a.p, kModel, "org.oscairn.va.neutral", &v) && v == 0);

    const std::string s = a.save();
    Inst b;
    CHECK(b.load(s) && b.value(kModel) == 0 && b.save() == s);  // no model token written for Neutral: the 0.12.1 bytes

    // A state naming a model not installed on this device loads safely as Neutral.
    std::string missing = s;
    if (!missing.empty() && missing.back() == '\n') missing.pop_back();
    missing += " com.example.va.not-installed\n";
    Inst c;
    CHECK(c.load(missing) && c.value(kModel) == 0 && c.save() == s);

    // Same for org.oscairn.va.yamaha-an-x when no Models/ asset library is installed.
    std::string missingAnx = s;
    if (!missingAnx.empty() && missingAnx.back() == '\n') missingAnx.pop_back();
    missingAnx += " org.oscairn.va.yamaha-an-x\n";
    CHECK(c.load(missingAnx) && c.value(kModel) == 0);

    play(b); play(c);
    CHECK(b.L == c.L && b.R == c.R && peak(b.L) > 1e-4f);
}

TEST(shipped_yamaha_an_x_loads_via_assets_and_saves_stable_id) {
    AssetsHost assets(VA_SOURCE_DIR);
    Inst a(true, &assets.host);
    clap_param_info_t info{};
    CHECK(a.params->get_info(a.p, kModel, &info) && !std::strcmp(info.name, "Model") && (info.flags & CLAP_PARAM_IS_STEPPED));
    CHECK(info.min_value == 0 && info.max_value == 1 && info.default_value == 0);

    char t[64] = {}; double v = -1;
    CHECK(a.params->value_to_text(a.p, kModel, 0, t, sizeof t) && !std::strcmp(t, "Neutral"));
    CHECK(a.params->text_to_value(a.p, kModel, t, &v) && v == 0);
    CHECK(a.params->value_to_text(a.p, kModel, 1, t, sizeof t) && !std::strcmp(t, "Yamaha AN-X"));
    CHECK(a.params->text_to_value(a.p, kModel, "yamaha an-x", &v) && v == 1);
    CHECK(a.params->text_to_value(a.p, kModel, "org.oscairn.va.yamaha-an-x", &v) && v == 1);
    CHECK(a.params->text_to_value(a.p, kModel, "yamaha-an-x", &v) && v == 1);

    a.block(128, {param(0, kModel, 1)});
    CHECK_EQ(a.value(kModel), 1.0);
    const std::string s = a.save();
    CHECK(s.find(" org.oscairn.va.yamaha-an-x\n") != std::string::npos);

    Inst b(true, &assets.host);
    CHECK(b.load(s) && b.value(kModel) == 1 && b.save() == s);

    // Backward compatibility: legacy "yamaha-an-x" and numeric "1" states load as Yamaha AN-X.
    const size_t pos = s.find(" org.oscairn.va.yamaha-an-x\n");
    CHECK(pos != std::string::npos);
    const std::string legacyAlias = s.substr(0, pos) + " yamaha-an-x\n";
    const std::string legacyNum = s.substr(0, pos) + " 1\n";
    Inst c(true, &assets.host);
    CHECK(c.load(legacyAlias) && c.value(kModel) == 1 && c.save() == s);
    CHECK(c.load(legacyNum) && c.value(kModel) == 1 && c.save() == s);

    // Sound contexts prepare accepts index, canonical id, and legacy alias, and refuses unknown/out-of-range.
    char msg[160] = {};
    CHECK(c.contexts->prepare(c.p, "x1", nullptr, 0, "model=1", nullptr, msg, sizeof msg) != CLAP_INVALID_ID);
    CHECK(c.contexts->prepare(c.p, "x2", nullptr, 0, "model=org.oscairn.va.yamaha-an-x", nullptr, msg, sizeof msg) != CLAP_INVALID_ID);
    CHECK(c.contexts->prepare(c.p, "x3", nullptr, 0, "model=yamaha-an-x", nullptr, msg, sizeof msg) != CLAP_INVALID_ID);
    CHECK(c.contexts->prepare(c.p, "y1", nullptr, 0, "model=2", nullptr, msg, sizeof msg) == CLAP_INVALID_ID);
    CHECK(c.contexts->prepare(c.p, "y2", nullptr, 0, "model=com.example.missing", nullptr, msg, sizeof msg) == CLAP_INVALID_ID);
}

// Yamaha AN-X is Neutral's output through a 17 Hz first-order high-pass, inverted: at key 12 (about 16 Hz) the high-pass
// is most of the difference, and 17 Hz fits closer than 12 or 24 Hz.
TEST(an_x_is_the_neutral_sound_through_a_17_hz_high_pass_inverted) {
    AssetsHost assets(VA_SOURCE_DIR);
    Inst a(true, &assets.host), b(true, &assets.host);
    b.block(128, {param(0, kModel, 1)}); b.clearAudio();
    play(a); play(b);
    const float pk = peak(a.L);
    CHECK(pk > 1e-3f);
    std::vector<float> neg(b.L.size());
    for (size_t i = 0; i < neg.size(); ++i) neg[i] = -b.L[i];
    const double e17 = rms(highPass(a.L, 17), neg), e12 = rms(highPass(a.L, 12), neg), e24 = rms(highPass(a.L, 24), neg);
    std::printf("  neutral peak %.4f, error against -HP(17 Hz) %.2e, 12 Hz %.2e, 24 Hz %.2e\n", pk, e17, e12, e24);
    CHECK(e17 < 1e-2 * pk);
    CHECK(e17 < 0.25 * e12 && e17 < 0.25 * e24);
    CHECK(rms(a.L, neg) > 0.1 * pk);  // the model is not the identity
    CHECK(b.L == b.R || peak(b.R) > 0);
}

// A model switched on a sounding note does not click: the note keeps the model it began under, the next note takes the new one.
TEST(switching_the_model_leaves_a_sounding_note_alone_and_applies_to_the_next_note) {
    AssetsHost assets(VA_SOURCE_DIR);
    Inst a(true, &assets.host), b(true, &assets.host);
    a.block(128, {on(0, 1, 0, 40)}); b.block(128, {on(0, 1, 0, 40)});
    a.run(4800); b.run(4800);
    a.block(128, {param(0, kModel, 1)});
    b.block(128);
    a.run(9600); b.run(9600);
    CHECK(a.L == b.L && a.R == b.R);  // bit for bit: no click, no change
    a.block(128, {on(0, 2, 0, 52)}); b.block(128, {on(0, 2, 0, 52)});
    a.run(4800); b.run(4800);
    CHECK(a.L != b.L);  // the new note began under AN-X
}

// Custom user models in org.oscairn.va.user-models load sorted by id after Neutral; invalid files are refused.
TEST(custom_user_model_loads_sorted_by_id_and_invalid_files_are_refused) {
    namespace fs = std::filesystem;
    const fs::path tmpRoot = fs::temp_directory_path() / "va_test_user_models";
    const fs::path modelsDir = tmpRoot / "Models";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(modelsDir, ec);

    {
        std::ofstream f(modelsDir / "custom.json");
        f << R"({
            "kind": "org.oscairn.va/model",
            "version": 1,
            "id": "com.example.va.hot",
            "name": "Custom Hot",
            "osc_highpass_hz": 0,
            "output_invert": false,
            "calibration_db": -5.4
        })";
    }
    {
        std::ofstream f(modelsDir / "bad-unknown.json");
        f << R"({"kind":"org.oscairn.va/model","version":1,"id":"com.example.va.bad1","name":"Bad","bogus":42})";
    }
    {
        std::ofstream f(modelsDir / "bad-range.json");
        f << R"({"kind":"org.oscairn.va/model","version":1,"id":"com.example.va.bad2","name":"Bad2","osc_highpass_hz":999})";
    }

    AssetsHost assets(VA_SOURCE_DIR, tmpRoot.string());
    Inst a(true, &assets.host), b(true, &assets.host);
    clap_param_info_t info{};
    CHECK(a.params->get_info(a.p, kModel, &info));
    CHECK(info.max_value == 2);  // 0: Neutral, 1: com.example.va.hot, 2: org.oscairn.va.yamaha-an-x

    char t[64] = {};
    CHECK(a.params->value_to_text(a.p, kModel, 0, t, sizeof t) && !std::strcmp(t, "Neutral"));
    CHECK(a.params->value_to_text(a.p, kModel, 1, t, sizeof t) && !std::strcmp(t, "Custom Hot"));
    CHECK(a.params->value_to_text(a.p, kModel, 2, t, sizeof t) && !std::strcmp(t, "Yamaha AN-X"));

    // Select Custom Hot (calibration_db = -5.4, +6 dB hotter than Neutral's -11.4) and trigger main-thread recompile.
    b.block(128, {param(0, kModel, 1)});
    CHECK(assets.callbackRequested);
    b.p->on_main_thread(b.p);
    b.clearAudio();
    play(a, 60); play(b, 60);
    const float pkNeutral = peak(a.L), pkHot = peak(b.L);
    CHECK(pkNeutral > 1e-3f && pkHot > 1.8f * pkNeutral && pkHot < 2.2f * pkNeutral);

    const std::string saved = b.save();
    CHECK(saved.find(" com.example.va.hot\n") != std::string::npos);
    Inst c(true, &assets.host);
    CHECK(c.load(saved) && c.value(kModel) == 1 && c.save() == saved);

    fs::remove_all(tmpRoot, ec);
}
