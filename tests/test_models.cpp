// SPDX-License-Identifier: AGPL-3.0-or-later
// The models (docs/models.md): 0 Neutral (the default, and every sound saved without a model id), 1 Yamaha AN-X (Neutral's laws
// plus the 17 Hz first-order high-pass on every sound and the inverted output). The selector is parameter 67.
#include <cmath>
#include "host.h"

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

TEST(a_state_with_no_model_id_is_neutral_and_saves_without_one) {
    Inst a;
    CHECK_EQ(a.value(kModel), 0.0);
    const std::string s = a.save();
    Inst b;
    CHECK(b.load(s) && b.value(kModel) == 0 && b.save() == s);  // no model token written for Neutral: the 0.12.1 bytes
    Inst c; c.block(128, {param(0, kModel, 0)}); c.clearAudio();
    play(b); play(c);
    CHECK(b.L == c.L && b.R == c.R && peak(b.L) > 1e-4f);
}

TEST(model_is_a_stepped_parameter_with_names_and_a_state_field) {
    Inst a;
    clap_param_info_t info{};
    CHECK(a.params->get_info(a.p, kModel, &info) && !std::strcmp(info.name, "Model") && (info.flags & CLAP_PARAM_IS_STEPPED));
    CHECK(info.min_value == 0 && info.max_value == 1 && info.default_value == 0);
    char t[64] = {}; double v = -1;
    CHECK(a.params->value_to_text(a.p, kModel, 0, t, sizeof t) && !std::strcmp(t, "Neutral"));
    CHECK(a.params->text_to_value(a.p, kModel, t, &v) && v == 0);
    CHECK(a.params->value_to_text(a.p, kModel, 1, t, sizeof t) && !std::strcmp(t, "Yamaha AN-X"));
    CHECK(a.params->text_to_value(a.p, kModel, "yamaha an-x", &v) && v == 1);
    a.block(128, {param(0, kModel, 1)});
    CHECK_EQ(a.value(kModel), 1.0);
    const std::string s = a.save();
    Inst b;
    CHECK(b.load(s) && b.value(kModel) == 1 && b.save() == s);
    Inst c;
    char msg[160] = {};
    const uint32_t id = c.contexts->prepare(c.p, "x", nullptr, 0, "model=1", nullptr, msg, sizeof msg);
    CHECK(id != CLAP_INVALID_ID);
    CHECK(c.contexts->prepare(c.p, "y", nullptr, 0, "model=2", nullptr, msg, sizeof msg) == CLAP_INVALID_ID);
}

// Yamaha AN-X is Neutral's output through a 17 Hz first-order high-pass, inverted: at key 12 (about 16 Hz) the high-pass
// is most of the difference, and 17 Hz fits closer than 12 or 24 Hz.
TEST(an_x_is_the_neutral_sound_through_a_17_hz_high_pass_inverted) {
    Inst a, b;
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
    Inst a, b;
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
