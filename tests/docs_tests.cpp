// SPDX-License-Identifier: AGPL-3.0-or-later
// docs/parameters.md and docs/models.md agree with the code (owner rule 2026-12-05).
//
// Checked against the source tree in VA_SOURCE_DIR:
//   - every CLAP parameter's id, name, patch-text key, min, max, default, stepped flag and module
//     (docs/parameters.md against kParams, src/engine.h);
//   - the unit column of a destination that has a raw patch parameter names it (vcore::kParamDefs), the
//     model-default column says No (no model sets a default), and the what-it-does column is a whole
//     sentence (full stop at the end, brackets and code spans closed);
//   - the counts docs/models.md gives of the raw parameters the CLAP parameters expose;
//   - every named law table of core/laws.inc and core/filters.inc has a row in docs/models.md;
//   - the raw parameter count of core/params.inc is the count docs/models.md states;
//   - Layouts/va.json is a version 1 oscairn.layout and every parameter id it names is a parameter.
// Not checked: the rest of the "Unit / value labels" and "What it does" columns, the law tables'
// measured ranges, and the raw parameters' ranges and defaults (free text in the docs;
// core/params.inc is the source of every raw range and default).
//
// The default column of docs/parameters.md is a plain number or a fraction (a/b); both are read as
// a double and compared exactly with kParams[i].def.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "engine.h"
#include "model.h"

using va::kParamCount;
using va::kParams;

#ifndef VA_SOURCE_DIR
#define VA_SOURCE_DIR "."
#endif

namespace {

int failures = 0;

void check(bool ok, const std::string& what) {
    if (!ok) { ++failures; std::printf("  FAIL %s\n", what.c_str()); }
}

std::string readFile(const std::string& path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { ++failures; std::printf("  FAIL cannot read %s\n", path.c_str()); return {}; }
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

std::string trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return {};
    size_t b = s.find_last_not_of(" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::vector<std::string> split(const std::string& s, char d) {
    std::vector<std::string> out;
    size_t p = 0;
    for (;;) {
        size_t q = s.find(d, p);
        out.push_back(s.substr(p, q == std::string::npos ? q : q - p));
        if (q == std::string::npos) return out;
        p = q + 1;
    }
}

// The cells of every table row of `path` with exactly `count` cells; backticks are removed from
// every cell (the docs write code spans as `name`).
std::vector<std::vector<std::string>> rows(const std::string& path, size_t count) {
    std::vector<std::vector<std::string>> out;
    std::istringstream in(readFile(path));
    std::string line;
    while (std::getline(in, line)) {
        std::string t = trim(line);
        if (t.size() < 2 || t.front() != '|' || t.back() != '|') continue;
        auto cells = split(t.substr(1, t.size() - 2), '|');
        for (auto& c : cells) {
            c.erase(std::remove(c.begin(), c.end(), '`'), c.end());
            c = trim(c);
        }
        if (cells.size() == count) out.push_back(cells);
    }
    return out;
}

bool isNumber(const std::string& s) {
    if (s.empty()) return false;
    size_t slash = s.find('/');
    if (slash != std::string::npos) return isNumber(s.substr(0, slash)) && isNumber(s.substr(slash + 1));
    char* end = nullptr;
    std::strtod(s.c_str(), &end);
    return end && *end == 0;
}

double number(const std::string& s) {
    size_t slash = s.find('/');
    if (slash != std::string::npos) return std::strtod(s.substr(0, slash).c_str(), nullptr) / std::strtod(s.substr(slash + 1).c_str(), nullptr);
    return std::strtod(s.c_str(), nullptr);
}

std::string text(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%.17g", v);
    return buf;
}

// The declared names of a `constexpr` statement: every identifier after the type, split on commas.
std::vector<std::string> declared(const std::string& decl) {
    std::vector<std::string> out;
    size_t k = std::string::npos;
    for (size_t i = 0; i + 1 < decl.size(); ++i)
        if (decl[i] == 'k' && decl[i + 1] >= 'A' && decl[i + 1] <= 'Z') { k = i; break; }
    if (k == std::string::npos) return out;
    for (auto& part : split(decl.substr(k), ',')) {
        size_t e = 0;
        while (e < part.size() && (std::isalnum(static_cast<unsigned char>(part[e])) || part[e] == '_')) ++e;
        if (e) out.push_back(part.substr(0, e));
    }
    return out;
}

// The law table names of core/laws.inc (`constexpr Law kName`) and core/filters.inc (`constexpr float
// kName[]` or `kNameX[]`; the X and Y grids share the base name, and an N count is not a table).
std::set<std::string> lawNames(const std::string& sourceDir) {
    std::set<std::string> laws, floats, kept;
    std::istringstream in(readFile(sourceDir + "/core/laws.inc"));
    std::string line;
    while (std::getline(in, line)) {
        size_t p = line.find("constexpr Law ");
        if (p == std::string::npos) continue;
        size_t e = line.find_first_of("{;", p);
        if (e != std::string::npos) laws.insert(trim(line.substr(p + 14, e - p - 14)));
    }
    in = std::istringstream(readFile(sourceDir + "/core/filters.inc"));
    while (std::getline(in, line)) {
        size_t p = line.find("constexpr float ");
        if (p == std::string::npos) continue;
        size_t e = line.find('[', p);
        if (e == std::string::npos) continue;
        floats.insert(trim(line.substr(p + 16, e - p - 16)));
    }
    for (const auto& name : floats) {
        std::string base = name;
        if (!base.empty() && (base.back() == 'X' || base.back() == 'Y')) base.pop_back();
        if (!base.empty() && name.back() == 'Y' && (laws.count(base) || kept.count(base))) continue;
        kept.insert(base);
    }
    laws.insert(kept.begin(), kept.end());
    return laws;
}

void parametersMatchTheCode() {
    const auto doc = rows(std::string(VA_SOURCE_DIR) + "/docs/parameters.md", 11);
    std::vector<std::vector<std::string>> params;
    for (const auto& r : doc)
        if (!r[0].empty() && std::all_of(r[0].begin(), r[0].end(), [](unsigned char c) { return std::isdigit(c); })) params.push_back(r);
    check(params.size() == size_t(kParamCount), "docs/parameters.md lists " + std::to_string(params.size()) + " parameters, the code has " + std::to_string(kParamCount));
    for (size_t i = 0; i < params.size() && i < size_t(kParamCount); ++i) {
        const auto& c = params[i];
        const auto& info = kParams[i];
        const std::string at = "parameter " + std::to_string(i) + " (" + info.name + "): ";
        check(c.size() == 11, at + "the row has " + std::to_string(c.size()) + " cells, expected 11");
        if (c.size() != 11) continue;
        check(c[0] == std::to_string(i), at + "id");
        check(c[1] == info.name, at + "name");
        check(c[2] == (info.key[0] ? info.key : "none"), at + "patch-text key");
        check(c[3] == text(info.min), at + "min");
        check(c[4] == text(info.max), at + "max");
        check(isNumber(c[5]) && number(c[5]) == info.def, at + "default (docs " + c[5] + ", code " + text(info.def) + ")");
        check(c[6] == (info.stepped ? "yes" : "no"), at + "stepped");
        check(c[8] == "none", at + "module");
        const int d = va::destOf(uint32_t(i));
        if (d >= 0 && va::hasRaw(d)) check(c[7].find(vcore::kParamDefs[va::kDestRaw[d]].id) != std::string::npos, at + "the unit column does not name " + vcore::kParamDefs[va::kDestRaw[d]].id);
        check(c[9] == "No", at + "model default is '" + c[9] + "', no model sets a default");
        const std::string& w = c[10];
        const bool whole = !w.empty() && w.back() == '.' && std::count(w.begin(), w.end(), '(') == std::count(w.begin(), w.end(), ')') && std::count(w.begin(), w.end(), '[') == std::count(w.begin(), w.end(), ']');
        check(whole, at + "what it does is not a whole sentence: " + w);
    }
}

void modelsMatchTheCode() {
    const std::string dir = VA_SOURCE_DIR;
    const auto doc = rows(dir + "/docs/models.md", 6);
    std::set<std::string> documented;
    std::string rawCount;
    for (const auto& r : doc) {
        if (r[0].rfind("k", 0) == 0) documented.insert(r[0]);
        if (r[0] == "core/params.inc") rawCount = r[1];
    }
    const auto code = lawNames(dir);
    for (const auto& name : code)
        check(documented.count(name), "docs/models.md has no row for the law table " + name);
    for (const auto& name : documented)
        check(code.count(name), "docs/models.md lists " + name + ", which no law table declares");
    std::set<std::string> raw;
    std::istringstream in(readFile(dir + "/core/params.inc"));
    std::string line;
    while (std::getline(in, line)) if (line.rfind("X(", 0) == 0) raw.insert(line);
    // "The shell exposes N of them as controller box destinations" and "show M of them (N controller box destinations".
    int destinations = 0, rawDestinations = 0;
    for (int d = 0; d < vcore::kDests; ++d) { ++destinations; rawDestinations += va::hasRaw(d); }
    std::string models = readFile(dir + "/docs/models.md");
    for (auto& ch : models) if (ch == '\n' || ch == '\r') ch = ' ';
    for (size_t q; (q = models.find("  ")) != std::string::npos;) models.erase(q, 1);
    auto after = [&](const std::string& marker) {
        size_t p = models.find(marker);
        return p == std::string::npos ? -1 : std::atoi(models.c_str() + p + marker.size());
    };
    check(after("The shell exposes ") == rawDestinations, "docs/models.md: the shell exposes " + std::to_string(rawDestinations) + " raw parameters as destinations (of " + std::to_string(destinations) + " destinations)");
    check(after("CLAP parameters show ") == rawDestinations + 8, "docs/models.md: the CLAP parameters show " + std::to_string(rawDestinations + 8) + " raw parameters (destinations and the 8 knobs)");
    check(!rawCount.empty(), "docs/models.md has no core/params.inc row");
    check(after("the other ") == int(raw.size()) - (rawDestinations + 8), "docs/models.md: the other " + std::to_string(int(raw.size()) - (rawDestinations + 8)) + " raw parameters are hidden");
    check(isNumber(rawCount) && number(rawCount) == double(raw.size()), "docs/models.md says core/params.inc has " + rawCount + " entries, the file has " + std::to_string(raw.size()));
}

// Layouts/va.json: the host's format and version, and every parameter a page names is one kParams has.
void layoutNamesRealParameters() {
    const std::string text = readFile(std::string(VA_SOURCE_DIR) + "/Layouts/va.json");
    std::istringstream in(text);
    std::string line;
    int named = 0, pages = 0, pickers = 0;
    while (std::getline(in, line)) {
        line = trim(line);
        if (line == "\"format\": \"oscairn.layout\",") ++named;
        if (line == "\"version\": 1,") ++named;
        if (line == "\"element\": \"item-picker\",") ++pickers;
        if (line.rfind("\"title\": \"", 0) == 0) ++pages;
        else if (line.rfind("\"id\": ", 0) == 0 && line.rfind("\"id\": \"", 0) != 0) {
            const long id = std::strtol(line.c_str() + 6, nullptr, 10);
            check(id >= 0 && id < long(kParamCount), "Layouts/va.json names parameter " + std::to_string(id) + ", which is not a parameter");
        }
    }
    check(named == 2, "Layouts/va.json: format oscairn.layout, version 1");
    check(pages == 8, "Layouts/va.json has " + std::to_string(pages) + " pages, expected 8");
    check(pickers == 1, "Layouts/va.json has " + std::to_string(pickers) + " item-picker, expected 1");
    check(text.find("\"type\": \"org.oscairn.va.model\"") != std::string::npos, "Layouts/va.json item-picker names org.oscairn.va.model");
}

// Types/org.oscairn.va/model.json, Models-Yamaha/*.ova-model/model.json, and docs/model.schema.json:
// every shipped model parses cleanly and bad JSON is refused.
void shippedModelsAndParser() {
    const std::string dir = VA_SOURCE_DIR;
    const std::string typeDoc = readFile(dir + "/Types/org.oscairn.va/model.json");
    check(typeDoc.find("\"org.oscairn.va.model\"") != std::string::npos, "Types/org.oscairn.va/model.json declares org.oscairn.va.model");
    check(typeDoc.find("\".ova-model\"") != std::string::npos, "Types/org.oscairn.va/model.json declares .ova-model folder suffix");
    check(typeDoc.find("\"Items/org.oscairn.va.model\"") != std::string::npos, "Types/org.oscairn.va/model.json declares Items/org.oscairn.va.model folder");

    const std::string schema = readFile(dir + "/docs/model.schema.json");
    check(schema.find("\"org.oscairn.va.model\"") != std::string::npos, "docs/model.schema.json names org.oscairn.va.model");

    std::vector<std::string> refused;
    const auto models = va::listModels({dir + "/Models-Yamaha"}, refused);
    check(refused.empty(), "Models-Yamaha/ has refused files" + (refused.empty() ? std::string() : ": " + refused[0]));
    check(models.size() >= 2, "Models-Yamaha/ must ship Yamaha AN-X after Oscairn");
    check(models[0].id == va::kBuiltInModelId && models[0].name == va::kBuiltInModelName, "index 0 is built-in Oscairn");
    bool foundAnx = false;
    for (const auto& m : models) {
        if (m.id == "org.oscairn.va.yamaha-an-x") {
            foundAnx = true;
            check(m.name == "Yamaha AN-X", "Yamaha AN-X display name");
            check(m.params.oscHighpassHz == 17.f && m.params.outputInvert, "Yamaha AN-X sets 17 Hz HP and output_invert");
        }
    }
    check(foundAnx, "Models-Yamaha/Yamaha AN-X.ova-model/model.json loaded with id org.oscairn.va.yamaha-an-x");

    va::Model parsed;
    std::string err;
    const std::string minimal = R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"com.example.va.min","name":"Minimal"}})";
    check(va::parseModel(minimal, parsed, err), "minimal model parses: " + err);
    check(parsed.params.oscHighpassHz == 0.f && !parsed.params.outputInvert, "minimal model takes Oscairn defaults");

    const char* bad[] = {
        "[]",
        "{",
        R"({"format":"org.oscairn.organ.voicing","version":1,"info":{"id":"x.y","name":"X"}})",
        R"({"format":"org.oscairn.va.model","version":2,"info":{"id":"x.y","name":"X"}})",
        R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"x/y","name":"X"}})",
        R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"x.y","name":"X"},"unknown_field":1})",
        R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"x.y","name":"X"},"osc_highpass_hz":501})",
        R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"x.y","name":"X"},"osc_highpass_hz":-1})",
        R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"x.y","name":"X"},"output_invert":1})",
        R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"x.y","name":"X"},"calibration_db":99})",
        R"({"format":"org.oscairn.va.model","version":1,"info":{"id":"x.y","name":"X"},"key_follow_semis":[0,1,2]})",
    };
    for (const char* b : bad) {
        check(!va::parseModel(b, parsed, err), std::string("bad model must be refused: ") + b);
    }
}

}  // namespace

int main() {
    parametersMatchTheCode();
    modelsMatchTheCode();
    layoutNamesRealParameters();
    shippedModelsAndParser();
    std::printf("%d checks failed\n", failures);
    return failures ? 1 : 0;
}