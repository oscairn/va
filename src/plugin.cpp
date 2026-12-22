// SPDX-License-Identifier: AGPL-3.0-or-later
// The plugin shell: CLAP entry, parameters, state, and the Oscairn host contract for an
// instrument (oscairn.sound-contexts, oscairn.voice-budget, oscairn.memory), around the DSP
// core behind engine.h. Sound contexts, selection, note ownership, NOTE_END and the voice
// budget's order come from the Oscairn SDK's helpers (oscairn-clap/sound-contexts-plugin.hpp and
// voice-budget-plugin.hpp); what is written here is what is specific to this plugin.
#include <oscairn-clap/assets.h>
#include <oscairn-clap/memory.h>
#include <oscairn-clap/sound-contexts-plugin.hpp>
#include <oscairn-clap/ui.h>
#include <clap/ext/audio-ports-activation.h>
#include <clap/ext/log.h>
#include <clap/ext/state.h>

#include <algorithm>
#include <cmath>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <iomanip>
#include <memory>
#include <mutex>
#include <sstream>
#include <vector>

#include "engine.h"
#include "identity.h"

namespace va {
namespace {

constexpr const char* kStateHeader = "oscairn-va-state 5";      // the CLAP state: the default sound (state 4, before the
constexpr const char* kStateHeader4 = "oscairn-va-state 4";     // output bus, still reads)
constexpr const char* kSnapshotHeader = "oscairn-va-contexts/5"; // the sound-contexts snapshot (one token)
constexpr size_t kMaxStateBytes = 1 << 18;  // eight sounds of every raw parameter, as text
constexpr uint32_t kMaxDeviceVoices = 128, kMaxDeviceVoicesPerSound = 64;

// A device cap from the environment: a whole decimal number in 1..ceiling, else none (0).
uint32_t envCap(const char* name, long ceiling) {
    const char* e = std::getenv(name);
    char* end = nullptr;
    const long v = e && *e ? std::strtol(e, &end, 10) : 0;
    return e && *e && !*end && v >= 1 && v <= ceiling ? uint32_t(v) : 0;
}
// The tighter of a host limit and a cap; 0 means none.
uint32_t tighter(uint32_t host, uint32_t cap) { return host && (!cap || host < cap) ? host : cap; }

// The plugin binary's path from clap_entry.init: used as a fallback location for
// Items/org.oscairn.va.model/ (and legacy Models/) when running under a host without oscairn.assets.
std::mutex& pluginPathMutex() { static std::mutex m; return m; }
std::string& pluginPathStorage() { static std::string p; return p; }

bool equalsIgnoreCase(const char* a, const char* b) {
    while (*a && *b && std::tolower(static_cast<unsigned char>(*a)) == std::tolower(static_cast<unsigned char>(*b))) ++a, ++b;
    return !*a && !*b;
}

// Copy `text` into a C buffer of `cap` bytes, NUL-terminated and truncated at a UTF-8 boundary.
void writeCStr(char* dst, uint32_t cap, const std::string& text) {
    if (!dst || cap == 0) return;
    size_t n = std::min<size_t>(text.size(), size_t(cap - 1));
    while (n > 0 && (static_cast<unsigned char>(text[n]) & 0xC0u) == 0x80u) --n;
    if (n > 0) std::memcpy(dst, text.data(), n);
    dst[n] = '\0';
}

// Read a NUL-terminated string from a fixed-size C buffer (returns false if not NUL-terminated).
template <size_t N>
bool readFixedCStr(const char (&buf)[N], std::string& out) {
    const void* nul = std::memchr(buf, 0, N);
    if (!nul) return false;
    out.assign(buf, static_cast<const char*>(nul) - buf);
    return true;
}

// Discover installed models via oscairn.assets/draft-5 (item_count / item_get), or fall back to
// scanning <Name>.ova-model/model.json folders beside the .clap bundle on hosts without draft 5.
std::vector<Model> discoverModels(const clap_host_t* host, std::vector<std::string>& refused) {
    namespace fs = std::filesystem;
    const oscairn_host_assets_t* assets = nullptr;
    if (host && host->get_extension) {
        assets = static_cast<const oscairn_host_assets_t*>(host->get_extension(host, OSCAIRN_EXT_ASSETS));
    }
    if (assets && assets->item_count && assets->item_get) {
        std::vector<Model> out;
        out.push_back(builtInModel());
        const uint32_t count = std::min<uint32_t>(
            assets->item_count(host, kModelFormat, uint32_t(kModelVersion)), OSCAIRN_ITEMS_MAX);
        for (uint32_t i = 0; i < count; ++i) {
            if (out.size() >= kMaxModels) break;
            oscairn_item_t item{};
            if (!assets->item_get(host, i, &item)) break;
            std::string itemId, itemSha, itemPath;
            if (!readFixedCStr(item.id, itemId) || itemId.empty() || isBuiltInModelToken(itemId)) continue;
            if (!readFixedCStr(item.sha256, itemSha)) continue;
            if (!readFixedCStr(item.path, itemPath) || itemPath.empty()) continue;
            if (item.version > uint32_t(kModelVersion)) continue;
            Model m;
            std::string err;
            if (!readModelFile(itemPath, m, err)) {
                refused.push_back(err);
                continue;
            }
            if (m.id != itemId) {
                refused.push_back(itemPath + ": its id is " + m.id + ", expected " + itemId);
                continue;
            }
            m.sha256 = itemSha;
            bool dup = false;
            for (const auto& prev : out) {
                if (prev.id == m.id && prev.sha256 == m.sha256) { dup = true; break; }
            }
            if (dup) continue;
            out.push_back(std::move(m));
        }
        return out;
    }
    std::vector<std::string> folders;
    std::string pluginPath;
    {
        std::lock_guard<std::mutex> g(pluginPathMutex());
        pluginPath = pluginPathStorage();
    }
    if (!pluginPath.empty()) {
        const fs::path dir = fs::path(pluginPath).parent_path();
        if (!dir.empty()) {
            folders.push_back((dir / "Oscairn VA" / "Items" / kModelFormat).string());
            folders.push_back((dir / "Items" / kModelFormat).string());
            folders.push_back((dir / "Oscairn VA" / "Models").string());
            folders.push_back((dir / "Models").string());
        }
    }
    return listModels(folders, refused);
}

struct Voice : oscairn::contexts::VoiceBase {};

// The lowest set bit's index (m != 0).
inline uint32_t lowBit(uint64_t m) {
#if defined(_MSC_VER) && !defined(__clang__)
    unsigned long i; _BitScanForward64(&i, m); return uint32_t(i);
#else
    return uint32_t(__builtin_ctzll(m));
#endif
}
static_assert(kVoices <= 64, "the active voices are one 64-bit mask");

struct Plugin : oscairn::contexts::Engine<Plugin, Voice, Patch, kContexts, kVoices> {
    using Base = oscairn::contexts::Engine<Plugin, Voice, Patch, kContexts, kVoices>;
    static constexpr const char* stateVersion = kSnapshotHeader;
    static constexpr size_t maxStateBytes = kMaxStateBytes;
    static constexpr bool volumeExpressions = true;  // the core multiplies by the note's volume

    const clap_host_t* host;
    const clap_host_log_t* hostLog = nullptr;
    const clap_host_state_t* hostState = nullptr;
    std::unique_ptr<va::Engine> core = makeEngine();
    std::vector<Model> models = {builtInModel()};
    std::array<std::atomic<float>, kParamCount> values{};  // what get_value shows: the sound on channel 0
    oscairn::voices::Limits budget;                         // audio thread: as set_limits gave them
    const uint32_t deviceCap = envCap(kEnvMaxVoices, kMaxDeviceVoices);
    const uint32_t soundCap = envCap(kEnvMaxVoicesPerSound, kMaxDeviceVoicesPerSound);
    std::array<bool, kVoices> choking{};  // the core was told to fade this voice
    struct Owed { int32_t id; int16_t channel, key; };
    std::array<Owed, kVoices> owed{};     // notes a snapshot load ended; NOTE_END at the next block's start
    uint32_t owedCount = 0;
    uint32_t shownSlot = 0;               // the sound whose values `values` holds
    uint64_t live = 0;                    // audio thread: the active voices (start sets, voiceFinished clears); per-block loops visit only these
    std::array<std::atomic<bool>, kPorts> portActive{};  // output ports 1-8 as the host set them (not saved); 0 is always used
    double sampleRate = 48000;
    uint32_t maxBlock = 0;

    explicit Plugin(const clap_host_t* h) : host(h) {
        plugin = {&kDescriptor, this, init, destroy, activate, deactivate, startProcessing, stopProcessing, reset, process, getExtension, onMainThread};
        for (uint32_t i = 0; i < kParamCount; ++i) values[i].store(float(kParams[i].def));
    }

    double paramMax(Param p) const { return p == kModel ? double(models.size() - 1) : kParams[p].max; }
    float clampParam(Param p, double x) const {
        const auto& i = kParams[p];
        const double hi = paramMax(p);
        x = std::min(std::max(x, i.min), hi);
        return float(i.stepped ? std::round(x) : x);
    }
    bool validValue(Param p, double x) const { return std::isfinite(x) && x >= kParams[p].min && x <= paramMax(p); }

    void log(clap_log_severity severity, const std::string& msg) const {
        if (hostLog && hostLog->log) hostLog->log(host, severity, msg.c_str());
        else std::fprintf(stderr, "Oscairn VA: %s\n", msg.c_str());
    }
    void markDirty() const {
        if (hostState && hostState->mark_dirty) hostState->mark_dirty(host);
    }

    int findModelById(const std::string& id, const std::string& sha = {}) const {
        const std::string cid = canonicalModelId(id);
        if (cid == kBuiltInModelId) return 0;
        if (!sha.empty()) {
            for (size_t i = 1; i < models.size(); ++i)
                if (models[i].id == cid && models[i].sha256 == sha) return int(i);
            for (size_t i = 1; i < models.size(); ++i)
                if (models[i].sha256 == sha) return int(i);
        }
        for (size_t i = 1; i < models.size(); ++i)
            if (models[i].id == cid) return int(i);
        return -1;
    }

    void setPatchModel(Patch& p, uint32_t idx, const std::string& fallbackSha = {}) const {
        if (idx == 0 || idx >= models.size()) {
            p.modelId.clear();
            p.modelSha256.clear();
            p.modelParams = vcore::ModelParams{};
            p.p[kModel].set(0.f);
            return;
        }
        const auto& m = models[idx];
        p.modelId = m.id;
        p.modelSha256 = !m.sha256.empty() ? m.sha256 : fallbackSha;
        p.modelParams = m.params;
        p.p[kModel].set(float(idx));
    }

    void resolveStateModel(const std::string& tok, const std::string& sha, Patch& p) const {
        if (isBuiltInModelToken(tok)) { setPatchModel(p, 0); return; }
        const std::string cid = canonicalModelId(tok);
        const int idx = findModelById(cid, sha);
        if (idx >= 0) { setPatchModel(p, uint32_t(idx), sha); return; }
        log(CLAP_LOG_WARNING, "model '" + cid + "' is not installed; falling back to Oscairn");
        setPatchModel(p, 0);
    }

    // ---- notes -------------------------------------------------------------------------
    // A note-on the plugin cannot start still ends (the host holds a slot for it until then),
    // with the fields it came with.
    void endNoteAs(const clap_event_note_t& n) {
        if (!output) return;
        clap_event_note_t end{};
        end.header = {sizeof(end), eventTime, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_NOTE_END, 0};
        end.note_id = n.note_id; end.port_index = n.port_index; end.channel = n.channel; end.key = n.key;
        output->try_push(output, &end.header);
    }
    void noteOn(const clap_event_note_t& n) {
        if (n.port_index != 0 || n.channel < 0 || n.channel > 15 || n.key < 0 || n.key > 127) return endNoteAs(n);
        Base::noteOn(n);
    }
    bool accepts(const Patch& p, const clap_event_note_t& n) { return keySounds(p, n.key, n.velocity); }
    bool mono(const Context& c) const { return va::mono(c.patch); }  // its notes share one voice
    // The engine voices one note of the sound takes (its unison copies). The budget counts notes, which it gives up only whole.
    static uint32_t width(const Context& c) { return unisonVoices(c.patch); }
    uint32_t index(const Voice& v) const { return uint32_t(&v - voices.data()); }
    void start(Voice& v, Context& c) {
        const uint32_t i = index(v);
        live |= uint64_t(1) << i; liveIn[uint32_t(&c - contexts.data())] |= uint64_t(1) << i;
        makeRoom(c, i);
        core->noteOn(i, uint32_t(&c - contexts.data()), v.channel, v.key, v.velocity);
    }
    void release(Voice& v) { core->noteOff(index(v)); }
    // Every way a note's voice ends (released out, choked, stolen, reset): free the core's slot.
    void voiceFinished(Voice& v) { core->kill(index(v)); choking[index(v)] = false; live &= ~(uint64_t(1) << index(v)); liveIn[v.context] &= ~(uint64_t(1) << index(v)); }
    double loudness(const Voice& v) const { return core->voice(index(v)).level; }
    void applyExpression(const clap_event_note_expression_t& e) {
        Base::applyExpression(e);
        if (e.port_index > 0) return;
        if (e.expression_id == CLAP_NOTE_EXPRESSION_PRESSURE) {
            if (!std::isfinite(e.value)) return;
            if (e.note_id < 0 && e.key < 0) {  // channel-wide wildcard: aftertouch, box source 2
                if (e.channel >= 0 && e.channel < 16) core->setController(e.channel, 2, e.value);
            } else {  // targeted note/key expression: per-voice polyphonic aftertouch (key controller sets)
                for (uint32_t i = 0; i < kVoices; ++i) if (matches(voices[i], e.note_id, e.key, e.channel)) core->setVoicePressure(i, e.value);
            }
            return;
        }
        if (e.expression_id != CLAP_NOTE_EXPRESSION_VOLUME) return;
        for (uint32_t i = 0; i < kVoices; ++i) if (matches(voices[i], e.note_id, e.key, e.channel)) core->setVolume(i, voices[i].volume);
    }
    // MIDI controllers the controller boxes take (docs/parameters.md): the reference's default numbers, of those a host
    // passes to a plugin (the ribbon, the switches and the knobs are parameters).
    void applyMidi(const clap_event_midi_t& e) {
        Base::applyMidi(e);
        if (e.port_index) return;
        const int ch = e.data[0] & 15, kind = e.data[0] & 0xf0;
        if (kind == 0xe0) core->setPitchBend(int16_t(ch), channelBend[ch]);
        else if (kind == 0xd0) core->setController(int16_t(ch), 2, (e.data[1] & 127) / 127.0);
        else if (kind == 0xa0) core->setKeyPressure(int16_t(ch), int16_t(e.data[1] & 127), (e.data[2] & 127) / 127.0);
        else if (kind == 0xb0) {
            int source = -2;
            switch (e.data[1]) {
            case 1: source = 1; break;    // mod wheel
            case 2: source = 7; break;    // breath
            case 11: source = 3; break;   // foot controller 1
            case 121: source = -1; break; // reset all controllers
            default: break;
            }
            if (source != -2) core->setController(int16_t(ch), source, (e.data[2] & 127) / 127.0);
        }
    }
    // A sound-context snapshot load (the helper's loadSnapshot calls this): sound stops at once,
    // and a note that was sounding still gets its NOTE_END at the start of the next block
    // (there is no output queue now).
    void resetVoices() {
        for (const auto& v : voices)
            if (v.active && owedCount < owed.size()) owed[owedCount++] = {v.noteId, v.channel, v.key};
        core->reset();
        choking.fill(false);
        Base::resetVoices();
    }
    // CLAP reset: immediate and complete. Every voice ends silently, every note id is forgotten
    // (also the ones a snapshot load still owed an end), and the next block says nothing about them.
    void silence() {
        owedCount = 0;
        core->reset();
        choking.fill(false);
        Base::resetVoices();
    }

    // ---- oscairn.voice-budget -----------------------------------------------------------
    // Past the host's limits and the device caps, voices are given up in voice-budget.h's order
    // (the SDK's victim(), and past a lowered limit what importance listed first) and fade out over
    // the choke time. Audio thread only.
    // A voice the host sees is a note, the unit the shell gives up: a unison note's 2 or 4 engine voices are never given up apart,
    // so the host's limits, the count and the cost are per note. The sound's Polyphony Limit and the device caps stay in engine
    // voices (a sound's become notes at its width), and each sound's engine pool (vcore::kMaxVoices) bounds its notes' widths.
    static void setLimits(const clap_plugin_t* p, uint32_t limit, const oscairn_voice_budget_context_t* list, uint32_t count) {
        self(p).budget.set(limit, list, count);
    }
    static uint32_t activeVoices(const clap_plugin_t* p, double* cost) {
        auto& s = self(p);
        if (cost) *cost = s.voiceCost();
        uint32_t n = 0;
        for (uint64_t m = s.live; m; m &= m - 1) ++n;  // the notes, fading ones included
        return n;
    }
    // One note's estimated cost (microseconds a block): the costliest note of the sounds in use (an engine voice's cost from
    // its plan, times the note's width), before any note has sounded.
    double voiceCost() const {
        double worst = 0;
        for (uint32_t i = 0; i < kContexts; ++i)
            if (contexts[i].prepared) worst = std::max(worst, core->cost(i).voiceMicros * width(contexts[i]));
        return worst;
    }
    uint32_t instanceLimit() const { return budget.limit; }  // notes; deviceCap bounds the engine voices (makeRoom, keepWithinLimits)
    oscairn_voice_budget_context_t soundLimits(const Context& c) const {
        auto own = budget.of(c.id, c.selected.load(std::memory_order_relaxed) != 0);
        const uint32_t engine = tighter(soundCap, uint32_t(std::lround(clampParam(kPolyphony, c.patch.p[kPolyphony].get()))));  // engine voices
        own.limit = tighter(own.limit, std::max<uint32_t>(1, engine / width(c)));  // in notes at the sound's width now, one at least
        return own;
    }
    struct Described {
        std::array<oscairn::voices::Candidate, kVoices> c{};
        std::array<bool, kVoices> present{};
        std::array<uint8_t, kVoices> width{};  // each note's engine voices
        // The notes kept (not fading out), or with `engine` their engine voices.
        uint32_t keeping(uint32_t id = oscairn::voices::none, bool engine = false) const {
            uint32_t n = 0;
            for (uint32_t i = 0; i < kVoices; ++i) n += present[i] && !c[i].ending && (id == oscairn::voices::none || c[i].context == id) ? (engine ? width[i] : 1) : 0;
            return n;
        }
    };
    // Every voice but `except`, as the order sees it: one Candidate a note, its weight the engine voices it runs. Held: its key
    // is down; pedaled: its key is up and the sustain pedal holds it. Its loudness is its gain at the output (the sound's level
    // included) and its age the note-on serial; ageMs is from the host's steady_time, at eventTime.
    void describe(Described& d, uint32_t except) const {
        for (uint64_t m = live; m; m &= m - 1) {
            const uint32_t i = lowBit(m);
            const auto& v = voices[i];
            d.present[i] = v.active && i != except;
            if (!d.present[i]) continue;
            const auto& c = contexts[v.context];
            d.width[i] = uint8_t(width(c));
            const double ageMs = steadyTime < 0 || v.startedAt < 0 ? -1.0 : double(steadyTime + eventTime - v.startedAt) * 1000.0 / voiceRate;
            d.c[i] = {c.id, c.selected.load(std::memory_order_relaxed) != 0, v.held, v.chokeLength != 0, false, core->output(i), v.started, v.pedaled, ageMs, float(d.width[i])};
        }
    }
    int victim(const Described& d, uint32_t incoming, uint32_t only = oscairn::voices::none) const {
        return oscairn::voices::victim(kVoices, [&](size_t i) { return d.present[i] ? &d.c[i] : nullptr; }, budget, incoming, only);
    }
    // Past a lowered limit: the notes the last importance report listed, in its order, while they sound; then victim()'s.
    int listed(const Described& d, uint32_t only = oscairn::voices::none) {
        return importanceReport.next(kVoices, [&](size_t i) { return d.present[i] ? &d.c[i] : nullptr; }, budget, only);
    }
    // To make room for a note in `incoming`: a listed note first, as listed() gives it; when none is left (next() would fall back
    // to victim() without the incoming note), victim()'s with it.
    int roomVictim(const Described& d, uint32_t incoming, uint32_t only) {
        const int i = listed(d, only);
        if (i >= 0)
            for (uint32_t k = 0; k < importanceReport.count; ++k) {
                const auto& l = importanceReport.lists[k];
                for (uint32_t e = 0; e < l.out.count; ++e)
                    if (l.least[e].index == size_t(i) && l.least[e].c.age == d.c[size_t(i)].age && l.least[e].c.context == d.c[size_t(i)].context) return i;
            }
        return victim(d, incoming, only);
    }
    // Draft 2, after each block: each sound's least important notes (importanceReport is the helper's, kept for next()).
    static uint32_t importance(const clap_plugin_t* p, oscairn_voice_budget_importance_t* lists, uint32_t capacity) {
        auto& s = self(p);
        if (!s.live) { s.importanceReport.list(0, [](size_t) { return (const oscairn::voices::Candidate*)nullptr; }, s.budget); return 0; }  // at rest: no description
        Described d; s.describe(d, kVoices);
        s.importanceReport.list(kVoices, [&](size_t i) { return d.present[i] ? &d.c[i] : nullptr; }, s.budget);
        return s.importanceReport.write(lists, capacity);
    }
    bool giveUp(Described& d, int i) {
        if (i < 0) return false;
        fadeOut(i);
        core->choke(uint32_t(i), chokeFrames);
        choking[size_t(i)] = true;
        d.c[size_t(i)].ending = true;
        return true;
    }
    // Before a note starts in `c`: room for it within the limits and the device cap (engine voices; a cap under one note's still
    // lets that note sound), and for its engine voices in the sound's pool (whole notes of the sound go; the core then cuts the
    // fading ones it needs). A mono sound's note takes its sounding voices over.
    void makeRoom(const Context& c, uint32_t self_) {
        Described d; describe(d, self_);
        const uint32_t own = soundLimits(c).limit, cap = instanceLimit(), n = width(c);
        while (own && d.keeping(c.id) + 1 > own && giveUp(d, roomVictim(d, c.id, c.id))) {}
        while (!mono(c) && d.keeping(c.id, true) + n > vcore::kMaxVoices && giveUp(d, roomVictim(d, c.id, c.id))) {}
        while (cap && d.keeping() + 1 > cap && giveUp(d, roomVictim(d, c.id, oscairn::voices::none))) {}
        while (deviceCap && d.keeping(oscairn::voices::none, true) + n > std::max(deviceCap, n) && giveUp(d, roomVictim(d, c.id, oscairn::voices::none))) {}
    }
    // Whether every sound and the instance keep at most their limits (Described::keeping's count, without the core's levels).
    bool withinLimits() const {
        std::array<uint32_t, kContexts> n{};
        uint32_t all = 0, engine = 0, widest = 1;
        for (uint64_t m = live; m; m &= m - 1) {
            const auto& v = voices[lowBit(m)];
            if (!v.active || v.chokeLength) continue;
            const uint32_t w = width(contexts[v.context]);
            ++n[v.context]; ++all; engine += w; widest = std::max(widest, w);
        }
        const uint32_t cap = instanceLimit();
        if ((cap && all > cap) || (deviceCap && engine > std::max(deviceCap, widest))) return false;
        for (uint32_t slot = 0; slot < kContexts; ++slot)
            if (n[slot] && contexts[slot].users.load(std::memory_order_acquire)) {
                const uint32_t own = soundLimits(contexts[slot]).limit;
                if (own && n[slot] > own) return false;
            }
        return true;
    }
    // At a block's start: owed NOTE_ENDs, then voices past a limit set_limits lowered fade out.
    void keepWithinLimits() {
        for (uint32_t i = 0; i < owedCount; ++i) {
            clap_event_note_t n{}; n.note_id = owed[i].id; n.channel = owed[i].channel; n.key = owed[i].key;
            endNoteAs(n);
        }
        owedCount = 0;
        if (selected[0] != shownSlot) selectedGlobally(contexts[selected[0]], output);  // channel 0 was given another sound
        if (withinLimits()) return;  // the common block: nothing to give up, so no description of every voice
        Described d; describe(d, kVoices);
        for (uint32_t slot = 0; slot < kContexts; ++slot) {
            const auto& c = contexts[slot];
            if (!c.users.load(std::memory_order_acquire)) continue;
            const uint32_t own = soundLimits(c).limit;
            while (own && d.keeping(c.id) > own && giveUp(d, listed(d, c.id))) {}
        }
        const uint32_t cap = instanceLimit();
        while (cap && d.keeping() > cap && giveUp(d, listed(d))) {}
        uint32_t widest = 1;  // a cap under one note's engine voices still lets that one note sound
        for (uint32_t i = 0; i < kVoices; ++i) if (d.present[i] && !d.c[i].ending) widest = std::max<uint32_t>(widest, d.width[i]);
        while (deviceCap && d.keeping(oscairn::voices::none, true) > std::max(deviceCap, widest) && giveUp(d, listed(d))) {}
    }

    // ---- rendering ----------------------------------------------------------------------
    // Each context renders on its own, up to an event only when the event concerns it (its channel's, or every
    // channel's), so that one part's events never split another's control steps: a sound sharing the instance plays as
    // it would alone in an instance of its own. The ports are set at the block's start; a context's outputs (its bus, or
    // the ring-out buffer) when it first renders in the block, so a block at rest looks at no context.
    std::array<float*, kContexts> busL{}, busR{};  // audio thread, this block: each context's outputs (once `placed`)
    std::array<float*, kPorts> portL{}, portR{};   // audio thread, this block: each port's channels (main where not active)
    uint32_t placed = 0;                           // audio thread, this block: the contexts whose outputs are set
    std::array<uint64_t, kContexts> liveIn{};      // audio thread: each context's active voices (as `live`)
    std::array<uint32_t, kContexts> seen{};        // audio thread: the core's changes() when each context last looked at its voices
    void outputs(const clap_process_t* pr) {
        const uint32_t frames = pr->frames_count;
        placed = 0;
        if (pr->audio_outputs_count == 1 && !ringOut) {  // the main port only: every sound plays there
            float* const* o = pr->audio_outputs[0].data32;
            std::memset(o[0], 0, frames * sizeof(float)); std::memset(o[1], 0, frames * sizeof(float));
            portL.fill(o[0]); portR.fill(o[1]);
            return;
        }
        for (uint32_t k = 0; k < kPorts; ++k) {  // ports 1-8 where the host gives and activated them, else main
            float* const* o = k < pr->audio_outputs_count ? pr->audio_outputs[k].data32 : nullptr;
            const bool own = o && o[0] && o[1] && pr->audio_outputs[k].channel_count >= 2 && (k == 0 || portActive[k].load(std::memory_order_relaxed));
            portL[k] = own ? o[0] : portL[0]; portR[k] = own ? o[1] : portR[0];
            if (own) { std::memset(o[0], 0, frames * sizeof(float)); std::memset(o[1], 0, frames * sizeof(float)); }
        }
    }
    void place(uint32_t slot) {  // a retiring sound's main output rings out (oscairn.sound-snapshots)
        if (placed >> slot & 1) return;
        placed |= 1u << slot;
        const uint32_t bus = uint32_t(clampParam(kBus, contexts[slot].patch.p[kBus].get()));
        const auto* ring = bus ? nullptr : retiring(slot);
        busL[slot] = ring ? ring[0] : portL[bus]; busR[slot] = ring ? ring[1] : portR[bus];
    }
    // The contexts an event acts on: those its channel selects or has voices of, or all.
    uint32_t concerned(const clap_event_header_t* h) const {
        constexpr uint32_t all = (1u << kContexts) - 1;
        int ch = -1;
        switch (h->type) {
        case CLAP_EVENT_PARAM_VALUE: ch = reinterpret_cast<const clap_event_param_value_t*>(h)->channel; break;
        case CLAP_EVENT_PARAM_MOD: ch = reinterpret_cast<const clap_event_param_mod_t*>(h)->channel; break;
        case CLAP_EVENT_NOTE_ON: case CLAP_EVENT_NOTE_OFF: case CLAP_EVENT_NOTE_CHOKE: ch = reinterpret_cast<const clap_event_note_t*>(h)->channel; break;
        case CLAP_EVENT_NOTE_EXPRESSION: ch = reinterpret_cast<const clap_event_note_expression_t*>(h)->channel; break;
        case CLAP_EVENT_MIDI: ch = reinterpret_cast<const clap_event_midi_t*>(h)->data[0] & 15; break;
        default: return 0;
        }
        if (ch < 0 || ch > 15) return all;
        uint32_t m = 1u << selected[size_t(ch)];
        for (uint64_t v = live; v; v &= v - 1) if (voices[lowBit(v)].channel == ch) m |= 1u << voices[lowBit(v)].context;
        return m;
    }
    // Context c from frame `from` to `to`: its voices' chokes begin in the core, it renders, and its notes the core
    // finished or whose choke faded out end.
    void renderContext(uint32_t c, uint32_t from, uint32_t to) {
        const uint64_t mine = liveIn[c];
        if (to <= from || !mine) return;
        place(c);
        bool fading = false;
        for (uint64_t m = mine; m; m &= m - 1)
            if (const uint32_t i = lowBit(m); voices[i].chokeLength) {
                fading = true;
                if (!choking[i]) { core->choke(i, std::max<uint32_t>(1, voices[i].chokeLeft)); choking[i] = true; }
            }
        float* l[kContexts]; float* r[kContexts];
        for (uint32_t k = 0; k < kContexts; ++k) l[k] = busL[c] + from, r[k] = busR[c] + from;
        core->render(l, r, to - from, 1u << c);
        if (!fading && core->changes() == seen[c]) return;  // every voice of it still sounds, none counts down: nothing to end
        seen[c] = core->changes();
        const auto at = eventTime; eventTime = to - 1;
        for (uint64_t m = mine; m; m &= m - 1) {
            auto& v = voices[lowBit(m)];
            if (!v.active) continue;
            if (!core->voice(lowBit(m)).sounding) { finishVoice(v); continue; }
            if (!v.chokeLength) continue;
            v.chokeLeft = v.chokeLeft > to - from ? v.chokeLeft - (to - from) : 0;
            if (!v.chokeLeft) finishVoice(v);
        }
        eventTime = at;
    }
    static clap_process_status process(const clap_plugin_t* p, const clap_process_t* pr) {
        auto& s = self(p);
        if (pr->audio_outputs_count < 1 || pr->audio_outputs[0].channel_count < 2 || !pr->audio_outputs[0].data32 ||
            !pr->audio_outputs[0].data32[0] || !pr->audio_outputs[0].data32[1])
            return CLAP_PROCESS_ERROR;
        if (pr->transport && (pr->transport->flags & CLAP_TRANSPORT_HAS_TEMPO)) s.core->setTempo(pr->transport->tempo);
        s.output = pr->out_events; s.eventTime = 0; s.steadyTime = pr->steady_time;
        // after the block, eventTime is its end: the ages importance reports are the next block's start
        struct ClearOutput { Plugin& s; uint32_t frames; ~ClearOutput() { s.output = nullptr; s.ringOut = nullptr; s.eventTime = frames; } } clearOutput{s, pr->frames_count};
        const uint32_t frames = pr->frames_count, count = pr->in_events->size(pr->in_events);
        if (!count && s.idle()) { s.outputs(pr); return CLAP_PROCESS_SLEEP; }  // nothing sounds, nothing is queued, nothing arrived
        s.applySelections(pr->out_events);
        s.keepWithinLimits();
        s.outputs(pr);
        std::array<uint32_t, kContexts> done{};
        for (uint32_t e = 0; e < count; ++e) {
            const auto* h = pr->in_events->get(pr->in_events, e);
            if (h->space_id != CLAP_CORE_EVENT_SPACE_ID) continue;
            const uint32_t at = h->time < frames ? h->time : frames;
            for (uint32_t m = s.concerned(h); m; m &= m - 1) { const uint32_t c = lowBit(m); s.renderContext(c, done[c], at); done[c] = std::max(done[c], at); }
            s.eventTime = at;
            if (h->type == CLAP_EVENT_PARAM_VALUE || h->type == CLAP_EVENT_PARAM_MOD) s.applyParam(h);
            else if (h->type == CLAP_EVENT_NOTE_ON || h->type == CLAP_EVENT_NOTE_OFF || h->type == CLAP_EVENT_NOTE_CHOKE) {
                const auto* note = reinterpret_cast<const clap_event_note_t*>(h);
                if (h->type == CLAP_EVENT_NOTE_ON) s.noteOn(*note); else s.noteOff(*note, h->type == CLAP_EVENT_NOTE_CHOKE);
            } else if (h->type == CLAP_EVENT_MIDI) s.applyMidi(*reinterpret_cast<const clap_event_midi_t*>(h));
            else if (h->type == CLAP_EVENT_NOTE_EXPRESSION) s.applyExpression(*reinterpret_cast<const clap_event_note_expression_t*>(h));
        }
        if (s.live) for (uint32_t c = 0; c < kContexts; ++c) s.renderContext(c, done[c], frames);
        // Asleep once the block rendered nothing (its output is zeros) and nothing is left that moves: the host wakes the plugin
        // at the next event and after an accepted select or choke_retiring; restored asks for the work a state load leaves.
        return s.placed || !s.idle() ? CLAP_PROCESS_CONTINUE : CLAP_PROCESS_SLEEP;
    }
    // A plugin is idle when no voice is active (released and fading ones are), no NOTE_END is owed and no selection is queued.
    bool idle() const { return !live && !owedCount && selectionHead.load(std::memory_order_acquire) == selectionTail.load(std::memory_order_acquire); }
    void wake() const { if (host && host->request_process) host->request_process(host); }
    static uint32_t voiceNotes(const clap_plugin_t* p, oscairn_voice_budget_note_t* notes, uint32_t capacity) {
        auto& s = self(p); oscairn::voices::Report<kVoices> report;
        for (uint64_t m = s.live; m; m &= m - 1) {
            const auto& v = s.voices[lowBit(m)];
            if (v.active) report.add(v.noteId, 0, v.channel, v.key, s.loudness(v));  // one voice: the note
        }
        return report.write(notes, capacity);
    }

    // ---- parameters ---------------------------------------------------------------------
    template <class F> void forTargets(int16_t channel, F&& f) {
        uint32_t seen = 0;
        for (int ch = 0; ch < 16; ++ch) {
            if (channel >= 0 && channel < 16 && channel != ch) continue;
            const auto slot = selected[ch];
            if (!(seen >> slot & 1)) { seen |= 1u << slot; f(slot); }
        }
    }
    void applyParam(const clap_event_header_t* h) {
        if (h->type == CLAP_EVENT_PARAM_MOD) {  // a destination's modulation, raw steps; not saved, not shown as its value
            const auto* e = reinterpret_cast<const clap_event_param_mod_t*>(h);
            if (destOf(e->param_id) < 0 || !std::isfinite(e->amount) || e->note_id >= 0 || e->key >= 0) return;  // global only
            forTargets(e->channel, [&](uint32_t slot) { core->modParam(slot, Param(e->param_id), e->amount); });
            return;
        }
        if (h->type != CLAP_EVENT_PARAM_VALUE) return;
        const auto* e = reinterpret_cast<const clap_event_param_value_t*>(h);
        if (e->param_id >= kParamCount || !std::isfinite(e->value)) return;
        const auto id = Param(e->param_id);
        if (id == kModel) return;  // legacy read-only parameter; model selection uses oscairn.item-choice/draft-1
        const float x = clampParam(id, e->value);
        forTargets(e->channel, [&](uint32_t slot) {
            contexts[slot].patch.p[id].set(x);
            core->setParam(slot, id, x);
            if (slot == selected[0]) values[id].store(x, std::memory_order_relaxed);
        });
    }
    // After a selection for every channel: the parameters show the selected sound's values.
    void selectedGlobally(Context& next, const clap_output_events_t* out) {
        shownSlot = uint32_t(&next - contexts.data());
        for (uint32_t i = 0; i < kParamCount; ++i) {
            const float v = next.patch.p[i].get();
            if (v == values[i].load(std::memory_order_relaxed)) continue;
            values[i].store(v, std::memory_order_relaxed);
            if (!out) continue;
            clap_event_param_value_t ev{};
            ev.header = {sizeof(ev), 0, CLAP_CORE_EVENT_SPACE_ID, CLAP_EVENT_PARAM_VALUE, 0};
            ev.param_id = i; ev.note_id = -1; ev.port_index = -1; ev.channel = -1; ev.key = -1; ev.value = v;
            out->try_push(out, &ev.header);
        }
    }

    // oscairn.sound-snapshots draft 4: a sound saved on its own plays on the main port; its values, every writable one
    void alone(Patch& p) { p.p[kBus].set(0); }
    uint32_t patchValues(const Patch& p, oscairn_sound_parameter_t* out, uint32_t capacity) {
        for (uint32_t i = 0; i < kParamCount && i < capacity; ++i) out[i] = {i, p.p[i].get()};
        return kParamCount;
    }

    // ---- patches and state --------------------------------------------------------------
    // The raw patch's knob values and destinations follow the shell's parameters (main thread: the patch is not shared yet).
    static void syncKnobs(Patch& p) {
        for (int k = 0; k < 8; ++k) p.raw.set(vcore::Param(vcore::PartAssignableKnob1Value + k), int(std::lround(p.p[kKnob1 + k].get() * 1023)));
        for (int d = 0; d < vcore::kDests; ++d) if (hasRaw(d)) p.raw.set(kDestRaw[d], int(std::lround(p.p[paramOf(d)].get())));
    }
    // The destination parameters from the raw patch (they are its values).
    static void destsFromRaw(Patch& p) { for (int d = 0; d < vcore::kDests; ++d) p.p[paramOf(d)].set(hasRaw(d) ? float(p.raw[kDestRaw[d]]) : 0.f); }
    // The shell's values, then the sound's raw parameters as one quoted vcore-patch text, then its output bus and, if not Oscairn, its model id
    // (and optional sha256; no model token: built-in Oscairn, as every sound saved before models).
    bool writePatch(std::ostream& out, const Patch& p) {
        for (uint32_t i = 0; i < kStateCount; ++i) out << ' ' << p.p[i].get();
        Patch q = p; syncKnobs(q);  // the knobs as they are now (set live, the raw text still holds where they started)
        std::string text(vcore::writePatch(q.raw, nullptr, 0) + 1, '\0');
        text.resize(vcore::writePatch(q.raw, &text[0], text.size()));
        out << ' ' << std::quoted(text) << ' ' << p.p[kBus].get();
        if (!p.modelId.empty()) {
            out << ' ' << p.modelId;
            if (!p.modelSha256.empty()) out << ' ' << p.modelSha256;
        }
        return bool(out);
    }
    bool readPatch(std::istream& in, Patch& p, bool bus = true) {  // bus: a state 4 holds none
        double x[kStateCount], b = 0;
        for (uint32_t i = 0; i < kStateCount; ++i) if (!(in >> x[i]) || !validValue(Param(i), x[i])) return false;
        std::string text;
        vcore::Patch raw;
        if (!(in >> std::quoted(text)) || !vcore::readPatch(text.c_str(), raw, nullptr, 0)) return false;
        if (bus && (!(in >> b) || !validValue(kBus, b))) return false;
        std::string modelTok, modelSha;
        if (bus) {
            while (in.peek() == ' ') in.get();
            if (in.peek() != '\n' && in.peek() != '\r' && in.peek() != std::char_traits<char>::eof()) {
                if (!(in >> modelTok)) return false;
                while (in.peek() == ' ') in.get();
                if (in.peek() != '\n' && in.peek() != '\r' && in.peek() != std::char_traits<char>::eof()) {
                    if (!(in >> modelSha)) return false;
                }
            }
        }
        for (uint32_t i = 0; i < kStateCount; ++i) p.p[i].set(clampParam(Param(i), x[i]));
        p.p[kBus].set(clampParam(kBus, b));
        if (modelTok.empty()) setPatchModel(p, 0);
        else resolveStateModel(modelTok, modelSha, p);
        p.raw = raw;
        destsFromRaw(p);
        syncKnobs(p);
        return true;
    }
    void loadAll() { for (uint32_t i = 0; i < kContexts; ++i) if (contexts[i].prepared) { va::publish(contexts[i].patch); core->loadPatch(i, contexts[i].patch); } }
    void restored() {
        wake();  // the NOTE_ENDs a load owes go out at the next block
        loadAll();
        shownSlot = selected[0];
        for (uint32_t i = 0; i < kParamCount; ++i) values[i].store(contexts[selected[0]].patch.p[i].get(), std::memory_order_relaxed);
    }
    // Main thread, concurrently with process(): the sound is the engine's, not yet selected.
    bool buildPreset(Context& c, std::string&) { va::publish(c.patch); core->loadPatch(uint32_t(&c - contexts.data()), c.patch); return true; }

    static bool saveState(const clap_plugin_t* p, const clap_ostream_t* stream) {
        auto& s = self(p);
        std::ostringstream out; out.imbue(std::locale::classic()); out << std::setprecision(9) << kStateHeader << '\n';
        s.writePatch(out, s.contexts[0].patch); out << '\n';
        const auto data = out.str();
        for (size_t at = 0; at < data.size();) {
            const auto n = stream->write(stream, data.data() + at, data.size() - at);
            if (n <= 0 || size_t(n) > data.size() - at) return false;
            at += size_t(n);
        }
        return true;
    }
    static bool loadState(const clap_plugin_t* p, const clap_istream_t* stream) {
        auto& s = self(p);
        std::string data; char buf[256];
        for (;;) {
            const auto n = stream->read(stream, buf, sizeof buf);
            if (n < 0 || n > int64_t(sizeof buf) || data.size() + size_t(n) > kMaxStateBytes) return false;
            if (!n) break;
            data.append(buf, size_t(n));
        }
        std::istringstream in(data); in.imbue(std::locale::classic());
        std::string line;
        if (!std::getline(in, line) || (line != kStateHeader && line != kStateHeader4)) return false;
        Patch patch;
        if (!s.readPatch(in, patch, line == kStateHeader)) return false;
        in >> std::ws;
        if (!in.eof()) return false;
        for (uint32_t i = 0; i < kParamCount; ++i) {
            s.contexts[0].patch.p[i].set(patch.p[i].get());
            if (s.contexts[0].selected.load() & 1) s.values[i].store(patch.p[i].get(), std::memory_order_relaxed);
        }
        s.contexts[0].patch.raw = patch.raw;  // main thread's; the audio thread reads the traits
        s.contexts[0].patch.modelId = patch.modelId;
        s.contexts[0].patch.modelSha256 = patch.modelSha256;
        s.contexts[0].patch.modelParams = patch.modelParams;
        va::publish(patch);
        s.contexts[0].patch.traits = patch.traits;
        s.core->loadPatch(0, patch);
        select(p, 0, -1);  // the state's sound plays on every channel (from the next block)
        s.wake();          // the host knows nothing of this select
        return true;
    }

    // ---- sound contexts: prepare ---------------------------------------------------------
    // Patch text: whitespace-separated name=value pairs: the shell's (level, pan, polyphony, knob1..knob8) and the
    // sound's raw parameters by their core ids (core/params.inc; an optional leading "vcore-patch/1");
    // absent: defaults.
    bool parsePatchText(const char* text, Patch& patch, std::string& error) const {
        std::istringstream in(text); in.imbue(std::locale::classic());
        std::string tok, raw = "vcore-patch/1";
        bool given[kParamCount] = {};
        while (in >> tok) {
            const auto eq = tok.find('=');
            const auto key = tok.substr(0, eq);
            uint32_t id = kParamCount;
            for (uint32_t i = 0; i < kParamCount; ++i) if ((i < kStateCount || i == kBus || i == kModel) && key == kParams[i].key) id = i;
            if (tok == "vcore-patch/1") continue;
            if (id == kParamCount && eq != std::string::npos && vcore::findParam(key.c_str(), key.size()) >= 0) { raw += ' ' + tok; continue; }
            if (id == kParamCount || eq == std::string::npos) { error = "line 1: unknown or malformed '" + tok + "'"; return false; }
            if (id == kModel) {
                const std::string val = tok.substr(eq + 1);
                const int byId = findModelById(val);
                if (byId >= 0) {
                    setPatchModel(patch, uint32_t(byId));
                    given[kModel] = true;
                    continue;
                }
                char* end = nullptr; const double x = std::strtod(val.c_str(), &end);
                if (*end || end == val.c_str() || !validValue(kModel, x)) { error = "line 1: unknown model in '" + tok + "'"; return false; }
                setPatchModel(patch, uint32_t(std::lround(clampParam(kModel, x))));
                given[kModel] = true;
                continue;
            }
            char* end = nullptr; const double x = std::strtod(tok.c_str() + eq + 1, &end);
            if (*end || end == tok.c_str() + eq + 1 || !validValue(Param(id), x)) { error = "line 1: bad value in '" + tok + "'"; return false; }
            patch.p[id].set(clampParam(Param(id), x));
            given[id] = true;
        }
        char why[160] = {};
        if (!vcore::readPatch(raw.c_str(), patch.raw, why, sizeof why)) { error = std::string("line 1: ") + why; return false; }
        for (int k = 0; k < 8; ++k)  // a knob not named starts at the patch's own value
            if (!given[kKnob1 + k]) patch.p[kKnob1 + k].set(float(patch.raw[vcore::Param(vcore::PartAssignableKnob1Value + k)]) / 1023.f);
        destsFromRaw(patch);
        syncKnobs(patch);
        return true;
    }
    static uint32_t prepare(const clap_plugin_t* p, const char* name, const oscairn_sound_parameter_t* values, uint32_t count,
                            const char* text, const oscairn_asset_ref_t*, char* message, uint32_t capacity) {
        auto fail = [&](const std::string& why) { if (message && capacity) std::snprintf(message, capacity, "%s", why.c_str()); return CLAP_INVALID_ID; };
        if (!name || std::strlen(name) > 63) return fail("invalid sound name");
        auto& s = self(p);
        Patch patch; std::string error;
        if (text && !s.parsePatchText(text, patch, error)) return fail(error);
        for (uint32_t i = 0; i < count; ++i) {
            if (!values || values[i].id >= kParamCount || !s.validValue(Param(values[i].id), values[i].value)) return fail("invalid parameter");
            patch.p[values[i].id].set(s.clampParam(Param(values[i].id), values[i].value));
        }
        syncKnobs(patch);
        auto* c = s.freeSlot();
        if (!c) return fail("no free sound context");
        va::publish(patch);
        c->patch = patch;
        s.core->loadPatch(uint32_t(c - s.contexts.data()), patch);
        return s.publish(*c, name);
    }

    // ---- CLAP plugin ----------------------------------------------------------------------
    static bool init(const clap_plugin_t* p) {
        auto& s = self(p);
        if (s.host && s.host->get_extension) {
            s.hostLog = static_cast<const clap_host_log_t*>(s.host->get_extension(s.host, CLAP_EXT_LOG));
            s.hostState = static_cast<const clap_host_state_t*>(s.host->get_extension(s.host, CLAP_EXT_STATE));
        }
        std::vector<std::string> refused;
        s.models = discoverModels(s.host, refused);
        for (const auto& reason : refused) s.log(CLAP_LOG_WARNING, "model refused: " + reason);
        return true;
    }
    static void destroy(const clap_plugin_t* p) { delete &self(p); }
    static bool activate(const clap_plugin_t* p, double rate, uint32_t, uint32_t maxFrames) {
        auto& s = self(p);
        s.sampleRate = rate; s.maxBlock = maxFrames;
        s.setSampleRate(rate);
        s.core->prepare(rate, maxFrames);
        s.loadAll();
        return true;
    }
    static void deactivate(const clap_plugin_t*) {}
    static bool startProcessing(const clap_plugin_t*) { return true; }
    static void stopProcessing(const clap_plugin_t*) {}
    static void reset(const clap_plugin_t* p) { self(p).silence(); }
    static void onMainThread(const clap_plugin_t*) {}

    static uint32_t paramCount(const clap_plugin_t*) { return kParamCount; }
    static bool paramInfo(const clap_plugin_t* p, uint32_t i, clap_param_info_t* info) {
        if (i >= kParamCount) return false;
        *info = {};
        info->id = i;
        if (i == kModel) {
            info->flags = CLAP_PARAM_IS_HIDDEN | CLAP_PARAM_IS_STEPPED | CLAP_PARAM_IS_READONLY;
        } else {
            info->flags = CLAP_PARAM_IS_AUTOMATABLE | (kParams[i].stepped ? CLAP_PARAM_IS_STEPPED : 0) | (destOf(i) >= 0 ? CLAP_PARAM_IS_MODULATABLE : 0);
        }
        std::snprintf(info->name, sizeof info->name, "%s", kParams[i].name);
        info->min_value = kParams[i].min; info->max_value = self(p).paramMax(Param(i)); info->default_value = kParams[i].def;
        return true;
    }
    static bool paramValue(const clap_plugin_t* p, clap_id id, double* v) {
        if (id >= kParamCount) return false;
        *v = self(p).values[id].load(std::memory_order_relaxed);
        return true;
    }
    // The stepped parameters whose values are named choices: the text is the name (a host list shows names, not 0..4).
    static std::vector<const char*> choiceNames(clap_id id) {
        static const char* const waves[] = {"Saw", "Saw 2", "Square", "Triangle", "Sine"}, *const onOff[] = {"Off", "On"}, *const monoPoly[] = {"Mono", "Poly"},
                                 *const buses[] = {"Main", "Bus 1", "Bus 2", "Bus 3", "Bus 4", "Bus 5", "Bus 6", "Bus 7", "Bus 8"};
        if (id >= kWave1 && id <= kWave3) return {std::begin(waves), std::end(waves)};
        if (id == kSwitch1 || id == kSwitch2 || id == kFootSwitch) return {std::begin(onOff), std::end(onOff)};
        if (id == kMono) return {std::begin(monoPoly), std::end(monoPoly)};
        if (id == kBus) return {std::begin(buses), std::end(buses)};
        return {};
    }
    static bool paramText(const clap_plugin_t* p, clap_id id, double v, char* out, uint32_t n) {
        if (id >= kParamCount) return false;
        const long k = std::lround(v);
        if (id == kModel) {
            const auto& s = self(p);
            if (k >= 0 && size_t(k) < s.models.size()) std::snprintf(out, n, "%s", s.models[size_t(k)].name.c_str());
            else std::snprintf(out, n, "%.0f", v);
            return true;
        }
        const auto names = choiceNames(id);
        if (k >= 0 && k < long(names.size())) std::snprintf(out, n, "%s", names[k]);
        else std::snprintf(out, n, kParams[id].stepped || destOf(id) >= 0 ? "%.0f" : "%.3f", v);
        return true;
    }
    static bool paramFromText(const clap_plugin_t* p, clap_id id, const char* text, double* v) {
        if (id >= kParamCount) return false;
        if (id == kModel) {
            const auto& s = self(p);
            for (size_t k = 0; k < s.models.size(); ++k) {
                if (equalsIgnoreCase(text, s.models[k].name.c_str()) || equalsIgnoreCase(text, s.models[k].id.c_str())) {
                    *v = double(k);
                    return true;
                }
            }
            const std::string cid = canonicalModelId(text);
            for (size_t k = 0; k < s.models.size(); ++k) {
                if (equalsIgnoreCase(cid.c_str(), s.models[k].id.c_str())) { *v = double(k); return true; }
            }
            char* end = nullptr; *v = std::strtod(text, &end);
            return end != text && !*end && std::isfinite(*v);
        }
        const auto names = choiceNames(id);
        for (size_t k = 0; k < names.size(); ++k) {
            if (equalsIgnoreCase(text, names[k])) { *v = double(k); return true; }
        }
        char* end = nullptr; *v = std::strtod(text, &end);
        return end != text;
    }
    static void paramFlush(const clap_plugin_t* p, const clap_input_events_t* in, const clap_output_events_t*) {
        auto& s = self(p);
        for (uint32_t i = 0, n = in->size(in); i < n; ++i) s.applyParam(in->get(in, i));
    }

    // oscairn.ui: every parameter has a hint. Roles for the role banks; the filter and amplitude envelopes' times as two
    // envelope views (attack, decay, release: their sustain levels are not parameters); the knobs, ribbon and switches, and
    // filter 2's cutoff, EG depth and resonance as one group each.
    static bool paramHint(const clap_plugin_t*, clap_id id, oscairn_param_hint_t* h) {
        if (id >= kParamCount || !h) return false;
        *h = {};
        h->range_high = CLAP_INVALID_ID;
        switch (id) {
        case kLevel: h->role = OSCAIRN_ROLE_LEVEL; h->priority = 1; break;
        case kPan: h->role = OSCAIRN_ROLE_PAN; break;
        case kSwitch1: case kSwitch2: case kFootSwitch: h->widget = OSCAIRN_WIDGET_SWITCH; h->group = 2; break;
        case kRibbon: case kFoot2: h->group = 2; break;
        case kDest0 + vcore::DOscLevel1: h->role = OSCAIRN_ROLE_LEVEL_1; break;
        case kDest0 + vcore::DOscLevel2: h->role = OSCAIRN_ROLE_LEVEL_1 + 1; break;
        case kDest0 + vcore::DCutoff: h->role = OSCAIRN_ROLE_CUTOFF; h->priority = 2; break;
        case kDest0 + vcore::DReso: h->role = OSCAIRN_ROLE_RESONANCE; h->priority = 3; break;
        case kDest0 + vcore::DFegDepth: h->role = OSCAIRN_ROLE_FILTER_ENVELOPE; h->priority = 4; break;
        case kDest0 + vcore::DFegAttack: h->role = OSCAIRN_ROLE_FILTER_ATTACK; h->view = 2; h->field = OSCAIRN_FIELD_ATTACK; h->group = 3; break;
        case kDest0 + vcore::DFegDecay: h->role = OSCAIRN_ROLE_FILTER_DECAY; h->view = 2; h->field = OSCAIRN_FIELD_DECAY; h->group = 3; break;
        case kDest0 + vcore::DFegRelease: h->role = OSCAIRN_ROLE_FILTER_RELEASE; h->view = 2; h->field = OSCAIRN_FIELD_RELEASE; h->group = 3; break;
        case kDest0 + vcore::DAmpAttack: h->role = OSCAIRN_ROLE_ATTACK; h->view = 1; h->field = OSCAIRN_FIELD_ATTACK; h->group = 4; break;
        case kDest0 + vcore::DAmpDecay: h->role = OSCAIRN_ROLE_DECAY; h->view = 1; h->field = OSCAIRN_FIELD_DECAY; h->group = 4; break;
        case kDest0 + vcore::DAmpRelease: h->role = OSCAIRN_ROLE_RELEASE; h->view = 1; h->field = OSCAIRN_FIELD_RELEASE; h->group = 4; break;
        case kDest0 + vcore::DCutoff2: case kDest0 + vcore::DFegDepth2: case kDest0 + vcore::DReso2: h->group = 5; break;  // filter 2 (no role of its own)
        case kBus: h->role = OSCAIRN_ROLE_OUTPUT_BUS; break;
        default: if (id >= kKnob1 && id <= kKnob8) h->group = 1; break;
        }
        return true;
    }

    static bool memoryEstimate(const clap_plugin_t* p, double rate, uint32_t frames, oscairn_memory_t* out) {
        const auto m = self(p).core->memory(rate, frames);
        *out = {m.shared + sizeof(Plugin), m.perContext, 0};
        return true;
    }
    static bool memoryCurrent(const clap_plugin_t* p, oscairn_memory_t* out) { return memoryEstimate(p, self(p).sampleRate, self(p).maxBlock, out); }

    // ---- oscairn.item-choice/draft-1 -----------------------------------------------------
    static bool itemChoiceSet(const clap_plugin_t* p, const char* picker, const char* type,
                              const oscairn_item_t* item, char* message, uint32_t message_capacity) {
        auto refuse = [&](const std::string& reason) {
            writeCStr(message, message_capacity, reason);
            return false;
        };
        if (!p) return refuse("null plugin");
        if (!picker || std::strcmp(picker, kModelPickerId) != 0)
            return refuse(picker ? std::string("unknown picker '") + picker + "'" : "missing picker id");
        if (!type || std::strcmp(type, kModelFormat) != 0)
            return refuse(type ? std::string("unsupported item type '") + type + "'" : "missing item type");

        auto& s = self(p);
        const uint32_t slot = s.shownSlot < kContexts ? s.shownSlot : 0;
        auto& patch = s.contexts[slot].patch;
        const vcore::ModelParams oldParams = patch.modelParams;

        if (!item) {
            s.setPatchModel(patch, 0);
            s.values[kModel].store(0.f, std::memory_order_relaxed);
            if (vcore::sameCompileLaws(oldParams, patch.modelParams)) s.core->setModelParams(slot, patch.modelParams);
            else s.core->loadPatch(slot, patch);
            s.markDirty();
            return true;
        }

        if (item->type[0] != '\0') {
            std::string itemType;
            if (!readFixedCStr(item->type, itemType) || itemType != kModelFormat)
                return refuse("item type does not match org.oscairn.va.model");
        }
        if (item->version > uint32_t(kModelVersion)) {
            return refuse("unsupported model version " + std::to_string(item->version) +
                          ": this VA reads version " + std::to_string(kModelVersion));
        }
        std::string itemId, itemSha, itemPath;
        if (!readFixedCStr(item->id, itemId) || itemId.empty() || isBuiltInModelToken(itemId))
            return refuse("invalid model item id");
        if (!readFixedCStr(item->sha256, itemSha) || (!itemSha.empty() && !isSha256Hex(itemSha)))
            return refuse("invalid model item sha256");
        if (!readFixedCStr(item->path, itemPath) || itemPath.empty())
            return refuse("empty model item path");

        Model m;
        std::string err;
        if (!readModelFile(itemPath, m, err)) {
            s.log(CLAP_LOG_ERROR, "model refused: " + err);
            return refuse(err);
        }
        if (m.id != itemId) {
            const std::string why = itemPath + ": its id is " + m.id + ", expected " + itemId;
            s.log(CLAP_LOG_ERROR, "model refused: " + why);
            return refuse(why);
        }
        m.sha256 = itemSha;

        int idx = s.findModelById(m.id, m.sha256);
        if (idx > 0) {
            s.models[size_t(idx)] = m;
        } else if (s.models.size() < kMaxModels) {
            idx = int(s.models.size());
            s.models.push_back(m);
        } else {
            idx = 0;
        }
        patch.modelId = m.id;
        patch.modelSha256 = m.sha256;
        patch.modelParams = m.params;
        patch.p[kModel].set(float(idx));
        s.values[kModel].store(float(idx), std::memory_order_relaxed);
        if (vcore::sameCompileLaws(oldParams, patch.modelParams)) s.core->setModelParams(slot, patch.modelParams);
        else s.core->loadPatch(slot, patch);
        s.markDirty();
        return true;
    }

    static bool itemChoiceGet(const clap_plugin_t* p, const char* picker, char* id, char* sha256) {
        if (!p || !picker || !id || !sha256 || std::strcmp(picker, kModelPickerId) != 0) return false;
        const auto& s = self(p);
        const uint32_t slot = s.shownSlot < kContexts ? s.shownSlot : 0;
        const auto& patch = s.contexts[slot].patch;
        if (patch.modelId.empty()) return false;
        writeCStr(id, 65, patch.modelId);
        writeCStr(sha256, 65, patch.modelSha256);
        return true;
    }

    static const void* getExtension(const clap_plugin_t*, const char* id);
};

// Nine stereo outputs with stable ids: 0 main, n sound bus n (a sound with its output bus at n plays there).
const clap_plugin_audio_ports_t kAudioPorts = {
    [](const clap_plugin_t*, bool isInput) -> uint32_t { return isInput ? 0 : kPorts; },
    [](const clap_plugin_t*, uint32_t i, bool isInput, clap_audio_port_info_t* info) {
        if (isInput || i >= kPorts) return false;
        *info = {};
        info->id = i;
        if (i) std::snprintf(info->name, sizeof info->name, "Bus %u", i); else std::snprintf(info->name, sizeof info->name, "Main");
        info->flags = i ? 0 : CLAP_AUDIO_PORT_IS_MAIN; info->channel_count = 2; info->port_type = CLAP_PORT_STEREO; info->in_place_pair = CLAP_INVALID_ID;
        return true;
    }};
// A port takes its sound only once the host has activated it (clap.audio-ports-activation); until then, or when it is
// deactivated, it plays on the main port, and the port costs nothing.
const clap_plugin_audio_ports_activation_t kPortsActivation = {
    [](const clap_plugin_t*) { return true; },
    [](const clap_plugin_t* p, bool isInput, uint32_t i, bool on, uint32_t) {
        if (isInput || i >= kPorts) return false;
        if (i) Plugin::self(p).portActive[i].store(on, std::memory_order_relaxed);
        return true;
    }};
const clap_plugin_note_ports_t kNotePorts = {
    [](const clap_plugin_t*, bool isInput) -> uint32_t { return isInput ? 1 : 0; },
    [](const clap_plugin_t*, uint32_t i, bool isInput, clap_note_port_info_t* info) {
        if (!isInput || i) return false;
        *info = {};
        info->id = 0; info->supported_dialects = CLAP_NOTE_DIALECT_CLAP | CLAP_NOTE_DIALECT_MIDI; info->preferred_dialect = CLAP_NOTE_DIALECT_CLAP;
        std::snprintf(info->name, sizeof info->name, "Notes");
        return true;
    }};
const clap_plugin_params_t kParamsExt = {Plugin::paramCount, Plugin::paramInfo, Plugin::paramValue, Plugin::paramText, Plugin::paramFromText, Plugin::paramFlush};
const clap_plugin_state_t kState = {Plugin::saveState, Plugin::loadState};
const clap_plugin_state_t kSnapshot = {Plugin::saveSnapshot, Plugin::loadSnapshot};
const oscairn_plugin_sound_contexts_t kSoundContexts = {Plugin::capacity, Plugin::get, Plugin::prepare, Plugin::select, Plugin::discard, &kSnapshot, nullptr};
const oscairn_plugin_sound_snapshots_t kSoundSnapshots = {Plugin::prepareSnapshot, Plugin::setRingOut, Plugin::chokeRetiring, Plugin::saveSound, Plugin::soundValues};
const oscairn_plugin_voice_budget_t kVoiceBudget = {Plugin::honorsVolume, Plugin::setLimits, Plugin::activeVoices, Plugin::voiceNotes, Plugin::importance};
const oscairn_plugin_memory_t kMemory = {Plugin::memoryEstimate, Plugin::memoryCurrent};
const oscairn_plugin_ui_t kUi = {Plugin::paramHint, nullptr, nullptr};
const oscairn_plugin_item_choice_t kItemChoice = {Plugin::itemChoiceSet, Plugin::itemChoiceGet};

const void* Plugin::getExtension(const clap_plugin_t*, const char* id) {
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS)) return &kAudioPorts;
    if (!std::strcmp(id, CLAP_EXT_AUDIO_PORTS_ACTIVATION) || !std::strcmp(id, CLAP_EXT_AUDIO_PORTS_ACTIVATION_COMPAT)) return &kPortsActivation;
    if (!std::strcmp(id, CLAP_EXT_NOTE_PORTS)) return &kNotePorts;
    if (!std::strcmp(id, CLAP_EXT_PARAMS)) return &kParamsExt;
    if (!std::strcmp(id, CLAP_EXT_STATE)) return &kState;
    if (!std::strcmp(id, OSCAIRN_EXT_SOUND_CONTEXTS)) return &kSoundContexts;
    if (!std::strcmp(id, OSCAIRN_EXT_SOUND_SNAPSHOTS)) return &kSoundSnapshots;
    if (!std::strcmp(id, OSCAIRN_EXT_VOICE_BUDGET_DRAFT_2) || !std::strcmp(id, OSCAIRN_EXT_VOICE_BUDGET)) return &kVoiceBudget;
    if (!std::strcmp(id, OSCAIRN_EXT_MEMORY)) return &kMemory;
    if (!std::strcmp(id, OSCAIRN_EXT_UI) || !std::strcmp(id, OSCAIRN_EXT_UI_DRAFT_5) || !std::strcmp(id, OSCAIRN_EXT_UI_DRAFT_4)) return &kUi;
    if (!std::strcmp(id, OSCAIRN_EXT_ITEM_CHOICE)) return &kItemChoice;
    return nullptr;
}

const clap_plugin_factory_t kFactory = {
    [](const clap_plugin_factory_t*) -> uint32_t { return 1; },
    [](const clap_plugin_factory_t*, uint32_t i) -> const clap_plugin_descriptor_t* { return i ? nullptr : &kDescriptor; },
    [](const clap_plugin_factory_t*, const clap_host_t* h, const char* id) -> const clap_plugin_t* {
        if (!id || std::strcmp(id, kDescriptor.id)) return nullptr;
        return &(new Plugin(h))->plugin;
    }};

bool entryInit(const char* path) {
    if (path && *path) {
        std::lock_guard<std::mutex> g(pluginPathMutex());
        pluginPathStorage() = path;
    }
    return true;
}

}  // namespace
}  // namespace va

extern "C" CLAP_EXPORT const clap_plugin_entry_t clap_entry = {
    CLAP_VERSION, va::entryInit, []() {},
    [](const char* id) -> const void* { return !std::strcmp(id, CLAP_PLUGIN_FACTORY_ID) ? &va::kFactory : nullptr; }};
