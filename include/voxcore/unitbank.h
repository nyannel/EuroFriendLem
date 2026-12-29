// Binary unit bank (VXB1) built from the Lem Singing Corpus recordings.
#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

#pragma pack(push, 1)
struct UnitRec {
    uint8_t n_phones;
    uint8_t phones[8];      // phone label ids
    uint32_t take;          // take id
    float start, end;       // seconds in the source take
    float rel_dur[8];       // duration of each phone inside the unit
    int8_t midi_first;      // -1 if unknown
    int8_t midi_last;
    uint8_t n_notes;
    uint8_t pad;
    uint16_t prev, next;    // neighbouring source phone ids (SP at edges)
    float rms;
    float spec_first[8];
    float spec_last[8];
    float mfcc_first[12];
    float mfcc_last[12];
};
#pragma pack(pop)

static_assert(sizeof(UnitRec) == 225, "UnitRec binary layout must stay 225 bytes");

struct BankSection {
    int lang = 0;  // 0 = English bank, 1 = Japanese bank
    std::vector<UnitRec> units;
    std::unordered_map<std::string, std::vector<uint32_t>> index;
};

class UnitBank {
public:
    bool load(const std::string& path, std::string* error = nullptr);

    const std::vector<std::string>& labels() const { return labels_; }
    const std::vector<std::string>& takes() const { return takes_; }
    const std::string& label(uint16_t id) const;
    int labelId(const std::string& s) const;
    uint16_t ensureLabel(const std::string& s);
    uint32_t ensureTake(const std::string& s);
    uint16_t spId() const { return sp_id_; }
    bool labelIs(uint16_t id, const char* s) const;

    const std::vector<UnitRec>& units(int lang) const;
    std::size_t unitCount(int lang) const;
    BankSection& section(int lang);
    const BankSection& section(int lang) const;

    void buildIndex(int lang);
    const std::vector<uint32_t>* find(int lang, const uint8_t* ids, int len) const;

private:
    std::vector<std::string> labels_, takes_;
    std::unordered_map<std::string, uint16_t> label_ids_;
    BankSection sections_[2];
    uint16_t sp_id_ = 0;
    bool indexed_[2] = {false, false};
    bool has_section_[2] = {false, false};
};

}  // namespace vox
