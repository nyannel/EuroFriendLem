#include "voxcore/phonemes.h"

#include <array>
#include <cctype>
#include <cstdlib>
#include <cstring>

namespace vox {

namespace {

PhoneData& init(PhoneData& d, Phoneme id, const char* name, PhoneClass cls, bool voiced,
                float f1a, float f2a, float f3a,
                float f1b, float f2b, float f3b,
                float dur, float voiced_gain) {
    d.id = id;
    d.name = name;
    d.cls = cls;
    d.voiced = voiced;
    d.vowel = (cls == PhoneClass::Vowel);
    d.f1a = f1a; d.f2a = f2a; d.f3a = f3a;
    d.f1b = f1b; d.f2b = f2b; d.f3b = f3b;
    d.nominal_dur = dur;
    d.voiced_gain = voiced_gain;
    return d;
}

std::array<PhoneData, static_cast<size_t>(Phoneme::COUNT)>& table() {
    static std::array<PhoneData, static_cast<size_t>(Phoneme::COUNT)> t = [] {
        std::array<PhoneData, static_cast<size_t>(Phoneme::COUNT)> a{};
        auto idx = [](Phoneme p) { return static_cast<size_t>(p); };

        init(a[idx(Phoneme::SIL)], Phoneme::SIL, "SIL", PhoneClass::Silence, false,
             500, 1500, 2500, 500, 1500, 2500, 0.05f, 0.0f);

        // ---- vowels (male-reference targets, Hz) ----
        PhoneData& vIY = init(a[idx(Phoneme::IY)], Phoneme::IY, "IY", PhoneClass::Vowel, true,
                              270, 2290, 3010, 270, 2290, 3010, 0.16f, 1.0f);
        init(a[idx(Phoneme::IH)], Phoneme::IH, "IH", PhoneClass::Vowel, true,
             390, 1990, 2550, 390, 1990, 2550, 0.14f, 1.0f);
        init(a[idx(Phoneme::EH)], Phoneme::EH, "EH", PhoneClass::Vowel, true,
             530, 1840, 2480, 530, 1840, 2480, 0.15f, 1.0f);
        init(a[idx(Phoneme::AE)], Phoneme::AE, "AE", PhoneClass::Vowel, true,
             660, 1720, 2410, 660, 1720, 2410, 0.17f, 1.0f);
        init(a[idx(Phoneme::AA)], Phoneme::AA, "AA", PhoneClass::Vowel, true,
             730, 1090, 2440, 730, 1090, 2440, 0.17f, 1.0f);
        init(a[idx(Phoneme::AO)], Phoneme::AO, "AO", PhoneClass::Vowel, true,
             570, 840, 2410, 570, 840, 2410, 0.17f, 1.0f);
        init(a[idx(Phoneme::UH)], Phoneme::UH, "UH", PhoneClass::Vowel, true,
             440, 1020, 2240, 440, 1020, 2240, 0.13f, 1.0f);
        init(a[idx(Phoneme::UW)], Phoneme::UW, "UW", PhoneClass::Vowel, true,
             300, 870, 2240, 300, 870, 2240, 0.15f, 1.0f);
        init(a[idx(Phoneme::AH)], Phoneme::AH, "AH", PhoneClass::Vowel, true,
             640, 1190, 2390, 640, 1190, 2390, 0.12f, 1.0f);
        init(a[idx(Phoneme::ER)], Phoneme::ER, "ER", PhoneClass::Vowel, true,
             490, 1350, 1690, 490, 1350, 1690, 0.16f, 1.0f);

        // ---- diphthongs: A -> B ----
        PhoneData& vAY = init(a[idx(Phoneme::AY)], Phoneme::AY, "AY", PhoneClass::Vowel, true,
                              730, 1090, 2440, 390, 1990, 2550, 0.21f, 1.0f);
        init(a[idx(Phoneme::EY)], Phoneme::EY, "EY", PhoneClass::Vowel, true,
             530, 1840, 2480, 390, 1990, 2550, 0.19f, 1.0f);
        init(a[idx(Phoneme::OW)], Phoneme::OW, "OW", PhoneClass::Vowel, true,
             570, 840, 2410, 350, 800, 2300, 0.19f, 1.0f);
        init(a[idx(Phoneme::AW)], Phoneme::AW, "AW", PhoneClass::Vowel, true,
             730, 1090, 2440, 440, 1020, 2240, 0.21f, 1.0f);
        init(a[idx(Phoneme::OY)], Phoneme::OY, "OY", PhoneClass::Vowel, true,
             570, 840, 2410, 390, 1990, 2550, 0.21f, 1.0f);
        vIY.diphthong = false;
        vAY.diphthong = true;
        a[idx(Phoneme::EY)].diphthong = true;
        a[idx(Phoneme::OW)].diphthong = true;
        a[idx(Phoneme::AW)].diphthong = true;
        a[idx(Phoneme::OY)].diphthong = true;

        // ---- stops ----
        {
            PhoneData& d = init(a[idx(Phoneme::P)], Phoneme::P, "P", PhoneClass::Stop, false,
                                250, 900, 2200, 250, 900, 2200, 0.080f, 0.0f);
            d.closure_frac = 0.55f; d.burst_gain = 1.00f; d.burst_center = 900.0f; d.burst_q = 0.70f;
            d.asp_gain = 0.50f; d.asp_center = 1900.0f; d.asp_q = 0.45f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::B)], Phoneme::B, "B", PhoneClass::Stop, true,
                                250, 900, 2200, 250, 900, 2200, 0.060f, 0.08f);
            d.closure_frac = 0.55f; d.burst_gain = 0.55f; d.burst_center = 900.0f; d.burst_q = 0.70f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::T)], Phoneme::T, "T", PhoneClass::Stop, false,
                                300, 1750, 2600, 300, 1750, 2600, 0.075f, 0.0f);
            d.closure_frac = 0.55f; d.burst_gain = 1.20f; d.burst_center = 3500.0f; d.burst_q = 0.80f;
            d.asp_gain = 0.55f; d.asp_center = 2000.0f; d.asp_q = 0.45f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::D)], Phoneme::D, "D", PhoneClass::Stop, true,
                                300, 1750, 2600, 300, 1750, 2600, 0.055f, 0.08f);
            d.closure_frac = 0.55f; d.burst_gain = 0.65f; d.burst_center = 3500.0f; d.burst_q = 0.80f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::K)], Phoneme::K, "K", PhoneClass::Stop, false,
                                300, 2000, 2300, 300, 2000, 2300, 0.080f, 0.0f);
            d.closure_frac = 0.55f; d.burst_gain = 1.10f; d.burst_center = 1900.0f; d.burst_q = 0.80f;
            d.asp_gain = 0.55f; d.asp_center = 1900.0f; d.asp_q = 0.45f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::G)], Phoneme::G, "G", PhoneClass::Stop, true,
                                300, 2000, 2300, 300, 2000, 2300, 0.060f, 0.08f);
            d.closure_frac = 0.55f; d.burst_gain = 0.60f; d.burst_center = 1900.0f; d.burst_q = 0.80f;
        }

        // ---- affricates ----
        {
            PhoneData& d = init(a[idx(Phoneme::CH)], Phoneme::CH, "CH", PhoneClass::Affricate, false,
                                330, 1800, 2400, 330, 1800, 2400, 0.100f, 0.0f);
            d.closure_frac = 0.45f; d.burst_gain = 0.35f; d.burst_center = 3200.0f; d.burst_q = 0.90f;
            d.fric_gain = 0.80f; d.fric_center = 3300.0f; d.fric_q = 1.80f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::JH)], Phoneme::JH, "JH", PhoneClass::Affricate, true,
                                330, 1800, 2400, 330, 1800, 2400, 0.085f, 0.10f);
            d.closure_frac = 0.45f; d.burst_gain = 0.20f; d.burst_center = 3200.0f; d.burst_q = 0.90f;
            d.fric_gain = 0.48f; d.fric_center = 3300.0f; d.fric_q = 1.80f;
        }

        // ---- fricatives ----
        {
            PhoneData& d = init(a[idx(Phoneme::F)], Phoneme::F, "F", PhoneClass::Fricative, false,
                                320, 1000, 2300, 320, 1000, 2300, 0.095f, 0.0f);
            d.fric_gain = 0.38f; d.fric_center = 5500.0f; d.fric_q = 0.55f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::V)], Phoneme::V, "V", PhoneClass::Fricative, true,
                                320, 1000, 2300, 320, 1000, 2300, 0.075f, 0.28f);
            d.fric_gain = 0.20f; d.fric_center = 5000.0f; d.fric_q = 0.55f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::TH)], Phoneme::TH, "TH", PhoneClass::Fricative, false,
                                320, 1400, 2400, 320, 1400, 2400, 0.095f, 0.0f);
            d.fric_gain = 0.30f; d.fric_center = 6000.0f; d.fric_q = 0.50f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::DH)], Phoneme::DH, "DH", PhoneClass::Fricative, true,
                                320, 1400, 2400, 320, 1400, 2400, 0.075f, 0.28f);
            d.fric_gain = 0.17f; d.fric_center = 6000.0f; d.fric_q = 0.50f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::S)], Phoneme::S, "S", PhoneClass::Fricative, false,
                                320, 1700, 2600, 320, 1700, 2600, 0.105f, 0.0f);
            d.fric_gain = 0.80f; d.fric_center = 6500.0f; d.fric_q = 2.00f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::Z)], Phoneme::Z, "Z", PhoneClass::Fricative, true,
                                320, 1700, 2600, 320, 1700, 2600, 0.085f, 0.30f);
            d.fric_gain = 0.45f; d.fric_center = 6500.0f; d.fric_q = 2.00f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::SH)], Phoneme::SH, "SH", PhoneClass::Fricative, false,
                                350, 1900, 2400, 350, 1900, 2400, 0.105f, 0.0f);
            d.fric_gain = 0.80f; d.fric_center = 3300.0f; d.fric_q = 1.80f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::ZH)], Phoneme::ZH, "ZH", PhoneClass::Fricative, true,
                                350, 1900, 2400, 350, 1900, 2400, 0.085f, 0.30f);
            d.fric_gain = 0.45f; d.fric_center = 3300.0f; d.fric_q = 1.80f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::HH)], Phoneme::HH, "HH", PhoneClass::Fricative, false,
                                500, 1500, 2500, 500, 1500, 2500, 0.075f, 0.0f);
            d.fric_gain = 0.55f; d.fric_center = 2200.0f; d.fric_q = 0.45f;
        }

        // ---- nasals: low F1 murmur, place-specific F2, plus a spectral zero ----
        {
            PhoneData& d = init(a[idx(Phoneme::M)], Phoneme::M, "M", PhoneClass::Nasal, true,
                                250, 1100, 2200, 250, 1100, 2200, 0.070f, 0.68f);
            d.nasal_zero = 1000.0f; d.nasal_depth = 0.0f; // notch disabled in v0: any audible notch hurt /n/ recognition
        }
        {
            PhoneData& d = init(a[idx(Phoneme::N)], Phoneme::N, "N", PhoneClass::Nasal, true,
                                250, 1600, 2600, 250, 1600, 2600, 0.068f, 0.68f);
            d.nasal_zero = 1800.0f; d.nasal_depth = 0.0f;
        }
        {
            PhoneData& d = init(a[idx(Phoneme::NG)], Phoneme::NG, "NG", PhoneClass::Nasal, true,
                                250, 2100, 2700, 250, 2100, 2700, 0.075f, 0.62f);
            d.nasal_zero = 2800.0f; d.nasal_depth = 0.0f;
        }

        // ---- liquids and glides ----
        init(a[idx(Phoneme::L)], Phoneme::L, "L", PhoneClass::Liquid, true,
             360, 1300, 2700, 360, 1300, 2700, 0.065f, 0.92f);
        init(a[idx(Phoneme::R)], Phoneme::R, "R", PhoneClass::Liquid, true,
             420, 1250, 1650, 420, 1250, 1650, 0.065f, 0.92f);
        init(a[idx(Phoneme::W)], Phoneme::W, "W", PhoneClass::Glide, true,
             300, 700, 2200, 300, 700, 2200, 0.060f, 0.92f);
        init(a[idx(Phoneme::Y)], Phoneme::Y, "Y", PhoneClass::Glide, true,
             280, 2250, 3000, 280, 2250, 3000, 0.060f, 0.92f);

        return a;
    }();
    return t;
}

} // namespace

const PhoneData& phoneData(Phoneme p) {
    return table()[static_cast<size_t>(p)];
}

PhoneData* phoneDataMutable(Phoneme p) {
    return &table()[static_cast<size_t>(p)];
}

bool parsePhoneme(const std::string& token, Phoneme& out, int& stress) {
    stress = 0;
    std::string base;
    base.reserve(token.size());
    for (char c : token) {
        if (std::isdigit(static_cast<unsigned char>(c))) {
            stress = c - '0';
        } else if (std::isalpha(static_cast<unsigned char>(c))) {
            base.push_back(static_cast<char>(std::toupper(static_cast<unsigned char>(c))));
        }
    }
    if (base == "SIL" || base.empty()) {
        out = Phoneme::SIL;
        return base == "SIL";
    }
    for (int i = 1; i < static_cast<int>(Phoneme::COUNT); ++i) {
        const PhoneData& d = phoneData(static_cast<Phoneme>(i));
        if (base == d.name) {
            out = static_cast<Phoneme>(i);
            return true;
        }
    }
    return false;
}

std::string phonemeName(Phoneme p) {
    return phoneData(p).name;
}

std::string phoneClassName(PhoneClass c) {
    switch (c) {
        case PhoneClass::Silence: return "silence";
        case PhoneClass::Vowel: return "vowel";
        case PhoneClass::Stop: return "stop";
        case PhoneClass::Affricate: return "affricate";
        case PhoneClass::Fricative: return "fricative";
        case PhoneClass::Nasal: return "nasal";
        case PhoneClass::Liquid: return "liquid";
        case PhoneClass::Glide: return "glide";
    }
    return "unknown";
}

} // namespace vox
