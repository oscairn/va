// SPDX-License-Identifier: AGPL-3.0-or-later
// The saved states of every published version (tests/states/<version>/, see its README): the current build opens
// each one, reads its parameters back, and plays it as the same sound made from patch text.
#include <filesystem>

#include "host.h"

#ifndef VA_STATES_DIR
#error "VA_STATES_DIR: the directory of tests/states (CMake sets it)"
#endif

namespace {
struct Saved { const char* name; const char* text; std::vector<std::pair<clap_id, double>> values; };
// The sound each state was saved with (tests/states/README.md), as patch text, and the parameters it reads back.
const Saved kSaved[] = {
    {"default", "Osc2OscillatorOutLevel=0", {{0, 1}, {1, 0}, {2, 64}}},
    {"shell", "level=0.6 pan=-0.3 polyphony=8 Osc2OscillatorOutLevel=0", {{0, 0.6}, {1, -0.3}, {2, 8}}},
    {"tone", "knob1=0.25 knob8=1 Filter1FilterCutoff=400 Filter1FilterCutoffEGDepth=300 Osc2OscillatorOutLevel=0",
     {{3, 0.25}, {10, 1}, {18, 400}, {19, 300}}},
};

std::string slurp(const std::filesystem::path& f) {
    FILE* in = std::fopen(f.string().c_str(), "rb");
    std::string s; char buf[4096]; size_t n;
    while (in && (n = std::fread(buf, 1, sizeof buf, in)) > 0) s.append(buf, n);
    if (in) std::fclose(in);
    return s;
}
void play(Inst& a) { a.block(128, {on(0, 1, 0, 48)}); a.run(9600); }
}  // namespace

TEST(saved_states_of_every_published_version_open) {
    int opened = 0;
    for (const auto& dir : std::filesystem::directory_iterator(VA_STATES_DIR)) {
        if (!dir.is_directory()) continue;
        for (const auto& s : kSaved) {
            const auto file = dir.path() / (std::string(s.name) + ".state");
            const std::string data = slurp(file);
            Inst a;
            Stream in; in.data = data;
            if (data.empty() || !a.contexts->state->load(a.p, &in.in)) {
                std::printf("  does not open: %s\n", file.string().c_str());
                ++g_failures;
                continue;
            }
            ++opened;
            for (const auto& [id, v] : s.values) {
                if (std::fabs(a.value(id) - v) > 1e-6) { std::printf("  %s: parameter %u is %g, not %g\n", file.string().c_str(), id, a.value(id), v); ++g_failures; }
            }
            // The current format saves it again as it was saved, and it plays as the sound made from the text.
            Stream again;
            CHECK(a.contexts->state->save(a.p, &again.out) && again.data == data);
            Inst b;
            char msg[160] = {};
            const uint32_t id = b.contexts->prepare(b.p, "Default", nullptr, 0, s.text, nullptr, msg, sizeof msg);
            CHECK(id != CLAP_INVALID_ID);
            b.contexts->select(b.p, id, 0);
            a.clearAudio();
            play(a); play(b);
            CHECK(peak(a.L) > 1e-4f);
            CHECK(a.L == b.L && a.R == b.R);
        }
    }
    CHECK(opened >= 3);
}

// A state loaded into an instance that has played sounds as a fresh instance given it (docs/plugin-porting.md): the sound's
// random sequences start again, by the sound-contexts snapshot and by the CLAP state.
TEST(a_loaded_state_sounds_as_a_fresh_instance) {
    for (const auto& dir : std::filesystem::directory_iterator(VA_STATES_DIR)) {
        if (!dir.is_directory()) continue;
        for (const auto& s : kSaved) {
            const std::string data = slurp(dir.path() / (std::string(s.name) + ".state"));
            Inst fresh; Stream in; in.data = data;
            if (!fresh.contexts->state->load(fresh.p, &in.in)) { ++g_failures; continue; }
            const std::string clap = fresh.save();
            fresh.clearAudio(); play(fresh); play(fresh);
            for (int path = 0; path < 2; ++path) {
                Inst used;
                play(used); play(used);  // draws from its random sequences
                Stream again; again.data = data;
                if (path) used.p->reset(used.p);  // a host resets an instance it gives another state
                CHECK(path ? used.load(clap) : used.contexts->state->load(used.p, &again.in));
                used.clearAudio(); play(used); play(used);
                CHECK(peak(fresh.L) > 1e-4f);
                CHECK(used.L == fresh.L && used.R == fresh.R);
            }
        }
    }
}

// The first render after loading a saved state is the one 0.11.8 gave (every version's states of one name are one sound): sixteen
// samples of it, from that build, hold for a fresh instance and for one that has played (to a tolerance, as platforms round differently).
TEST(first_render_after_loading_is_the_published_one) {
    static const float kRef[3][16] = {
        {-0.017657f, 0.042866f, -0.122545f, -0.060050f, -0.000418f, 0.061221f, 0.120923f, -0.043567f, 0.017290f, 0.078285f, -0.086585f, -0.026116f, 0.034941f, -0.129875f, -0.068428f, -0.008521f},
        {-0.012774f, 0.031013f, -0.088660f, -0.043445f, -0.000302f, 0.044293f, 0.087487f, -0.031520f, 0.012509f, 0.056638f, -0.062643f, -0.018894f, 0.025279f, -0.093963f, -0.049507f, -0.006165f},
        {0.071713f, -0.054485f, 0.001100f, 0.059009f, -0.058096f, 0.019301f, -0.010306f, -0.017542f, 0.052078f, -0.046895f, 0.011829f, 0.027576f, -0.037771f, 0.028721f, -0.016199f, -0.007643f}};
    for (const auto& dir : std::filesystem::directory_iterator(VA_STATES_DIR)) {
        if (!dir.is_directory()) continue;
        for (int n = 0; n < 3; ++n) {
            const std::string data = slurp(dir.path() / (std::string(kSaved[n].name) + ".state"));
            for (int used = 0; used < 2; ++used) {
                Inst a;
                if (used) { play(a); play(a); }
                Stream in; in.data = data;
                CHECK(a.contexts->state->load(a.p, &in.in));
                a.clearAudio(); play(a);
                for (int k = 0; k < 16; ++k)
                    if (a.L.size() < 9728 || std::fabs(a.L[300 + 600 * k] - kRef[n][k]) > 1e-3f) { std::printf("  %s %s (%s) sample %d\n", dir.path().string().c_str(), kSaved[n].name, used ? "used" : "fresh", k); ++g_failures; break; }
            }
        }
    }
}
