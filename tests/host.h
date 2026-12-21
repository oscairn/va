// SPDX-License-Identifier: AGPL-3.0-or-later
// A small CLAP host for the tests. Everything goes through the CLAP ABI and the Oscairn extension
// structs: the built .clap is dlopen'ed, its factory creates the plugin, and nothing of the
// plugin's own code or headers is used.
#pragma once
#include <clap/clap.h>
#include <dlfcn.h>
#include <oscairn-clap/assets.h>
#include <oscairn-clap/memory.h>
#include <oscairn-clap/sound-contexts.h>
#include <oscairn-clap/voice-budget.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <string>
#include <vector>

#include <clap/ext/audio-ports-activation.h>
#include <clap/ext/state.h>

#include "check.h"

extern const char* g_pluginPath;

// alloc_guard.cpp: counts heap allocations made by any code in the process (the plugin included,
// whatever language it is written in) while enabled. Returns false when the platform has no
// interposer here (sanitizer builds).
bool allocGuardAvailable();
const char* allocGuardName();
void allocGuardEnable(bool on);
long allocGuardCount();

constexpr double kRate = 48000;
constexpr const char* kId = "org.oscairn.va";
constexpr const char* kShortRelease = "AmplitudeEGReleaseTime=112";  // patch text: a release of about 90 ms
constexpr const char* kKnobs = " 0.500488759 0.500488759 0.500488759 0.500488759 0.500488759 0.500488759 0.500488759 0.500488759 0 0 0";  // 512 / 1023: the eight knobs, then the ribbon and switches 1-2, in a state
constexpr uint32_t kChoke = 144;  // 3 ms at 48 kHz: the helper's choke time

using Bytes = std::vector<uint8_t>;
template <class T> Bytes bytes(const T& e) { return Bytes(reinterpret_cast<const uint8_t*>(&e), reinterpret_cast<const uint8_t*>(&e) + sizeof e); }
inline Bytes noteEv(uint16_t type, uint32_t t, int32_t id, int16_t ch, int16_t key, double vel = 0.8, int16_t port = 0) {
    clap_event_note_t e{};
    e.header = {sizeof e, t, CLAP_CORE_EVENT_SPACE_ID, type, 0};
    e.note_id = id; e.port_index = port; e.channel = ch; e.key = key; e.velocity = vel;
    return bytes(e);
}
inline Bytes on(uint32_t t, int32_t id, int16_t ch, int16_t key, double vel = 0.8, int16_t port = 0) { return noteEv(CLAP_EVENT_NOTE_ON, t, id, ch, key, vel, port); }
inline Bytes off(uint32_t t, int32_t id, int16_t ch, int16_t key) { return noteEv(CLAP_EVENT_NOTE_OFF, t, id, ch, key, 0); }
inline Bytes choke(uint32_t t, int32_t id, int16_t ch, int16_t key) { return noteEv(CLAP_EVENT_NOTE_CHOKE, t, id, ch, key, 0); }
inline Bytes midi(uint32_t t, uint8_t a, uint8_t b, uint8_t c) {
    clap_event_midi_t e{};
    e.header = {sizeof e, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_MIDI, 0};
    e.data[0] = a; e.data[1] = b; e.data[2] = c;
    return bytes(e);
}
inline Bytes param(uint32_t t, clap_id id, double v, int16_t ch = -1) {
    clap_event_param_value_t e{};
    e.header = {sizeof e, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
    e.param_id = id; e.note_id = -1; e.port_index = -1; e.channel = ch; e.key = -1; e.value = v;
    return bytes(e);
}
inline Bytes volume(uint32_t t, int32_t id, int16_t ch, int16_t key, double v) {
    clap_event_note_expression_t e{};
    e.header = {sizeof e, t, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_EXPRESSION, 0};
    e.expression_id = CLAP_NOTE_EXPRESSION_VOLUME; e.note_id = id; e.port_index = 0; e.channel = ch; e.key = key; e.value = v;
    return bytes(e);
}

struct Rec { uint16_t type; int32_t id; int16_t port, channel, key; uint32_t time; long frame; double value; };

// What the plugin pushed to the host: fixed storage, so that recording never allocates while the
// allocation guard is counting.
struct OutLog {
    std::array<Rec, 4096> buf{};
    uint32_t n = 0, dropped = 0, frames = 0;
    long base = 0;
    bool badTime = false;
    clap_output_events_t api{this, [](const clap_output_events_t* l, const clap_event_header_t* h) {
        auto* o = static_cast<OutLog*>(l->ctx);
        if (h->time >= o->frames) o->badTime = true;
        Rec r{h->type, -1, 0, 0, 0, h->time, o->base + h->time, 0};
        if (h->type == CLAP_EVENT_NOTE_END || h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF || h->type == CLAP_EVENT_NOTE_CHOKE) {
            const auto* e = reinterpret_cast<const clap_event_note_t*>(h);
            r.id = e->note_id; r.port = e->port_index; r.channel = e->channel; r.key = e->key;
        } else if (h->type == CLAP_EVENT_PARAM_VALUE) {
            const auto* e = reinterpret_cast<const clap_event_param_value_t*>(h);
            r.id = int32_t(e->param_id); r.value = e->value;
        }
        if (o->n == o->buf.size()) { ++o->dropped; return false; }
        o->buf[o->n++] = r;
        return true;
    }};
};

struct InList {
    std::vector<Bytes> ev;
    clap_input_events_t api{this, [](const clap_input_events_t* l) { return uint32_t(static_cast<const InList*>(l->ctx)->ev.size()); },
                            [](const clap_input_events_t* l, uint32_t i) { return reinterpret_cast<const clap_event_header_t*>(static_cast<const InList*>(l->ctx)->ev[i].data()); }};
};

struct Stream {
    std::string data;
    size_t pos = 0;
    size_t shortRead = 7;  // short reads on purpose
    clap_ostream_t out{this, [](const clap_ostream_t* s, const void* b, uint64_t n) -> int64_t {
        static_cast<Stream*>(s->ctx)->data.append(static_cast<const char*>(b), size_t(n)); return int64_t(n); }};
    clap_istream_t in{this, [](const clap_istream_t* s, void* b, uint64_t n) -> int64_t {
        auto* st = static_cast<Stream*>(s->ctx);
        const size_t k = std::min<size_t>(size_t(n), std::min(st->shortRead, st->data.size() - st->pos));
        std::memcpy(b, st->data.data() + st->pos, k); st->pos += k; return int64_t(k); }};
};

struct Library {
    void* handle = nullptr;
    const clap_plugin_entry_t* entry = nullptr;
    const clap_plugin_factory_t* factory = nullptr;
    Library() {
        handle = dlopen(g_pluginPath, RTLD_NOW | RTLD_LOCAL);
        if (!handle) { std::printf("  dlopen %s: %s\n", g_pluginPath, dlerror()); ++g_failures; return; }
        entry = static_cast<const clap_plugin_entry_t*>(dlsym(handle, "clap_entry"));
        if (!entry || !entry->init(g_pluginPath)) { std::printf("  no clap_entry or init failed\n"); ++g_failures; entry = nullptr; return; }
        factory = static_cast<const clap_plugin_factory_t*>(entry->get_factory(CLAP_PLUGIN_FACTORY_ID));
    }
};
inline Library& library() { static Library l; return l; }

inline int g_wakes = 0;  // the plugin's request_process calls

inline const clap_host_t* testHost() {
    static const clap_host_t h = {CLAP_VERSION, nullptr, "va-tests", "oscairn", "", "1",
                                  [](const clap_host_t*, const char*) -> const void* { return nullptr; },
                                  [](const clap_host_t*) {}, [](const clap_host_t*) { ++g_wakes; }, [](const clap_host_t*) {}};
    return &h;
}

struct AssetsHost {
    std::vector<oscairn_item_t> items;
    std::vector<oscairn_item_t> snapshot;
    int dirtyCount = 0;
    bool callbackRequested = false;
    clap_host_t host{};
    oscairn_host_assets_t assets{};
    clap_host_state_t hostState{};

    static oscairn_item_t makeItem(const char* id, const char* name, const char* sha256, const char* path,
                                   uint32_t version = 1, const char* type = "org.oscairn.va.model",
                                   const char* library = "org.oscairn.va.yamaha") {
        oscairn_item_t it{};
        std::snprintf(it.type, sizeof it.type, "%s", type);
        std::snprintf(it.id, sizeof it.id, "%s", id);
        std::snprintf(it.name, sizeof it.name, "%s", name);
        std::snprintf(it.sha256, sizeof it.sha256, "%s", sha256);
        std::snprintf(it.library, sizeof it.library, "%s", library);
        std::snprintf(it.path, sizeof it.path, "%s", path);
        it.version = version;
        return it;
    }

    explicit AssetsHost(std::vector<oscairn_item_t> initialItems = {}) : items(std::move(initialItems)) {
        assets.resolve = nullptr;
        assets.library_root = nullptr;
        assets.create = nullptr;
        assets.resolve_sample = nullptr;
        assets.item_count = [](const clap_host_t* h, const char* type, uint32_t max_version) -> uint32_t {
            auto* self = static_cast<AssetsHost*>(h->host_data);
            self->snapshot.clear();
            if (!type) return 0;
            for (const auto& it : self->items) {
                if (!std::strcmp(it.type, type) && (max_version == 0 || it.version <= max_version))
                    self->snapshot.push_back(it);
            }
            return uint32_t(self->snapshot.size());
        };
        assets.item_get = [](const clap_host_t* h, uint32_t index, oscairn_item_t* out) -> bool {
            auto* self = static_cast<AssetsHost*>(h->host_data);
            if (!out || index >= self->snapshot.size()) return false;
            *out = self->snapshot[index];
            return true;
        };
        hostState.mark_dirty = [](const clap_host_t* h) {
            ++static_cast<AssetsHost*>(h->host_data)->dirtyCount;
        };
        host = {CLAP_VERSION, this, "va-tests", "oscairn", "", "1",
                [](const clap_host_t* h, const char* ext) -> const void* {
                    auto* self = static_cast<const AssetsHost*>(h->host_data);
                    if (!std::strcmp(ext, OSCAIRN_EXT_ASSETS)) return &self->assets;
                    if (!std::strcmp(ext, CLAP_EXT_STATE)) return &self->hostState;
                    return nullptr;
                },
                [](const clap_host_t*) {},
                [](const clap_host_t*) { ++g_wakes; },
                [](const clap_host_t* h) { static_cast<AssetsHost*>(h->host_data)->callbackRequested = true; }};
    }
};

struct Inst {
    const clap_plugin_t* p = nullptr;
    const clap_plugin_params_t* params = nullptr;
    const clap_plugin_state_t* state = nullptr;
    const oscairn_plugin_sound_contexts_t* contexts = nullptr;
    const oscairn_plugin_voice_budget_t* budget = nullptr;
    const oscairn_plugin_voice_budget_t* budget2 = nullptr;  // the table under draft 2's ID (with importance)
    const oscairn_plugin_memory_t* memory = nullptr;
    const oscairn_plugin_item_choice_t* itemChoice = nullptr;
    std::vector<Rec> log;       // every event the plugin pushed
    std::vector<float> L, R;    // every sample rendered (the main port)
    uint32_t outputs = 1;       // audio output ports the test host gives (1 to 9)
    bool activatePorts = true;  // activate the ports past the main one before the first block
    std::vector<float> PL[8], PR[8];  // ports 1-8 when given
    const oscairn_plugin_sound_snapshots_t* snapshots = nullptr;
    bool ring = false;          // give a ring-out buffer before each block (oscairn.sound-snapshots)
    std::vector<float> RL[2], RR[2];  // its two pairs: the retiring sounds' and the choked ones' main output
    long frame = 0;
    bool guard = false;         // count heap allocations inside process()
    long allocations = 0;
    bool badStatus = false, badTime = false;
    clap_process_status status = CLAP_PROCESS_CONTINUE;  // what the last block returned

    explicit Inst(bool start = true, const clap_host_t* customHost = nullptr) {
        auto& lib = library();
        if (!lib.factory) return;
        p = lib.factory->create_plugin(lib.factory, customHost ? customHost : testHost(), kId);
        if (!p) { ++g_failures; return; }
        // A host may refuse a plugin with any of these missing.
        if (!p->init || !p->destroy || !p->activate || !p->deactivate || !p->start_processing || !p->stop_processing ||
            !p->reset || !p->process || !p->get_extension || !p->on_main_thread) { ++g_failures; return; }
        p->init(p);
        p->on_main_thread(p);
        params = static_cast<const clap_plugin_params_t*>(p->get_extension(p, CLAP_EXT_PARAMS));
        state = static_cast<const clap_plugin_state_t*>(p->get_extension(p, CLAP_EXT_STATE));
        contexts = static_cast<const oscairn_plugin_sound_contexts_t*>(p->get_extension(p, OSCAIRN_EXT_SOUND_CONTEXTS));
        budget = static_cast<const oscairn_plugin_voice_budget_t*>(p->get_extension(p, OSCAIRN_EXT_VOICE_BUDGET));
        budget2 = static_cast<const oscairn_plugin_voice_budget_t*>(p->get_extension(p, OSCAIRN_EXT_VOICE_BUDGET_DRAFT_2));
        memory = static_cast<const oscairn_plugin_memory_t*>(p->get_extension(p, OSCAIRN_EXT_MEMORY));
        snapshots = static_cast<const oscairn_plugin_sound_snapshots_t*>(p->get_extension(p, OSCAIRN_EXT_SOUND_SNAPSHOTS));
        itemChoice = static_cast<const oscairn_plugin_item_choice_t*>(p->get_extension(p, OSCAIRN_EXT_ITEM_CHOICE));
        if (start) { p->activate(p, kRate, 1, 4096); p->start_processing(p); }
        // The default sound for these tests: the model's defaults with a short release (raw 112: from
        // full sustain the voice ends about 90 ms after the note-off), loaded through the CLAP state.
        if (state) {
            Stream s; s.data = std::string("oscairn-va-state 4\n1 0 64") + kKnobs + " \"vcore-patch/1 " + kShortRelease + "\"\n";
            if (!state->load(p, &s.in)) ++g_failures;
        }
    }
    ~Inst() { if (p) { p->stop_processing(p); p->deactivate(p); p->destroy(p); } }
    Inst(const Inst&) = delete;

    // One block of `frames` with the given events (times within the block, ascending).
    void block(uint32_t frames, const std::vector<Bytes>& events = {}) {
        InList in; in.ev = events;
        OutLog out; out.frames = frames; out.base = frame;
        std::vector<float> l(frames, 0.f), r(frames, 0.f);
        for (auto& x : l) x = 123.f;  // the plugin must overwrite, not add
        for (auto& x : r) x = 123.f;
        std::vector<float> pl[8], pr2[8], ring4[4];
        float* ch[9][2] = {{l.data(), r.data()}};
        for (int k = 0; k < 8; ++k) { pl[k].assign(frames, 123.f); pr2[k].assign(frames, 123.f); ch[k + 1][0] = pl[k].data(); ch[k + 1][1] = pr2[k].data(); }
        clap_audio_buffer_t buf[9]{};
        for (int k = 0; k < 9; ++k) { buf[k].data32 = ch[k]; buf[k].channel_count = 2; }
        float* rch[4];
        for (int k = 0; k < 4; ++k) { ring4[k].assign(frames, 0.f); rch[k] = ring4[k].data(); }
        clap_audio_buffer_t rbuf{}; rbuf.data32 = rch; rbuf.channel_count = 4;
        clap_process_t pr{};
        pr.steady_time = frame; pr.frames_count = frames; pr.in_events = &in.api; pr.out_events = &out.api;
        pr.audio_outputs = buf; pr.audio_outputs_count = outputs;
        if (outputs > 1 && activatePorts && frame == 0) {
            auto act = static_cast<const clap_plugin_audio_ports_activation_t*>(p->get_extension(p, CLAP_EXT_AUDIO_PORTS_ACTIVATION));
            for (uint32_t k = 1; k < outputs; ++k) if (!act || !act->set_active(p, false, k, true, 32)) ++g_failures;
        }
        if (ring) snapshots->ring_out(p, &rbuf);
        if (guard) allocGuardEnable(true);
        const auto st = p->process(p, &pr);
        if (guard) { allocGuardEnable(false); allocations = allocGuardCount(); }
        status = st;
        if (st == CLAP_PROCESS_ERROR) badStatus = true;
        if (out.badTime) badTime = true;
        if (out.dropped) { std::printf("  test log overflowed\n"); ++g_failures; }
        log.insert(log.end(), out.buf.begin(), out.buf.begin() + out.n);
        L.insert(L.end(), l.begin(), l.end()); R.insert(R.end(), r.begin(), r.end());
        for (uint32_t k = 0; k + 1 < outputs; ++k) { PL[k].insert(PL[k].end(), pl[k].begin(), pl[k].end()); PR[k].insert(PR[k].end(), pr2[k].begin(), pr2[k].end()); }
        if (ring) for (int k = 0; k < 2; ++k) { RL[k].insert(RL[k].end(), ring4[2 * k].begin(), ring4[2 * k].end()); RR[k].insert(RR[k].end(), ring4[2 * k + 1].begin(), ring4[2 * k + 1].end()); }
        frame += frames;
    }
    void run(long frames, uint32_t blockSize = 128) {
        for (long done = 0; done < frames; done += blockSize) block(uint32_t(std::min<long>(blockSize, frames - done)));
    }
    int count(uint16_t type, int32_t id) const { int n = 0; for (auto& r : log) n += r.type == type && r.id == id; return n; }
    int ends(int32_t id) const { return count(CLAP_EVENT_NOTE_END, id); }
    int endsTotal() const { return int(std::count_if(log.begin(), log.end(), [](const Rec& r) { return r.type == CLAP_EVENT_NOTE_END; })); }
    const Rec* endOf(int32_t id) const { for (auto& r : log) if (r.type == CLAP_EVENT_NOTE_END && r.id == id) return &r; return nullptr; }
    uint32_t voices() const { double c = 0; return budget->active_voices(p, &c); }
    double value(clap_id id) const { double v = -1; params->get_value(p, id, &v); return v; }
    std::string save() const { Stream s; return state->save(p, &s.out) ? s.data : std::string("<fail>"); }
    bool load(const std::string& d) const { Stream s; s.data = d; return state->load(p, &s.in); }
    void limits(uint32_t limit, std::vector<oscairn_voice_budget_context_t> ctx = {}) const {
        budget->set_limits(p, limit, ctx.data(), uint32_t(ctx.size()));
    }
    void clearAudio() { L.clear(); R.clear(); }
};

// Peak of |sample| over [from, to) of a rendered channel.
inline float peak(const std::vector<float>& v, size_t from = 0, size_t to = SIZE_MAX) {
    float m = 0;
    for (size_t i = from; i < std::min(to, v.size()); ++i) m = std::max(m, std::fabs(v[i]));
    return m;
}
inline bool silent(const Inst& a, size_t from) { return peak(a.L, from) < 1e-6f && peak(a.R, from) < 1e-6f; }
