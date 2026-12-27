// SPDX-License-Identifier: AGPL-3.0-or-later
// RFC 0052 library-item models (docs/models.md): built-in Oscairn (index 0), separate Yamaha AN-X
// item (Models-Yamaha/Yamaha AN-X.ova-model/model.json), oscairn.assets/draft-5 discovery,
// oscairn.item-choice/draft-1 (set_item / get_item / refusal / mark_dirty / lock-free audio-thread
// safety), hidden read-only legacy Model param (id 67), state persistence with id + sha256 (plus
// legacy "yamaha-an-x" / "1" / "neutral" aliases and safe fallback to Oscairn), and per-note latching.
#include <cmath>
#include <filesystem>
#include <fstream>
#include "host.h"

#ifndef VA_SOURCE_DIR
#define VA_SOURCE_DIR "."
#endif

namespace {
constexpr clap_id kModel = 67;
constexpr const char* kPicker = "model";
constexpr const char* kModelType = "org.oscairn.va.model";
constexpr const char* kAnxId = "org.oscairn.va.yamaha-an-x";
constexpr const char* kAnxSha = "0123456789abcdef0123456789abcdef0123456789abcdef0123456789abcdef";
constexpr const char* kHotSha = "fedcba9876543210fedcba9876543210fedcba9876543210fedcba9876543210";
constexpr double kPi = 3.14159265358979323846;

std::string anxPath() {
    return std::string(VA_SOURCE_DIR) + "/Models-Yamaha/Yamaha AN-X.ova-model/model.json";
}
oscairn_item_t anxItem() {
    return AssetsHost::makeItem(kAnxId, "Yamaha AN-X", kAnxSha, anxPath().c_str());
}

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

// With zero model items installed, Oscairn is always available at index 0, legacy Model param is
// hidden + stepped + read-only, get_item returns false, and states referencing missing models fall
// back safely to Oscairn.
TEST(oscairn_is_built_in_without_assets_and_missing_models_fall_back) {
    Inst a;
    CHECK(a.itemChoice != nullptr && a.itemChoice->set_item != nullptr && a.itemChoice->get_item != nullptr);
    clap_param_info_t info{};
    CHECK(a.params->get_info(a.p, kModel, &info) && !std::strcmp(info.name, "Model"));
    CHECK((info.flags & CLAP_PARAM_IS_HIDDEN) != 0);
    CHECK((info.flags & CLAP_PARAM_IS_STEPPED) != 0);
    CHECK((info.flags & CLAP_PARAM_IS_READONLY) != 0);
    CHECK((info.flags & CLAP_PARAM_IS_AUTOMATABLE) == 0);
    CHECK(info.min_value == 0 && info.max_value == 0 && info.default_value == 0);
    CHECK_EQ(a.value(kModel), 0.0);

    char t[64] = {}; double v = -1;
    CHECK(a.params->value_to_text(a.p, kModel, 0, t, sizeof t) && !std::strcmp(t, "Oscairn"));
    CHECK(a.params->text_to_value(a.p, kModel, "oscairn", &v) && v == 0);
    CHECK(a.params->text_to_value(a.p, kModel, "neutral", &v) && v == 0);
    CHECK(a.params->text_to_value(a.p, kModel, "org.oscairn.va.neutral", &v) && v == 0);

    char id[65] = {}, sha[65] = {};
    CHECK(!a.itemChoice->get_item(a.p, kPicker, id, sha));
    CHECK(!a.itemChoice->get_item(a.p, "no-such-picker", id, sha));

    const std::string s = a.save();
    Inst b;
    CHECK(b.load(s) && b.value(kModel) == 0 && b.save() == s);  // no model token written for Oscairn: 0.12.1 bytes

    // A state naming a model not installed on this device loads safely as Oscairn.
    std::string missing = s;
    if (!missing.empty() && missing.back() == '\n') missing.pop_back();
    missing += " com.example.va.not-installed\n";
    Inst c;
    CHECK(c.load(missing) && c.value(kModel) == 0 && c.save() == s);
    CHECK(!c.itemChoice->get_item(c.p, kPicker, id, sha));

    // Same for org.oscairn.va.yamaha-an-x (with or without sha256) when Yamaha package is not installed.
    std::string missingAnx = s;
    if (!missingAnx.empty() && missingAnx.back() == '\n') missingAnx.pop_back();
    missingAnx += std::string(" ") + kAnxId + " " + kAnxSha + "\n";
    CHECK(c.load(missingAnx) && c.value(kModel) == 0);

    play(b); play(c);
    CHECK(b.L == c.L && b.R == c.R && peak(b.L) > 1e-4f);
}

TEST(item_choice_sets_gets_refuses_invalid_and_persists_state) {
    AssetsHost assets({anxItem()});
    Inst a(true, &assets.host);
    Inst bare;
    oscairn_memory_t with{}, without{};
    CHECK(a.memory->current(a.p, &with) && bare.memory->current(bare.p, &without));
    CHECK(with.shared_bytes > without.shared_bytes);  // the model list is declared
    clap_param_info_t info{};
    CHECK(a.params->get_info(a.p, kModel, &info));
    CHECK(info.min_value == 0 && info.max_value == 1 && info.default_value == 0);

    // Legacy param event on read-only kModel is ignored.
    a.block(128, {param(0, kModel, 1)});
    CHECK_EQ(a.value(kModel), 0.0);

    // Select Yamaha AN-X via oscairn.item-choice/draft-1.
    const oscairn_item_t anx = anxItem();
    char msg[256] = {};
    const int dirtyBefore = assets.dirtyCount;
    CHECK(a.itemChoice->set_item(a.p, kPicker, kModelType, &anx, msg, sizeof msg));
    CHECK(assets.dirtyCount == dirtyBefore + 1);
    CHECK_EQ(a.value(kModel), 1.0);

    char id[65] = {}, sha[65] = {};
    CHECK(a.itemChoice->get_item(a.p, kPicker, id, sha));
    CHECK(!std::strcmp(id, kAnxId));
    CHECK(!std::strcmp(sha, kAnxSha));

    const std::string s = a.save();
    CHECK(s.find(std::string(" ") + kAnxId + " " + kAnxSha + "\n") != std::string::npos);

    // Reloading state restores both id and sha256.
    Inst b(true, &assets.host);
    CHECK(b.load(s) && b.value(kModel) == 1 && b.save() == s);
    CHECK(b.itemChoice->get_item(b.p, kPicker, id, sha) && !std::strcmp(id, kAnxId) && !std::strcmp(sha, kAnxSha));

    // Backward compatibility: legacy "org.oscairn.va.yamaha-an-x" (no sha), "yamaha-an-x", and numeric "1".
    const size_t pos = s.find(std::string(" ") + kAnxId);
    CHECK(pos != std::string::npos);
    const std::string legacyNoSha = s.substr(0, pos) + " " + kAnxId + "\n";
    const std::string legacyAlias = s.substr(0, pos) + " yamaha-an-x\n";
    const std::string legacyNum = s.substr(0, pos) + " 1\n";
    Inst c(true, &assets.host);
    CHECK(c.load(legacyNoSha) && c.value(kModel) == 1 && c.save() == s);
    CHECK(c.load(legacyAlias) && c.value(kModel) == 1 && c.save() == s);
    CHECK(c.load(legacyNum) && c.value(kModel) == 1 && c.save() == s);

    // Refusals leave the current selection unchanged and write a diagnostic message.
    msg[0] = '\0';
    CHECK(!a.itemChoice->set_item(a.p, "wrong", kModelType, &anx, msg, sizeof msg) && msg[0] != '\0');
    msg[0] = '\0';
    CHECK(!a.itemChoice->set_item(a.p, kPicker, "org.oscairn.organ.voicing", &anx, msg, sizeof msg) && msg[0] != '\0');

    oscairn_item_t badVer = anx; badVer.version = 2;
    msg[0] = '\0';
    CHECK(!a.itemChoice->set_item(a.p, kPicker, kModelType, &badVer, msg, sizeof msg) && msg[0] != '\0');

    oscairn_item_t badId = anx; std::snprintf(badId.id, sizeof badId.id, "%s", "org.oscairn.va.other");
    msg[0] = '\0';
    CHECK(!a.itemChoice->set_item(a.p, kPicker, kModelType, &badId, msg, sizeof msg) && msg[0] != '\0');

    oscairn_item_t badPath = anx; std::snprintf(badPath.path, sizeof badPath.path, "%s", "/nonexistent/model.json");
    msg[0] = '\0';
    CHECK(!a.itemChoice->set_item(a.p, kPicker, kModelType, &badPath, msg, sizeof msg) && msg[0] != '\0');

    oscairn_item_t badBuiltIn = anx; std::snprintf(badBuiltIn.id, sizeof badBuiltIn.id, "%s", "org.oscairn.va.oscairn");
    msg[0] = '\0';
    CHECK(!a.itemChoice->set_item(a.p, kPicker, kModelType, &badBuiltIn, msg, sizeof msg) && msg[0] != '\0');

    // Selection is still Yamaha AN-X after all refusals.
    CHECK(a.itemChoice->get_item(a.p, kPicker, id, sha) && !std::strcmp(id, kAnxId));

    // NULL resets to built-in Oscairn and is never refused.
    CHECK(a.itemChoice->set_item(a.p, kPicker, kModelType, nullptr, msg, sizeof msg));
    CHECK_EQ(a.value(kModel), 0.0);
    CHECK(!a.itemChoice->get_item(a.p, kPicker, id, sha));
}

// Yamaha AN-X is Oscairn's output through a 17 Hz first-order high-pass, inverted: at key 12 (about 16 Hz) the high-pass
// is most of the difference, and 17 Hz fits closer than 12 or 24 Hz.
TEST(an_x_is_the_oscairn_sound_through_a_17_hz_high_pass_inverted) {
    AssetsHost assets({anxItem()});
    Inst a(true, &assets.host), b(true, &assets.host);
    const oscairn_item_t anx = anxItem();
    char msg[128] = {};
    CHECK(b.itemChoice->set_item(b.p, kPicker, kModelType, &anx, msg, sizeof msg));
    b.block(128); b.clearAudio();
    play(a); play(b);
    const float pk = peak(a.L);
    CHECK(pk > 1e-3f);
    std::vector<float> neg(b.L.size());
    for (size_t i = 0; i < neg.size(); ++i) neg[i] = -b.L[i];
    const double e17 = rms(highPass(a.L, 17), neg), e12 = rms(highPass(a.L, 12), neg), e24 = rms(highPass(a.L, 24), neg);
    std::printf("  oscairn peak %.4f, error against -HP(17 Hz) %.2e, 12 Hz %.2e, 24 Hz %.2e\n", pk, e17, e12, e24);
    CHECK(e17 < 1e-2 * pk);
    CHECK(e17 < 0.25 * e12 && e17 < 0.25 * e24);
    CHECK(rms(a.L, neg) > 0.1 * pk);  // the model is not the identity
    CHECK(b.L == b.R || peak(b.R) > 0);
}

// A model switched via set_item on a sounding note does not click: the note keeps the model it began under,
// the next note takes the new one, and process() makes zero heap allocations.
TEST(switching_the_model_leaves_a_sounding_note_alone_and_is_audio_thread_safe) {
    AssetsHost assets({anxItem()});
    Inst a(true, &assets.host), b(true, &assets.host);
    const oscairn_item_t anx = anxItem();
    char msg[128] = {};
    a.block(128, {on(0, 1, 0, 40)}); b.block(128, {on(0, 1, 0, 40)});
    a.run(4800); b.run(4800);
    CHECK(a.itemChoice->set_item(a.p, kPicker, kModelType, &anx, msg, sizeof msg));
    if (allocGuardAvailable()) a.guard = true;
    a.block(128);
    if (allocGuardAvailable()) { CHECK_EQ(a.allocations, 0L); a.guard = false; }
    b.block(128);
    a.run(9600); b.run(9600);
    CHECK(a.L == b.L && a.R == b.R);  // bit for bit: no click, no change
    a.block(128, {on(0, 2, 0, 52)}); b.block(128, {on(0, 2, 0, 52)});
    a.run(4800); b.run(4800);
    CHECK(a.L != b.L);  // the new note began under AN-X
}

// Custom user model changing compile-time laws (calibration_db = -5.4, +6 dB hotter than Oscairn)
// applied via set_item recompiles cleanly on the main thread and renders with zero audio-thread allocations.
TEST(custom_user_model_via_item_choice_recompiles_and_persists) {
    namespace fs = std::filesystem;
    const fs::path tmpRoot = fs::temp_directory_path() / "va_test_rfc52_models";
    const fs::path itemDir = tmpRoot / "Custom Hot.ova-model";
    std::error_code ec;
    fs::remove_all(tmpRoot, ec);
    fs::create_directories(itemDir, ec);
    const fs::path docPath = itemDir / "model.json";
    {
        std::ofstream f(docPath);
        f << R"({
            "format": "org.oscairn.va.model",
            "version": 1,
            "info": {
                "id": "com.example.va.hot",
                "name": "Custom Hot"
            },
            "osc_highpass_hz": 0,
            "output_invert": false,
            "calibration_db": -5.4
        })";
    }

    const oscairn_item_t hot = AssetsHost::makeItem("com.example.va.hot", "Custom Hot", kHotSha, docPath.c_str(), 1, kModelType, "");
    AssetsHost assets({hot, anxItem()});
    Inst a(true, &assets.host), b(true, &assets.host);

    char msg[128] = {};
    CHECK(b.itemChoice->set_item(b.p, kPicker, kModelType, &hot, msg, sizeof msg));
    if (allocGuardAvailable()) b.guard = true;
    b.block(128);
    if (allocGuardAvailable()) { CHECK_EQ(b.allocations, 0L); b.guard = false; }
    b.clearAudio();
    play(a, 60); play(b, 60);
    const float pkOscairn = peak(a.L), pkHot = peak(b.L);
    CHECK(pkOscairn > 1e-3f && pkHot > 1.8f * pkOscairn && pkHot < 2.2f * pkOscairn);

    const std::string saved = b.save();
    CHECK(saved.find(std::string(" com.example.va.hot ") + kHotSha + "\n") != std::string::npos);
    Inst c(true, &assets.host);
    CHECK(c.load(saved) && c.save() == saved);
    char id[65] = {}, sha[65] = {};
    CHECK(c.itemChoice->get_item(c.p, kPicker, id, sha) && !std::strcmp(id, "com.example.va.hot") && !std::strcmp(sha, kHotSha));

    fs::remove_all(tmpRoot, ec);
}

// All 4 curated Roland ABM/ACB models load cleanly via oscairn.assets/draft-5 & oscairn.item-choice/draft-1,
// switch with zero audio-thread allocations, persist in saved states, and render distinct verified audio
// (with stereo BBD spread on JUNO-106 and JX-8P).
TEST(roland_models_load_render_distinct_audio_and_are_no_alloc) {
    struct Spec {
        const char* id;
        const char* name;
        const char* folder;
        const char* sha;
        bool stereo;
    };
    const Spec specs[4] = {
        {"org.oscairn.va.roland-juno-106", "Roland JUNO-106", "Roland JUNO-106.ova-model",
         "1111111111111111111111111111111111111111111111111111111111111111", true},
        {"org.oscairn.va.roland-jupiter-8", "Roland JUPITER-8", "Roland JUPITER-8.ova-model",
         "2222222222222222222222222222222222222222222222222222222222222222", false},
        {"org.oscairn.va.roland-jx-8p", "Roland JX-8P", "Roland JX-8P.ova-model",
         "3333333333333333333333333333333333333333333333333333333333333333", true},
        {"org.oscairn.va.roland-sh-101", "Roland SH-101", "Roland SH-101.ova-model",
         "4444444444444444444444444444444444444444444444444444444444444444", false},
    };

    std::string paths[4];
    std::vector<oscairn_item_t> items;
    items.push_back(anxItem());
    for (int i = 0; i < 4; ++i) {
        paths[i] = std::string(VA_SOURCE_DIR) + "/Models-Roland/" + specs[i].folder + "/model.json";
        items.push_back(AssetsHost::makeItem(specs[i].id, specs[i].name, specs[i].sha, paths[i].c_str()));
    }
    AssetsHost assets(items);

    std::vector<float> audioL[4];
    for (int i = 0; i < 4; ++i) {
        Inst inst(true, &assets.host);
        char msg[256] = {};
        CHECK(inst.itemChoice->set_item(inst.p, kPicker, kModelType, &items[i + 1], msg, sizeof msg));
        char id[65] = {}, sha[65] = {};
        CHECK(inst.itemChoice->get_item(inst.p, kPicker, id, sha));
        CHECK(!std::strcmp(id, specs[i].id) && !std::strcmp(sha, specs[i].sha));

        if (allocGuardAvailable()) inst.guard = true;
        inst.block(128);
        inst.clearAudio();
        inst.block(128, {on(0, 1, 0, 48)});
        inst.run(9600);
        if (allocGuardAvailable()) {
            CHECK_EQ(inst.allocations, 0L);
            inst.guard = false;
        }

        const float pk = peak(inst.L);
        CHECK(pk > 1e-3f);
        for (float s : inst.L) CHECK(std::isfinite(s));
        for (float s : inst.R) CHECK(std::isfinite(s));
        const double stereoDiff = rms(inst.L, inst.R);
        if (specs[i].stereo) {
            CHECK(stereoDiff > 1e-3 * pk);
        } else {
            CHECK(stereoDiff == 0.0);
        }

        // State round-trip persistence.
        const std::string saved = inst.save();
        Inst reloaded(true, &assets.host);
        CHECK(reloaded.load(saved) && reloaded.save() == saved);
        CHECK(reloaded.itemChoice->get_item(reloaded.p, kPicker, id, sha) && !std::strcmp(id, specs[i].id));

        audioL[i] = inst.L;
    }

    for (int i = 0; i < 4; ++i) {
        for (int j = i + 1; j < 4; ++j) {
            const double d = rms(audioL[i], audioL[j]);
            CHECK(d > 1e-4);
        }
    }
}
