// SPDX-License-Identifier: AGPL-3.0-or-later
// Strict JSON parser, validator and folder scanner for org.oscairn.va.model v1 items (RFC 0052).
#include "model.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

namespace va {
namespace {

struct Json {
    enum Type { Null, Bool, Number, String, Array, Object } type = Null;
    bool b = false;
    double num = 0;
    bool isInt = false;
    int64_t i = 0;
    std::string str;
    std::vector<Json> arr;
    std::map<std::string, Json> obj;
};

class Parser {
public:
    explicit Parser(const std::string& s) : s_(s) {}

    bool parse(Json& out, std::string& err) {
        skipWs();
        if (!parseValue(out, 0, err)) return false;
        skipWs();
        if (pos_ != s_.size()) { err = "trailing characters after JSON value"; return false; }
        return true;
    }

private:
    const std::string& s_;
    size_t pos_ = 0;

    void skipWs() {
        while (pos_ < s_.size() && (s_[pos_] == ' ' || s_[pos_] == '\t' || s_[pos_] == '\n' || s_[pos_] == '\r')) ++pos_;
    }
    bool eof() const { return pos_ >= s_.size(); }
    char peek() const { return pos_ < s_.size() ? s_[pos_] : '\0'; }

    bool parseValue(Json& out, int depth, std::string& err) {
        if (depth > 32) { err = "JSON nesting too deep"; return false; }
        skipWs();
        if (eof()) { err = "unexpected end of JSON"; return false; }
        const char c = peek();
        if (c == '{') return parseObject(out, depth + 1, err);
        if (c == '[') return parseArray(out, depth + 1, err);
        if (c == '"') { out = Json{}; out.type = Json::String; return parseString(out.str, err); }
        if (c == 't') return parseLit("true", Json::Bool, true, out, err);
        if (c == 'f') return parseLit("false", Json::Bool, false, out, err);
        if (c == 'n') return parseLit("null", Json::Null, false, out, err);
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out, err);
        err = std::string("unexpected character '") + c + "' in JSON";
        return false;
    }

    bool parseLit(const char* lit, Json::Type t, bool bv, Json& out, std::string& err) {
        for (size_t k = 0; lit[k]; ++k) {
            if (pos_ >= s_.size() || s_[pos_] != lit[k]) { err = std::string("invalid token, expected ") + lit; return false; }
            ++pos_;
        }
        out = Json{};
        out.type = t;
        out.b = bv;
        return true;
    }

    static void appendUtf8(std::string& out, uint32_t cp) {
        if (cp <= 0x7F) {
            out.push_back(char(cp));
        } else if (cp <= 0x7FF) {
            out.push_back(char(0xC0 | (cp >> 6)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        } else if (cp <= 0xFFFF) {
            out.push_back(char(0xE0 | (cp >> 12)));
            out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(char(0xF0 | (cp >> 18)));
            out.push_back(char(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(char(0x80 | (cp & 0x3F)));
        }
    }

    bool parseHex4(uint32_t& out, std::string& err) {
        if (pos_ + 4 > s_.size()) { err = "truncated \\u escape"; return false; }
        uint32_t v = 0;
        for (int k = 0; k < 4; ++k) {
            const char c = s_[pos_++];
            v <<= 4;
            if (c >= '0' && c <= '9') v |= uint32_t(c - '0');
            else if (c >= 'a' && c <= 'f') v |= uint32_t(10 + c - 'a');
            else if (c >= 'A' && c <= 'F') v |= uint32_t(10 + c - 'A');
            else { err = "invalid hex digit in \\u escape"; return false; }
        }
        out = v;
        return true;
    }

    bool parseString(std::string& out, std::string& err) {
        if (peek() != '"') { err = "expected '\"'"; return false; }
        ++pos_;
        out.clear();
        while (!eof()) {
            const unsigned char c = static_cast<unsigned char>(s_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) { err = "unescaped control character in string"; return false; }
            if (c != '\\') { out.push_back(char(c)); continue; }
            if (eof()) { err = "unterminated escape in string"; return false; }
            const char e = s_[pos_++];
            switch (e) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                uint32_t cp = 0;
                if (!parseHex4(cp, err)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 > s_.size() || s_[pos_] != '\\' || s_[pos_ + 1] != 'u') { err = "unpaired high surrogate"; return false; }
                    pos_ += 2;
                    uint32_t lo = 0;
                    if (!parseHex4(lo, err)) return false;
                    if (lo < 0xDC00 || lo > 0xDFFF) { err = "invalid low surrogate"; return false; }
                    cp = 0x10000 + (((cp - 0xD800) << 10) | (lo - 0xDC00));
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                    err = "unpaired low surrogate";
                    return false;
                }
                appendUtf8(out, cp);
                break;
            }
            default:
                err = std::string("invalid escape '\\") + e + "'";
                return false;
            }
        }
        err = "unterminated string";
        return false;
    }

    bool parseNumber(Json& out, std::string& err) {
        const size_t start = pos_;
        bool neg = false;
        if (peek() == '-') { neg = true; ++pos_; }
        if (eof()) { err = "invalid number"; return false; }
        if (peek() == '0') {
            ++pos_;
            if (!eof() && s_[pos_] >= '0' && s_[pos_] <= '9') { err = "leading zero in number"; return false; }
        } else if (peek() >= '1' && peek() <= '9') {
            while (!eof() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        } else {
            err = "invalid number";
            return false;
        }
        bool fracOrExp = false;
        if (peek() == '.') {
            fracOrExp = true;
            ++pos_;
            if (eof() || s_[pos_] < '0' || s_[pos_] > '9') { err = "invalid decimal number"; return false; }
            while (!eof() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        if (peek() == 'e' || peek() == 'E') {
            fracOrExp = true;
            ++pos_;
            if (peek() == '+' || peek() == '-') ++pos_;
            if (eof() || s_[pos_] < '0' || s_[pos_] > '9') { err = "invalid exponent in number"; return false; }
            while (!eof() && s_[pos_] >= '0' && s_[pos_] <= '9') ++pos_;
        }
        const std::string tok = s_.substr(start, pos_ - start);
        char* end = nullptr;
        const double d = std::strtod(tok.c_str(), &end);
        if (!end || *end != '\0' || !std::isfinite(d)) { err = "number out of range"; return false; }
        out = Json{};
        out.type = Json::Number;
        out.num = d;
        if (!fracOrExp) {
            char* iend = nullptr;
            const long long iv = std::strtoll(tok.c_str(), &iend, 10);
            if (iend && *iend == '\0' && (!neg || iv <= 0)) { out.isInt = true; out.i = int64_t(iv); }
        }
        return true;
    }

    bool parseArray(Json& out, int depth, std::string& err) {
        ++pos_;  // '['
        out = Json{};
        out.type = Json::Array;
        skipWs();
        if (peek() == ']') { ++pos_; return true; }
        for (;;) {
            Json elem;
            if (!parseValue(elem, depth, err)) return false;
            out.arr.push_back(std::move(elem));
            skipWs();
            if (peek() == ']') { ++pos_; return true; }
            if (peek() != ',') { err = "expected ',' or ']' in array"; return false; }
            ++pos_;
        }
    }

    bool parseObject(Json& out, int depth, std::string& err) {
        ++pos_;  // '{'
        out = Json{};
        out.type = Json::Object;
        skipWs();
        if (peek() == '}') { ++pos_; return true; }
        for (;;) {
            skipWs();
            if (peek() != '"') { err = "expected string key in object"; return false; }
            std::string key;
            if (!parseString(key, err)) return false;
            skipWs();
            if (peek() != ':') { err = "expected ':' after key"; return false; }
            ++pos_;
            Json val;
            if (!parseValue(val, depth, err)) return false;
            out.obj[std::move(key)] = std::move(val);
            skipWs();
            if (peek() == '}') { ++pos_; return true; }
            if (peek() != ',') { err = "expected ',' or '}' in object"; return false; }
            ++pos_;
        }
    }
};

const char* const kAllowedFields[] = {
    "format",
    "version",
    "info",
    "osc_highpass_hz",
    "output_invert",
    "calibration_db",
    "noise_gain",
    "drift_period_s",
    "release_threshold",
    "low_release_rate",
    "key_follow_semis",
    "drift_mean_cents",
    "drift_static_sd_cents",
    "drift_amp_cents",
    "drift_cut_semis",
};

const char* const kAllowedInfoFields[] = {
    "id",
    "name",
    "description",
    "tags",
    "color",
    "revision",
    "parent",
    "hash",
    "origin",
};

bool isAllowedField(const std::string& k) {
    for (const char* f : kAllowedFields) if (k == f) return true;
    return false;
}

bool isAllowedInfoField(const std::string& k) {
    for (const char* f : kAllowedInfoFields) if (k == f) return true;
    return false;
}

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) c = char(std::tolower(static_cast<unsigned char>(c)));
    return out;
}

std::string fmtNum(double v) {
    char buf[64];
    std::snprintf(buf, sizeof buf, "%g", v);
    return buf;
}

bool readNumber(const Json& v, const std::string& at, double lo, double hi, double& out, std::string& err) {
    if (v.type != Json::Number || !std::isfinite(v.num)) { err = "`" + at + "` is not a number"; return false; }
    if (v.num < lo || v.num > hi) { err = "`" + at + "` is " + fmtNum(v.num) + ": " + fmtNum(lo) + " to " + fmtNum(hi); return false; }
    out = v.num;
    return true;
}

bool readArray6(const Json& v, const char* key, double lo, double hi, float out[6], std::string& err) {
    if (v.type != Json::Array) { err = std::string("`") + key + "` is not an array"; return false; }
    if (v.arr.size() != 6) { err = std::string("`") + key + "` has " + std::to_string(v.arr.size()) + " entries: it has 6"; return false; }
    for (size_t i = 0; i < 6; ++i) {
        double d = 0;
        if (!readNumber(v.arr[i], std::string(key) + "[" + std::to_string(i) + "]", lo, hi, d, err)) return false;
        out[i] = float(d);
    }
    return true;
}

bool checkTextField(const std::map<std::string, Json>& obj, const char* key, size_t maxBytes, bool allowControl,
                    bool required, std::string& out, std::string& err) {
    auto it = obj.find(key);
    if (it == obj.end()) {
        if (required) { err = std::string("no `") + key + "`"; return false; }
        return true;
    }
    if (it->second.type != Json::String) { err = std::string("`") + key + "` is not a string"; return false; }
    const std::string& s = it->second.str;
    if (s.empty() || s.size() > maxBytes) {
        err = std::string("`") + key + "` is " + std::to_string(s.size()) + " bytes: 1 to " + std::to_string(maxBytes);
        return false;
    }
    if (!allowControl) {
        for (unsigned char c : s) {
            if (c < 0x20 || c == 0x7F) { err = std::string("`") + key + "` has a control character"; return false; }
        }
    }
    out = s;
    return true;
}

}  // namespace

Model builtInModel() {
    return Model{kBuiltInModelId, kBuiltInModelName, "", "", vcore::ModelParams{}};
}

bool isBuiltInModelToken(const std::string& token) {
    if (token.empty() || token == "0") return true;
    const std::string low = toLowerAscii(token);
    return low == "oscairn" || low == kBuiltInModelId || low == "neutral" || low == "org.oscairn.va.neutral";
}

std::string canonicalModelId(const std::string& token) {
    if (isBuiltInModelToken(token)) return kBuiltInModelId;
    if (token == "1" || token == "yamaha-an-x") return "org.oscairn.va.yamaha-an-x";
    return token;
}

bool isSha256Hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (unsigned char c : s) {
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}

bool parseModel(const std::string& text, Model& out, std::string& err) {
    if (text.size() > kMaxModelFileBytes) {
        err = "larger than " + std::to_string(kMaxModelFileBytes) + " bytes";
        return false;
    }
    Json root;
    Parser p(text);
    if (!p.parse(root, err)) { err = "not valid JSON: " + err; return false; }
    if (root.type != Json::Object) { err = "not a JSON object"; return false; }

    for (const auto& kv : root.obj) {
        if (!isAllowedField(kv.first)) {
            err = "unknown field `" + kv.first + "`";
            return false;
        }
    }

    auto itFormat = root.obj.find("format");
    if (itFormat == root.obj.end()) {
        err = std::string("no `format`: a VA model says \"format\": \"") + kModelFormat + "\"";
        return false;
    }
    if (itFormat->second.type != Json::String || itFormat->second.str != kModelFormat) {
        err = std::string("format is not \"") + kModelFormat + "\": not a VA model";
        return false;
    }

    auto itVer = root.obj.find("version");
    if (itVer == root.obj.end()) { err = "no `version`"; return false; }
    if (itVer->second.type != Json::Number || !itVer->second.isInt || itVer->second.i != kModelVersion) {
        err = "version: this VA reads version " + std::to_string(kModelVersion);
        return false;
    }

    auto itInfo = root.obj.find("info");
    if (itInfo == root.obj.end() || itInfo->second.type != Json::Object) {
        err = "no `info` object";
        return false;
    }
    const auto& info = itInfo->second.obj;
    for (const auto& kv : info) {
        if (!isAllowedInfoField(kv.first)) {
            err = "unknown field `info." + kv.first + "`";
            return false;
        }
    }

    std::string id, name;
    if (!checkTextField(info, "id", 64, false, true, id, err)) return false;
    for (unsigned char c : id) {
        if (!(std::isalnum(c) || c == '.' || c == '-' || c == '_')) {
            err = "`info.id` \"" + id + "\" has a character other than A-Z, a-z, 0-9, '.', '-' and '_'";
            return false;
        }
    }
    if (!checkTextField(info, "name", 256, false, true, name, err)) return false;

    vcore::ModelParams m{};
    double d = 0;

    if (auto it = root.obj.find("osc_highpass_hz"); it != root.obj.end()) {
        if (!readNumber(it->second, "osc_highpass_hz", 0.0, 500.0, d, err)) return false;
        m.oscHighpassHz = float(d);
    }
    if (auto it = root.obj.find("output_invert"); it != root.obj.end()) {
        if (it->second.type != Json::Bool) { err = "`output_invert` is not true or false"; return false; }
        m.outputInvert = it->second.b;
    }
    if (auto it = root.obj.find("calibration_db"); it != root.obj.end()) {
        if (!readNumber(it->second, "calibration_db", -24.0, 12.0, d, err)) return false;
        m.calibrationDb = d;
    }
    if (auto it = root.obj.find("noise_gain"); it != root.obj.end()) {
        if (!readNumber(it->second, "noise_gain", 0.0, 4.0, d, err)) return false;
        m.noiseGain = float(d);
    }
    if (auto it = root.obj.find("drift_period_s"); it != root.obj.end()) {
        if (!readNumber(it->second, "drift_period_s", 0.1, 30.0, d, err)) return false;
        m.driftPeriod = d;
    }
    if (auto it = root.obj.find("release_threshold"); it != root.obj.end()) {
        if (!readNumber(it->second, "release_threshold", 0.0, 1.0, d, err)) return false;
        m.releaseThreshold = d;
    }
    if (auto it = root.obj.find("low_release_rate"); it != root.obj.end()) {
        if (!readNumber(it->second, "low_release_rate", 0.1, 2.0, d, err)) return false;
        m.lowReleaseRate = d;
    }
    if (auto it = root.obj.find("key_follow_semis"); it != root.obj.end()) {
        if (!readArray6(it->second, "key_follow_semis", 0.0, 4.0, m.keyFollowSemis, err)) return false;
    }
    if (auto it = root.obj.find("drift_mean_cents"); it != root.obj.end()) {
        if (!readArray6(it->second, "drift_mean_cents", -100.0, 100.0, m.driftMean, err)) return false;
    }
    if (auto it = root.obj.find("drift_static_sd_cents"); it != root.obj.end()) {
        if (!readArray6(it->second, "drift_static_sd_cents", 0.0, 100.0, m.driftStaticSd, err)) return false;
    }
    if (auto it = root.obj.find("drift_amp_cents"); it != root.obj.end()) {
        if (!readArray6(it->second, "drift_amp_cents", 0.0, 100.0, m.driftAmp, err)) return false;
    }
    if (auto it = root.obj.find("drift_cut_semis"); it != root.obj.end()) {
        if (!readArray6(it->second, "drift_cut_semis", 0.0, 24.0, m.driftCut, err)) return false;
    }

    out = Model{std::move(id), std::move(name), "", "", m};
    return true;
}

bool readModelFile(const std::string& path, Model& out, std::string& err) {
    std::ifstream in(path, std::ios::binary);
    if (!in) { err = path + ": cannot open file"; return false; }
    std::string text;
    char buf[4096];
    while (in.read(buf, sizeof buf) || in.gcount() > 0) {
        text.append(buf, size_t(in.gcount()));
        if (text.size() > kMaxModelFileBytes) {
            err = path + ": larger than " + std::to_string(kMaxModelFileBytes) + " bytes";
            return false;
        }
    }
    std::string parseErr;
    if (!parseModel(text, out, parseErr)) {
        err = path + ": " + parseErr;
        return false;
    }
    out.path = path;
    return true;
}

std::vector<Model> listModels(const std::vector<std::string>& folders, std::vector<std::string>& refused) {
    std::vector<Model> out;
    out.push_back(builtInModel());
    namespace fs = std::filesystem;
    const std::string suffix = kModelFolderSuffix;

    std::vector<Model> discovered;
    for (const auto& folder : folders) {
        std::error_code ec;
        if (folder.empty() || !fs::is_directory(folder, ec)) continue;
        std::vector<fs::path> itemDocs;
        for (const auto& entry : fs::directory_iterator(folder, ec)) {
            if (ec) break;
            if (!entry.is_directory(ec)) continue;
            const std::string name = entry.path().filename().string();
            if (name.size() <= suffix.size() || name.compare(name.size() - suffix.size(), suffix.size(), suffix) != 0) continue;
            const fs::path doc = entry.path() / kModelDocName;
            if (fs::is_regular_file(doc, ec)) itemDocs.push_back(doc);
        }
        std::sort(itemDocs.begin(), itemDocs.end());
        for (const auto& file : itemDocs) {
            Model m;
            std::string err;
            if (!readModelFile(file.string(), m, err)) {
                refused.push_back(err);
                continue;
            }
            bool dup = isBuiltInModelToken(m.id);
            for (const auto& prev : discovered) if (prev.id == m.id) { dup = true; break; }
            if (dup) {
                refused.push_back(file.string() + ": id " + m.id + " is already another model's; the first one is kept");
                continue;
            }
            discovered.push_back(std::move(m));
        }
    }

    std::sort(discovered.begin(), discovered.end(), [](const Model& a, const Model& b) { return a.id < b.id; });
    for (auto& m : discovered) {
        if (out.size() >= kMaxModels) {
            refused.push_back(m.path + ": more than " + std::to_string(kMaxModels) + " models; this one and any after it are left out");
            break;
        }
        out.push_back(std::move(m));
    }
    return out;
}

}  // namespace va
