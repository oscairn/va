// SPDX-License-Identifier: AGPL-3.0-or-later
// Library-item VA models (RFC 0052): type/format "org.oscairn.va.model", version 1 (docs/models.md).
//
// Each model is a managed library item folder (<Name>.ova-model/model.json) holding one JSON object
// with `format`, `version`, `info` (`id`, `name`, ...), and optional law/behavior overrides. Every
// field is checked for type, range and length; unknown fields are refused. Any omitted model field
// takes the built-in Oscairn model's value.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../core/vcore.h"

namespace va {

inline constexpr const char* kModelFormat = "org.oscairn.va.model";
inline constexpr const char* kModelFolderSuffix = ".ova-model";
inline constexpr const char* kModelDocName = "model.json";
inline constexpr const char* kModelPickerId = "model";
inline constexpr int kModelVersion = 1;
inline constexpr const char* kBuiltInModelId = "org.oscairn.va.oscairn";
inline constexpr const char* kBuiltInModelName = "Oscairn";
inline constexpr uint32_t kMaxModels = 64;
inline constexpr size_t kMaxModelFileBytes = 1u << 20;  // 1 MiB

struct Model {
    std::string id;
    std::string name;
    std::string sha256;  // 64 lowercase hex digits when provided by oscairn.assets/draft-5, else empty
    std::string path;    // empty for the built-in Oscairn model
    vcore::ModelParams params;
};

// The built-in Oscairn model (always index 0).
Model builtInModel();

// Parse and strictly validate an org.oscairn.va.model v1 JSON document.
bool parseModel(const std::string& text, Model& out, std::string& error);

// Read and strictly validate an org.oscairn.va.model v1 JSON document from disk.
bool readModelFile(const std::string& path, Model& out, std::string& error);

// Discover models from `folders` (fallback when the host does not provide oscairn.assets/draft-5):
// Oscairn at index 0, followed by valid <Name>.ova-model/model.json items sorted by id (at most
// kMaxModels total). Refused items and duplicate ids are appended to `refused`.
std::vector<Model> listModels(const std::vector<std::string>& folders, std::vector<std::string>& refused);

// True if `token` names the built-in Oscairn model (including legacy "0", "neutral",
// "org.oscairn.va.neutral").
bool isBuiltInModelToken(const std::string& token);

// Resolve legacy model id aliases ("neutral"/"org.oscairn.va.neutral"/"oscairn" ->
// "org.oscairn.va.oscairn", "1"/"yamaha-an-x" -> "org.oscairn.va.yamaha-an-x").
std::string canonicalModelId(const std::string& token);

// True if `s` is 64 lowercase hex digits.
bool isSha256Hex(const std::string& s);

}  // namespace va
