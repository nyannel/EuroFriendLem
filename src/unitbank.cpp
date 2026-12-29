#include "voxcore/unitbank.h"

#include <cstring>
#include <fstream>

namespace vox {

namespace {

bool readU32(std::ifstream& f, uint32_t& v) {
    unsigned char b[4];
    if (!f.read(reinterpret_cast<char*>(b), 4)) return false;
    v = static_cast<uint32_t>(b[0]) | (static_cast<uint32_t>(b[1]) << 8) |
        (static_cast<uint32_t>(b[2]) << 16) | (static_cast<uint32_t>(b[3]) << 24);
    return true;
}

bool readString(std::ifstream& f, std::string& s) {
    unsigned char b[2];
    if (!f.read(reinterpret_cast<char*>(b), 2)) return false;
    uint16_t len = static_cast<uint16_t>(b[0] | (b[1] << 8));
    s.resize(len);
    if (len && !f.read(&s[0], len)) return false;
    return true;
}

}  // namespace

uint16_t UnitBank::ensureLabel(const std::string& s) {
    auto it = label_ids_.find(s);
    if (it != label_ids_.end()) return it->second;
    uint16_t id = static_cast<uint16_t>(labels_.size());
    labels_.push_back(s);
    label_ids_[s] = id;
    return id;
}

uint32_t UnitBank::ensureTake(const std::string& s) {
    for (uint32_t i = 0; i < takes_.size(); ++i)
        if (takes_[static_cast<size_t>(i)] == s) return i;
    takes_.push_back(s);
    return static_cast<uint32_t>(takes_.size() - 1);
}

const std::string& UnitBank::label(uint16_t id) const {
    static const std::string kEmpty;
    if (id >= labels_.size()) return kEmpty;
    return labels_[id];
}

int UnitBank::labelId(const std::string& s) const {
    auto it = label_ids_.find(s);
    return it == label_ids_.end() ? -1 : static_cast<int>(it->second);
}

bool UnitBank::labelIs(uint16_t id, const char* s) const {
    return id < labels_.size() && labels_[id] == s;
}

BankSection& UnitBank::section(int lang) { return sections_[lang == 1 ? 1 : 0]; }
const BankSection& UnitBank::section(int lang) const { return sections_[lang == 1 ? 1 : 0]; }

const std::vector<UnitRec>& UnitBank::units(int lang) const {
    return sections_[lang == 1 ? 1 : 0].units;
}

std::size_t UnitBank::unitCount(int lang) const { return units(lang).size(); }

bool UnitBank::load(const std::string& path, std::string* error) {
    std::ifstream f(path, std::ios::binary);
    if (!f) {
        if (error) *error = "cannot open bank: " + path;
        return false;
    }
    char magic[4];
    if (!f.read(magic, 4) || std::memcmp(magic, "VXB1", 4) != 0) {
        if (error) *error = "bad bank magic: " + path;
        return false;
    }
    labels_.clear();
    label_ids_.clear();
    takes_.clear();
    uint32_t n_labels = 0, n_takes = 0, n_sections = 0;
    if (!readU32(f, n_labels)) return false;
    for (uint32_t i = 0; i < n_labels; ++i) {
        std::string s;
        if (!readString(f, s)) return false;
        ensureLabel(s);
    }
    if (!readU32(f, n_takes)) return false;
    for (uint32_t i = 0; i < n_takes; ++i) {
        std::string s;
        if (!readString(f, s)) return false;
        takes_.push_back(s);
    }
    if (!readU32(f, n_sections)) return false;
    indexed_[0] = indexed_[1] = false;
    has_section_[0] = has_section_[1] = false;
    sections_[0] = BankSection{};
    sections_[1] = BankSection{};
    for (uint32_t s = 0; s < n_sections; ++s) {
        uint32_t lang = 0, n = 0;
        if (!readU32(f, lang) || !readU32(f, n)) return false;
        const int li = lang == 1 ? 1 : 0;
        auto& sec = sections_[li];
        sec.lang = li;
        sec.units.resize(n);
        if (n && !f.read(reinterpret_cast<char*>(sec.units.data()),
                         static_cast<std::streamsize>(n * sizeof(UnitRec)))) {
            if (error) *error = "truncated bank units";
            return false;
        }
        has_section_[li] = true;
    }
    int sp = labelId("SP");
    sp_id_ = sp >= 0 ? static_cast<uint16_t>(sp) : ensureLabel("SP");
    buildIndex(0);
    buildIndex(1);
    return true;
}

void UnitBank::buildIndex(int lang) {
    const int li = lang == 1 ? 1 : 0;
    auto& sec = sections_[li];
    sec.lang = li;
    sec.index.clear();
    sec.index.reserve(sec.units.size() / 2 + 16);
    for (uint32_t i = 0; i < sec.units.size(); ++i) {
        const UnitRec& u = sec.units[i];
        const int n = u.n_phones;
        if (n <= 0 || n > 8) continue;
        std::string key(reinterpret_cast<const char*>(u.phones), static_cast<size_t>(n));
        sec.index[key].push_back(i);
    }
    indexed_[li] = true;
}

const std::vector<uint32_t>* UnitBank::find(int lang, const uint8_t* ids, int len) const {
    if (len <= 0 || len > 8) return nullptr;
    const auto& sec = sections_[lang == 1 ? 1 : 0];
    std::string key(reinterpret_cast<const char*>(ids), static_cast<size_t>(len));
    auto it = sec.index.find(key);
    return it == sec.index.end() ? nullptr : &it->second;
}

}  // namespace vox
