// EuroFriend Lem preset bank: factory + user .efp files (plugin/data layer).
// Core voxcore knows nothing about presets; .efp files are versioned
// LemSessionState documents with text = empty.
#pragma once

#include "voxcore/lem_synth.h"

#include <string>
#include <vector>

struct Preset {
    std::string id;        // "factory:<name>" or "user:<name>"
    std::string name;      // display name (file stem)
    bool factory = false;
    std::string filePath;
    vox::LemOptions options;
};

class PresetBank {
public:
    void load(const std::string& factoryDir, const std::string& userDir);
    void refresh();

    const std::vector<Preset>& presets() const { return presets_; }
    int findById(const std::string& id) const;
    int findByName(const std::string& name) const;

    // Save as a user preset. Never touches factory files. Refuses names that
    // collide with a factory preset name (case-insensitive).
    bool saveUser(const std::string& name, const vox::LemOptions& opt, Preset& out,
                  std::string* error = nullptr, bool allowOverwrite = true);
    bool deleteUser(const std::string& id, std::string* error = nullptr);
    // Rename a user preset (never a factory one). Trims the name, refuses
    // empty names and case-insensitive collisions with factory or other user
    // presets, writes a new .efp and removes the old file. `out` is the
    // reloaded preset (its id may change because ids derive from the filename).
    bool renameUser(const std::string& id, const std::string& rawName, Preset& out,
                    std::string* error = nullptr);

    const std::string& factoryDir() const { return factoryDir_; }
    const std::string& userDir() const { return userDir_; }

    static std::string userPresetDir();
    static std::string sanitizeFileName(const std::string& name);

private:
    bool loadDir(const std::string& dir, bool factory);
    std::string factoryDir_;
    std::string userDir_;
    std::vector<Preset> presets_;
};
