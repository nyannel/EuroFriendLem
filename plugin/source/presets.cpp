#include "presets.h"

#include "voxcore/lem_engine.h"

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace fs = std::filesystem;

namespace {

std::string lowerAscii(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

bool readFile(const std::string& path, std::string& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    std::ostringstream ss;
    ss << f.rdbuf();
    out = ss.str();
    return true;
}

}  // namespace

std::string PresetBank::userPresetDir() {
#if defined(_WIN32)
    const char* appdata = std::getenv("APPDATA");
    if (appdata && *appdata) return std::string(appdata) + "\\EuroFriend\\presets";
    return "presets";
#elif defined(__APPLE__)
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/Library/Application Support/EuroFriend/presets";
#else
    const char* xdg = std::getenv("XDG_CONFIG_HOME");
    if (xdg && *xdg) return std::string(xdg) + "/eurofriend/presets";
    const char* home = std::getenv("HOME");
    return std::string(home ? home : ".") + "/.config/eurofriend/presets";
#endif
}

std::string PresetBank::sanitizeFileName(const std::string& name) {
    std::string out;
    for (unsigned char c : name) {
        if (std::isalnum(c) || c == ' ' || c == '-' || c == '_' || c == '.') out.push_back(static_cast<char>(c));
        else out.push_back('_');
    }
    size_t a = out.find_first_not_of(" .");
    size_t b = out.find_last_not_of(" .");
    if (a == std::string::npos) return "preset";
    out = out.substr(a, b - a + 1);
    if (out.empty()) out = "preset";
    if (out.size() > 64) out.resize(64);
    return out;
}

bool PresetBank::loadDir(const std::string& dir, bool factory) {
    std::error_code ec;
    if (dir.empty() || !fs::exists(dir, ec)) return true;
    std::vector<fs::path> files;
    for (const auto& entry : fs::directory_iterator(dir, ec)) {
        if (ec) break;
        if (!entry.is_regular_file()) continue;
        const auto ext = lowerAscii(entry.path().extension().string());
        if (ext == ".efp") files.push_back(entry.path());
    }
    std::sort(files.begin(), files.end());
    for (const auto& p : files) {
        std::string data;
        if (!readFile(p.string(), data)) continue;
        vox::LemSessionState st;
        if (!vox::deserializeLemSessionState(data, st, nullptr)) continue;
        Preset pr;
        pr.name = p.stem().string();
        pr.id = (factory ? "factory:" : "user:") + pr.name;
        pr.factory = factory;
        pr.filePath = p.string();
        pr.options = st.options;
        presets_.push_back(std::move(pr));
    }
    return true;
}

void PresetBank::load(const std::string& factoryDir, const std::string& userDir) {
    factoryDir_ = factoryDir;
    userDir_ = userDir;
    refresh();
}

void PresetBank::refresh() {
    presets_.clear();
    loadDir(factoryDir_, true);
    // Factory: "default" first, then alphabetical.
    std::stable_sort(presets_.begin(), presets_.end(), [](const Preset& a, const Preset& b) {
        if (a.factory != b.factory) return a.factory > b.factory;
        if (a.factory) {
            const bool ad = a.name == "default", bd = b.name == "default";
            if (ad != bd) return ad;
        }
        return lowerAscii(a.name) < lowerAscii(b.name);
    });
    loadDir(userDir_, false);
    std::stable_sort(presets_.begin(), presets_.end(), [](const Preset& a, const Preset& b) {
        if (a.factory != b.factory) return a.factory > b.factory;
        if (a.factory) {
            const bool ad = a.name == "default", bd = b.name == "default";
            if (ad != bd) return ad;
        }
        return lowerAscii(a.name) < lowerAscii(b.name);
    });
}

int PresetBank::findById(const std::string& id) const {
    for (size_t i = 0; i < presets_.size(); ++i)
        if (presets_[i].id == id) return static_cast<int>(i);
    return -1;
}

int PresetBank::findByName(const std::string& name) const {
    const std::string lo = lowerAscii(name);
    for (size_t i = 0; i < presets_.size(); ++i)
        if (lowerAscii(presets_[i].name) == lo) return static_cast<int>(i);
    return -1;
}

bool PresetBank::saveUser(const std::string& rawName, const vox::LemOptions& opt, Preset& out,
                          std::string* error, bool allowOverwrite) {
    std::string name = rawName;
    const size_t a = name.find_first_not_of(" \t\r\n");
    const size_t b = name.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) {
        if (error) *error = "enter a preset name";
        return false;
    }
    name = name.substr(a, b - a + 1);
    const std::string lo = lowerAscii(name);
    for (const auto& p : presets_) {
        if (p.factory && lowerAscii(p.name) == lo) {
            if (error) *error = "system presets are not overwritten - choose another name";
            return false;
        }
    }
    const std::string file = sanitizeFileName(name);
    const std::string path = (fs::path(userDir_) / (file + ".efp")).string();
    if (!allowOverwrite) {
        for (const auto& p : presets_)
            if (!p.factory && lowerAscii(p.name) == lo) {
                if (error) *error = "preset already exists";
                return false;
            }
    }
    std::error_code ec;
    fs::create_directories(userDir_, ec);
    vox::LemSessionState st;
    st.version = 1;
    st.presetId = "user:" + name;
    st.text.clear();
    st.options = opt;
    const std::string data = vox::serializeLemSessionState(st);
    const std::string tmp = path + ".tmp";
    {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (error) *error = "cannot write preset file";
            return false;
        }
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!f) {
            if (error) *error = "cannot write preset file";
            return false;
        }
    }
    fs::rename(tmp, path, ec);
    if (ec) {
        if (error) *error = "cannot write preset file";
        return false;
    }
    refresh();
    // The load step derives the preset id from the sanitized file stem.
    int idx = findById("user:" + file);
    if (idx < 0) {
        // Fallback for unusual names whose sanitized stem differs from the
        // raw display name.
        for (size_t i = 0; i < presets_.size(); ++i) {
            if (!presets_[i].factory && presets_[i].filePath == path) { idx = static_cast<int>(i); break; }
        }
    }
    if (idx < 0) {
        if (error) *error = "cannot reload preset";
        return false;
    }
    out = presets_[static_cast<size_t>(idx)];
    return true;
}

bool PresetBank::renameUser(const std::string& id, const std::string& rawName, Preset& out,
                            std::string* error) {
    const int idx = findById(id);
    if (idx < 0) {
        if (error) *error = "preset not found";
        return false;
    }
    const Preset cur = presets_[static_cast<size_t>(idx)];  // copy: refresh() invalidates refs
    if (cur.factory) {
        if (error) *error = "cannot rename system preset";
        return false;
    }
    std::string name = rawName;
    const size_t a = name.find_first_not_of(" \t\r\n");
    const size_t b = name.find_last_not_of(" \t\r\n");
    if (a == std::string::npos) {
        if (error) *error = "enter a preset name";
        return false;
    }
    name = name.substr(a, b - a + 1);
    const std::string lo = lowerAscii(name);
    for (const auto& p : presets_) {
        if (p.id == cur.id) continue;
        if (lowerAscii(p.name) == lo) {
            if (error) *error = p.factory ? "system presets are not overwritten - choose another name"
                                          : "preset already exists";
            return false;
        }
    }
    const std::string file = sanitizeFileName(name);
    std::error_code ec;
    const fs::path oldPath(cur.filePath);
    const fs::path dir = userDir_.empty() ? oldPath.parent_path() : fs::path(userDir_);
    const fs::path newPath = dir / (file + ".efp");
    bool sameFile = (newPath == oldPath);
    if (!sameFile) {
        std::error_code eqEc;
        if (fs::exists(oldPath, eqEc) && fs::exists(newPath, eqEc) && fs::equivalent(oldPath, newPath, eqEc))
            sameFile = true;  // case-only rename on a case-insensitive filesystem
    }
    if (!sameFile) {
        for (const auto& p : presets_) {
            if (p.id == cur.id) continue;
            if (fs::path(p.filePath) == newPath) {
                if (error) *error = "preset already exists";
                return false;
            }
        }
        if (fs::exists(newPath, ec)) {
            if (error) *error = "preset already exists";
            return false;
        }
    }
    if (name == cur.name && sameFile) {
        out = cur;
        return true;
    }
    fs::create_directories(dir, ec);
    vox::LemSessionState st;
    st.version = 1;
    st.presetId = "user:" + file;
    st.text.clear();
    st.options = cur.options;
    const std::string data = vox::serializeLemSessionState(st);
    const fs::path tmpPath = dir / (file + ".tmp");
    {
        std::ofstream f(tmpPath, std::ios::binary | std::ios::trunc);
        if (!f) {
            if (error) *error = "cannot write preset file";
            return false;
        }
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        if (!f) {
            if (error) *error = "cannot write preset file";
            std::error_code rmEc;
            fs::remove(tmpPath, rmEc);
            return false;
        }
    }
    if (sameFile) {
        // Rewrite in place (also handles a case-only rename on Windows, where
        // rename-over-existing would fail).
        fs::remove(oldPath, ec);
        if (ec) {
            std::error_code rmEc;
            fs::remove(tmpPath, rmEc);
            if (error) *error = "cannot rename preset";
            return false;
        }
        fs::rename(tmpPath, newPath, ec);
    } else {
        fs::rename(tmpPath, newPath, ec);
        if (!ec) {
            fs::remove(oldPath, ec);
            if (ec) {
                std::error_code rmEc;
                fs::remove(newPath, rmEc);
                if (error) *error = "cannot rename preset";
                return false;
            }
        }
    }
    if (ec) {
        std::error_code rmEc;
        fs::remove(tmpPath, rmEc);
        if (error) *error = "cannot rename preset";
        return false;
    }
    refresh();
    const std::string want = newPath.string();
    for (const auto& p : presets_) {
        if (!p.factory && p.filePath == want) {
            out = p;
            return true;
        }
    }
    if (error) *error = "cannot reload preset";
    return false;
}

bool PresetBank::deleteUser(const std::string& id, std::string* error) {
    const int idx = findById(id);
    if (idx < 0 || presets_[static_cast<size_t>(idx)].factory) {
        if (error) *error = "cannot delete system preset";
        return false;
    }
    std::error_code ec;
    fs::remove(presets_[static_cast<size_t>(idx)].filePath, ec);
    if (ec) {
        if (error) *error = "cannot delete preset";
        return false;
    }
    refresh();
    return true;
}
