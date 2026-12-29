// ARPAbet phoneme inventory and articulatory/acoustic target data.
#pragma once

#include <cstdint>
#include <string>

namespace vox {

enum class Phoneme : int {
    SIL = 0,
    P, B, T, D, K, G, CH, JH,
    F, V, TH, DH, S, Z, SH, ZH, HH,
    M, N, NG,
    L, R, W, Y,
    IY, IH, EH, AE, AA, AO, UH, UW, AH, ER,
    AY, EY, OW, AW, OY,
    COUNT
};

enum class PhoneClass : uint8_t {
    Silence,
    Vowel,
    Stop,
    Affricate,
    Fricative,
    Nasal,
    Liquid,
    Glide
};

struct PhoneData {
    Phoneme id = Phoneme::SIL;
    const char* name = "SIL";
    PhoneClass cls = PhoneClass::Silence;
    bool voiced = false;
    bool vowel = false;
    bool diphthong = false;

    // First vowel target (Hz). For monophthongs also the only target.
    float f1a = 500.0f, f2a = 1500.0f, f3a = 2500.0f;
    // Second diphthong target (Hz). Equal to A for monophthongs.
    float f1b = 500.0f, f2b = 1500.0f, f3b = 2500.0f;

    // Typical spoken duration. In singing, vowels absorb the remaining time.
    float nominal_dur = 0.06f;

    // Voiced excitation gain while this phone is active.
    float voiced_gain = 1.0f;

    // Nasal consonants: antiformant (spectral zero) frequency and depth.
    // Zero means an oral phone; the synth applies a smooth time-varying notch.
    float nasal_zero = 0.0f;
    float nasal_depth = 0.0f;

    // Frication / aspiration noise for fricatives and HH.
    float fric_gain = 0.0f;
    float fric_center = 2500.0f;
    float fric_q = 1.0f;

    // Stops and affricates: fraction of the phone spent in closure.
    float closure_frac = 0.0f;
    // Release burst immediately after the closure.
    float burst_gain = 0.0f;
    float burst_center = 1800.0f;
    float burst_q = 0.8f;
    // Post-burst aspiration (voiceless stops); fraction of the rest of the phone.
    float asp_gain = 0.0f;
    float asp_center = 1900.0f;
    float asp_q = 0.5f;
};

const PhoneData& phoneData(Phoneme p);
PhoneData* phoneDataMutable(Phoneme p); // used only by tests

bool parsePhoneme(const std::string& token, Phoneme& out, int& stress);
std::string phonemeName(Phoneme p);
std::string phoneClassName(PhoneClass c);

inline bool isVowel(Phoneme p) { return phoneData(p).vowel; }
inline bool isVoiced(Phoneme p) { return phoneData(p).voiced; }

} // namespace vox
