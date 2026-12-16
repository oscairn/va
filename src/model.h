// SPDX-License-Identifier: AGPL-3.0-or-later
// Asset-based VA model files: kind "org.oscairn.va/model", version 1 (docs/models.md).
//
// A model file is one JSON object. Every field is checked for type, range and length; unknown
// fields are refused. Any omitted model field takes the built-in Neutral model's value.
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "../core/vcore.h"

namespace va {

inline constexpr const char* kModelKind = "org.oscairn.va/model";
inline constexpr int kModelVersion = 1;
inline constexpr const char* kBuiltInModelId = "org.oscairn.va.neutral";
inline constexpr const char* kBuiltInModelName = "Neutral";
inline constexpr uint32_t kMaxModels = 64;
inline constexpr size_t kMaxModelFileBytes = 1u << 20;  // 1 MiB

struct Model {
    std::string id;
    std::string name;
    std::string path;  // empty for the built-in Neutral model
    vcore::ModelParams params;
};

// The built-in Neutral model (always index 0).
Model builtInModel();

// Parse and strictly validate a model JSON string.
bool parseModel(const std::string& text, Model& out, std::string& error);

// Read and strictly validate a model JSON file from disk.
bool readModelFile(const std::string& path, Model& out, std::string& error);

// Discover models from `folders`: Neutral at index 0, followed by valid *.json models sorted by id
// (at most kMaxModels total). Refused files and duplicate ids are appended to `refused`.
std::vector<Model> listModels(const std::vector<std::string>& folders, std::vector<std::string>& refused);

// Resolve legacy model id aliases ("neutral" -> "org.oscairn.va.neutral",
// "yamaha-an-x" -> "org.oscairn.va.yamaha-an-x").
std::string canonicalModelId(const std::string& token);

}  // namespace va
