#include "voxcore/lem_synth.h"
#include "voxcore/take_cache.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <limits>
#include <map>
#include <memory>
#include <numeric>
#include <sstream>
#include <thread>
#include <unordered_map>
#include <unordered_set>

#include "world/cheaptrick.h"
#include "world/d4c.h"
#include "world/dio.h"
#include "world/synthesis.h"

namespace vox {

namespace {

constexpr int kSR = 44100;
constexpr double kFrameMs = 5.0;
constexpr double kPi = 3.14159265358979323846;

double clampd(double x, double lo, double hi) { return x < lo ? lo : (x > hi ? hi : x); }
double smoothstep(double x) {
    x = clampd(x, 0.0, 1.0);
    return x * x * (3.0 - 2.0 * x);
}
double dbToLin(double db) { return std::pow(10.0, db / 20.0); }

const std::unordered_set<std::string>& vowelsSet() {
    static const std::unordered_set<std::string> s = {
        "aa", "ae", "ah", "ax", "er", "ih", "iy", "uh", "uw", "eh", "ao", "ow",
        "ay", "ey", "oy", "aw", "a", "i", "u", "e", "o"};
    return s;
}
const std::unordered_set<std::string>& plosiveSet() {
    static const std::unordered_set<std::string> s = {"p", "t", "k", "b", "d", "g"};
    return s;
}
const std::unordered_set<std::string>& affricateSet() {
    static const std::unordered_set<std::string> s = {"ch", "jh"};
    return s;
}
const std::unordered_set<std::string>& fricativeSet() {
    static const std::unordered_set<std::string> s = {"f", "s", "sh", "th", "hh", "v", "z", "dh", "zh"};
    return s;
}
const std::unordered_set<std::string>& sonorantSet() {
    static const std::unordered_set<std::string> s = {"m", "n", "ng", "l", "r", "w", "y"};
    return s;
}
const std::unordered_set<std::string>& voicedEnSet() {
    static const std::unordered_set<std::string> s = {
        "aa", "ae", "ah", "ax", "er", "ih", "iy", "uh", "uw", "eh", "ao", "ow", "ay",
        "ey", "oy", "aw", "b", "d", "g", "v", "dh", "z", "zh", "jh", "m", "n", "ng",
        "l", "r", "w", "y", "rr", "dx"};
    return s;
}
const std::unordered_set<std::string>& voicedJaSet() {
    static const std::unordered_set<std::string> s = {
        "a", "i", "u", "e", "o", "N", "nng", "mm", "r", "l", "w", "y", "m", "n",
        "ng", "v", "z", "j", "b", "d", "g"};
    return s;
}
const std::unordered_set<std::string>& consJaSet() {
    static const std::unordered_set<std::string> s = {
        "k", "s", "t", "n", "h", "m", "y", "r", "w", "g", "z", "d", "b", "p", "v",
        "f", "j", "ch", "sh", "ts", "q", "ng", "nng", "mm", "N", "l"};
    return s;
}

double phoneMinDur(const std::string& lab) {
    if (plosiveSet().count(lab)) return 0.050;
    if (affricateSet().count(lab)) return 0.065;
    if (fricativeSet().count(lab)) return 0.050;
    if (sonorantSet().count(lab)) return 0.040;
    return 0.025;
}

// ---------- accent transformation tables ----------
const std::vector<std::string>& vowelMap(const std::string& lab) {
    static const std::unordered_map<std::string, std::vector<std::string>> m = {
        {"aa", {"a"}}, {"ae", {"a"}}, {"ah", {"a"}}, {"ax", {"a"}}, {"er", {"a"}},
        {"ih", {"i"}}, {"iy", {"i"}}, {"uh", {"u"}}, {"uw", {"u"}}, {"eh", {"e"}},
        {"ao", {"o"}}, {"ow", {"o", "u"}}, {"ay", {"a", "i"}}, {"ey", {"e", "i"}},
        {"oy", {"o", "i"}}, {"aw", {"a", "u"}}};
    static const std::vector<std::string> empty;
    auto it = m.find(lab);
    return it == m.end() ? empty : it->second;
}

const std::unordered_map<std::string, std::string>& consMap() {
    static const std::unordered_map<std::string, std::string> m = {
        {"r", "r"}, {"l", "r"}, {"th", "s"}, {"dh", "z"}, {"v", "b"}, {"f", "f"},
        {"w", "w"}, {"y", "y"}, {"sh", "sh"}, {"ch", "ch"}, {"jh", "j"}, {"z", "z"},
        {"s", "s"}, {"t", "t"}, {"d", "d"}, {"k", "k"}, {"g", "g"}, {"p", "p"},
        {"b", "b"}, {"m", "m"}, {"n", "n"}, {"ng", "ng"}, {"hh", "h"}, {"h", "h"},
        {"zh", "j"}, {"dx", "r"}, {"q", "q"}, {"rr", "r"}};
    return m;
}

// ---------- WAV I/O ----------
double medianVec(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const size_t n = v.size();
    std::sort(v.begin(), v.end());
    if (n % 2 == 1) return v[n / 2];
    return 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

}  // namespace

// ---------- labels ----------
bool lemPhoneIsVowel(const std::string& s) { return vowelsSet().count(s) > 0; }
bool lemPhoneIsVoiced(int lang, const std::string& s) {
    const bool en = voicedEnSet().count(s) > 0;
    const bool ja = voicedJaSet().count(s) > 0;
    if (lang == 1) return ja;
    if (lang == 2) return en || ja;
    return en;
}

// ---------- target parsing ----------
bool parseLemTargetText(const std::string& text, LemTarget& out) {
    out = LemTarget{};
    std::istringstream ss(text);
    std::string line;
    while (std::getline(ss, line)) {
        std::istringstream ls(line);
        std::string tag;
        if (!(ls >> tag)) continue;
        if (tag == "NOTE") {
            LemNote n;
            if (!(ls >> n.start >> n.end >> n.midi)) continue;
            if (!(ls >> n.vowel)) n.vowel = 0.0;
            if (!(ls >> n.velocity)) n.velocity = 0.85;
            out.notes.push_back(n);
        } else if (tag == "PHONE") {
            LemPhone p;
            std::string lab;
            if (!(ls >> p.start >> p.end >> lab >> p.note >> p.word >> p.syllable)) continue;
            for (char& c : lab) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            p.label = lab;
            out.phones.push_back(p);
        } else if (tag == "WORD") {
            LemWord w;
            if (!(ls >> w.index >> w.start >> w.end)) continue;
            std::string rest, tok;
            while (ls >> tok) {
                if (!rest.empty()) rest += ' ';
                rest += tok;
            }
            w.text = rest;
            out.words.push_back(w);
        }
    }
    return !out.phones.empty();
}

bool parseLemTarget(const std::string& path, LemTarget& out, std::string* error) {
    std::ifstream f(path);
    if (!f) {
        if (error) *error = "cannot open target: " + path;
        return false;
    }
    std::ostringstream ss;
    ss << f.rdbuf();
    if (!parseLemTargetText(ss.str(), out)) {
        if (error) *error = "empty target: " + path;
        return false;
    }
    return true;
}

void applyLemPronOverrides(LemTarget& t) {
    std::unordered_map<int, std::string> wtext;
    auto strip = [](std::string s) {
        const char* punct = ".,!?";
        size_t a = 0, b = s.size();
        while (a < b && std::strchr(punct, s[a])) ++a;
        while (b > a && std::strchr(punct, s[b - 1])) --b;
        s = s.substr(a, b - a);
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    for (const auto& w : t.words) wtext[w.index] = strip(w.text);
    for (auto& p : t.phones) {
        auto it = wtext.find(p.word);
        if (it != wtext.end() && it->second == "tonight" && p.label == "ah") p.label = "uw";
    }
}

void accentTransform(const LemTarget& in, double accent, LemTarget& out) {
    out.notes = in.notes;
    out.words = in.words;
    out.phones.clear();
    std::map<int, std::vector<const LemPhone*>> byWord;
    for (const auto& p : in.phones) byWord[p.word].push_back(&p);
    const auto& cm = consMap();
    for (const auto& kv : byWord) {
        const int wi = kv.first;
        const auto& group = kv.second;
        bool doAcc = accent >= 0.999;
        if (accent < 0.999) {
            const double h = static_cast<double>((static_cast<uint64_t>(wi) * 2654435761ull) & 0xffffffffull) /
                             4294967296.0;
            doAcc = h < accent;
        }
        if (!doAcc) {
            for (const LemPhone* p : group) out.phones.push_back(*p);
            continue;
        }
        struct Mapped {
            std::string lab;
            double w;
            int note;
        };
        std::vector<Mapped> mapped;
        for (size_t gi = 0; gi < group.size(); ++gi) {
            const LemPhone* ph = group[gi];
            const std::string& lab = ph->label;
            const std::string prevLab = gi > 0 ? group[gi - 1]->label : std::string();
            const auto& vs = vowelMap(lab);
            if (!vs.empty()) {
                std::vector<std::string> seq = vs;
                if (lab == "ah" && (prevLab == "t" || prevLab == "d")) seq = {"o"};
                if (lab == "uw" && (prevLab == "t" || prevLab == "d")) seq = {"o"};
                for (size_t k = 0; k < seq.size(); ++k)
                    mapped.push_back({seq[k], k == 0 ? 1.0 : 0.75, ph->note});
            } else {
                // A Japanese mora is a short consonant plus a long vowel; a
                // large consonant share stretched 60 ms reclist consonants to
                // 3-4x, which turned into harsh buzzing after the air shelf.
                auto ci = cm.find(lab);
                if (ci != cm.end()) {
                    mapped.push_back({ci->second, 0.18, ph->note});
                } else if (vowelsSet().count(lab) && lab.size() == 1) {
                    mapped.push_back({lab, 1.0, ph->note});
                } else if (consJaSet().count(lab)) {
                    mapped.push_back({lab, 0.18, ph->note});
                }
            }
        }
        struct OutPhone {
            std::string lab;
            double w;
            int note;
            bool ep;
        };
        std::vector<OutPhone> withEp;
        for (size_t k = 0; k < mapped.size(); ++k) {
            withEp.push_back({mapped[k].lab, mapped[k].w, mapped[k].note, false});
            if (consJaSet().count(mapped[k].lab)) {
                // Epenthesis only inside consonant clusters ("stop" -> s u t a p).
                // A vowel after a word-final consonant lands at the very end of
                // the word slot, where it was squeezed into a 35-160 ms "o"/"u"
                // right after the word — heard as a hiccup, not as a mora.
                const bool hasNext = k + 1 < mapped.size();
                const std::string nxt = hasNext ? mapped[k + 1].lab : std::string();
                if (hasNext && consJaSet().count(nxt)) {
                    const std::string epv = (mapped[k].lab == "t" || mapped[k].lab == "d") ? "o" : "u";
                    withEp.push_back({epv, 0.45, mapped[k].note, true});
                }
            }
        }
        // Mapped phones keep the note id of their source English phone, so
        // lay them out per word-note run: distributing over the whole word
        // shifted a multi-note word like "to-night" or "run-ning" tens of ms
        // off the beat. Inside a run the mapped onset fills the original
        // onset window up to the vowel anchor and the rest fills from the
        // anchor to the run end, preserving the vowel's beat.
        struct NoteRun {
            int note;
            std::vector<OutPhone> items;
        };
        std::vector<NoteRun> runs;
        for (const auto& x : withEp) {
            if (!runs.empty() && runs.back().note == x.note) runs.back().items.push_back(x);
            else runs.push_back(NoteRun{x.note, {x}});
        }
        auto isJaVowel = [](const std::string& lab) {
            return lab == "a" || lab == "i" || lab == "u" || lab == "e" || lab == "o";
        };
        const double minEp = 0.090;
        for (auto& run : runs) {
            // Original English phones of this word in this note (time order).
            std::vector<const LemPhone*> orig;
            for (const LemPhone* ph : group)
                if (ph->note == run.note) orig.push_back(ph);
            if (orig.empty() || run.items.empty()) continue;
            double origMin = orig.front()->start, origMax = orig.front()->end;
            double anchor = origMin;
            for (const LemPhone* ph : orig) {
                origMin = std::min(origMin, ph->start);
                origMax = std::max(origMax, ph->end);
            }
            for (const LemPhone* ph : orig) {
                if (vowelsSet().count(ph->label)) {
                    anchor = ph->start;
                    break;
                }
            }
            const double window = std::max(0.0, anchor - origMin);
            const double dur = std::max(1e-6, origMax - origMin);
            // A cluster epenthetic vowel shorter than ~90 ms is dropped
            // instead of being articulated as a fragment.
            for (int iter = 0; iter < 4; ++iter) {
                double tw = 0.0;
                for (const auto& x : run.items) tw += x.w;
                std::vector<OutPhone> keep;
                keep.reserve(run.items.size());
                for (const auto& x : run.items)
                    if (!x.ep || dur * x.w / std::max(tw, 1e-9) >= minEp) keep.push_back(x);
                const bool dropped = keep.size() != run.items.size();
                run.items.swap(keep);
                if (!dropped) break;
            }
            if (run.items.empty()) continue;
            size_t k = 0;
            while (k < run.items.size() && !isJaVowel(run.items[k].lab)) ++k;
            auto emit = [&](const OutPhone& x, double t0, double d) {
                LemPhone p;
                p.start = t0;
                p.end = t0 + d;
                p.label = x.lab;
                p.note = run.note;
                p.word = wi;
                p.syllable = group.front()->syllable;
                out.phones.push_back(p);
            };
            double restStart = anchor;
            if (k > 0) {
                double onsetW = 0.0;
                for (size_t j = 0; j < k; ++j) onsetW += run.items[j].w;
                double onsetDur = 0.0;
                double t = anchor;
                if (window > 1e-9) {
                    onsetDur = window;
                    t = origMin;
                } else {
                    double totalW = 0.0;
                    for (const auto& x : run.items) totalW += x.w;
                    onsetDur = std::min(dur * onsetW / std::max(totalW, 1e-9), 0.45 * dur);
                    t = anchor;
                    restStart = anchor + onsetDur;
                }
                for (size_t j = 0; j < k; ++j) {
                    double d = onsetDur * run.items[j].w / std::max(onsetW, 1e-9);
                    if (j + 1 == k && window > 1e-9) d = std::max(0.0, anchor - t);
                    emit(run.items[j], t, d);
                    t += d;
                }
            }
            double restW = 0.0;
            for (size_t j = k; j < run.items.size(); ++j) restW += run.items[j].w;
            const double restSpan = std::max(0.0, origMax - restStart);
            double t = restStart;
            for (size_t j = k; j < run.items.size(); ++j) {
                double d = restSpan * run.items[j].w / std::max(restW, 1e-9);
                if (j + 1 == run.items.size()) d = std::max(0.0, origMax - t);
                emit(run.items[j], t, d);
                t += d;
            }
        }
    }
}

int defaultTranspose(const std::vector<LemNote>& notes, double refMidi) {
    double tot = 0.0, sum = 0.0;
    for (const auto& n : notes) {
        const double d = n.end - n.start;
        tot += d;
        sum += n.midi * d;
    }
    if (tot <= 1e-9) return 0;
    return static_cast<int>(std::llround(refMidi - sum / tot));
}

// ---------- costs ----------
double lemTargetCost(const UnitBank& bank, int lang, const UnitRec& u, const LemTarget& t,
                     int i, int j, const std::vector<int>& targetMidi,
                     const std::array<std::pair<double, double>, 8>& spans, const LemOptions& opt) {
    const int L = j - i;
    const double uDur = static_cast<double>(u.end) - u.start;
    double cost = 0.0;
    if (u.midi_first >= 0) cost += 0.85 * std::abs(static_cast<int>(u.midi_first) - targetMidi[i]);
    if (u.midi_last >= 0) cost += 0.35 * std::abs(static_cast<int>(u.midi_last) - targetMidi[j - 1]);
    const double tdur = t.phones[j - 1].end - t.phones[i].start;
    const double lr = std::log(std::max(uDur, 1e-3) / std::max(tdur, 1e-3));
    cost += lr > 0 ? 1.6 * lr * lr : 0.6 * lr * lr;
    for (int k = 0; k < L; ++k) {
        const double sd = spans[k].second - spans[k].first;
        const double td = t.phones[i + k].end - t.phones[i + k].start;
        if (td <= 0) continue;
        const double r = std::log(std::max(sd, 1e-3) / std::max(td, 1e-3));
        const bool isVowel = lemPhoneIsVowel(t.phones[i + k].label);
        const double w = isVowel ? 0.35 : 1.2;
        // consonants are penalised more for being stretched as well: a short
        // source fricative/stop stretched 3-4x turns into a buzz/fragment
        cost += w * (r > 0 ? 0.8 * r * r : (isVowel ? 0.2 : 0.6) * r * r);
    }
    const std::string prevLab = i > 0 ? t.phones[i - 1].label : std::string("SP");
    const std::string nextLab = j < static_cast<int>(t.phones.size()) ? t.phones[j].label : std::string("SP");
    if (bank.label(u.prev) != prevLab) cost += 0.75;
    if (bank.label(u.next) != nextLab) cost += 0.75;
    std::unordered_set<int> uniq;
    for (int k = i; k < j; ++k) uniq.insert(targetMidi[k]);
    cost += 0.35 * std::abs(static_cast<int>(u.n_notes) - static_cast<int>(uniq.size()));
    const double rms = u.rms;
    if (rms < 0.008) cost += 1.2;
    if (rms < 0.030) cost += 0.9 * std::max(0.0, std::log(0.030 / std::max(rms, 1e-4)));
    const double b1 = (u.spec_first[5] + u.spec_first[6] + u.spec_first[7]) / 3.0;
    const double b0 = (u.spec_first[1] + u.spec_first[2] + u.spec_first[3]) / 3.0;
    cost += opt.refWeight * std::abs((b1 - b0) - 1.5);
    cost -= 0.4 * (L - 1);
    (void)lang;
    return cost;
}

double lemConcatCost(const UnitBank& bank, int langA, const UnitRec& a, int langB, const UnitRec& b) {
    (void)bank; (void)langA; (void)langB;
    double spec = 0.0;
    for (int k = 0; k < 8; ++k) spec += std::abs(a.spec_last[k] - b.spec_first[k]);
    spec /= 8.0;
    double mf = 0.0;
    for (int k = 1; k < 12; ++k) {
        const double d = a.mfcc_last[k] - b.mfcc_first[k];
        mf += d * d;
    }
    const double mfcc = std::sqrt(mf / 11.0);
    const double fa = a.midi_last >= 0 ? a.midi_last : 0;
    const double fb = b.midi_first >= 0 ? b.midi_first : 0;
    const double f0 = std::abs(fa - fb);
    const double energy = std::abs(std::log((a.rms + 1e-4) / (b.rms + 1e-4)));
    const bool link = (a.next == b.phones[0]) && (b.prev == a.phones[a.n_phones - 1]);
    const double ctx = link ? 0.0 : 0.5;
    return 0.55 * spec + 0.03 * mfcc + 0.18 * f0 + 0.25 * energy + 0.35 * ctx + 0.55;
}

// ---------- Viterbi selection ----------
namespace {

struct Candidate {
    int j = 0;
    double cost = 0.0;
    int lang = 0;
    uint32_t unit = 0;
    std::array<std::pair<double, double>, 8> spans{};
    int nspan = 0;
};

struct State {
    double cost = 0.0;
    int i = 0, j = 0;
    int lang = 0;
    uint32_t unit = 0;
    std::array<std::pair<double, double>, 8> spans{};
    int prev = -1;
};

void fillSpans(const UnitRec& u, std::array<std::pair<double, double>, 8>& spans, int& nspan) {
    nspan = u.n_phones;
    double cum = u.start;
    for (int k = 0; k < u.n_phones && k < 8; ++k) {
        spans[k] = {cum, cum + u.rel_dur[k]};
        cum += u.rel_dur[k];
    }
}

bool isGap(const LemPhone& a, const LemPhone& b) { return (b.start - a.end) > 0.02; }

}  // namespace

bool selectLemUnits(const UnitBank& bank, const LemTarget& target, int transpose,
                    const LemOptions& opt, int bankSel, std::vector<LemSelection>& path,
                    std::string* error, const TakeAnalysisCache* cache) {
    const auto& t = target;
    const int M = static_cast<int>(t.phones.size());
    path.clear();
    if (M == 0) {
        if (error) *error = "empty target";
        return false;
    }
    const int maxLen = std::max(1, std::min(8, opt.maxLen));
    std::vector<int> tMidi(M);
    for (int k = 0; k < M; ++k) tMidi[k] = t.notes[t.phones[k].note].midi + transpose;

    std::vector<std::vector<int>> labelIds(M);
    for (int k = 0; k < M; ++k) labelIds[k].resize(8, 255);
    auto langList = [&]() {
        std::vector<int> ls;
        if (bankSel == 0) ls = {0};
        else if (bankSel == 1) ls = {1};
        else ls = {0, 1};
        return ls;
    }();

    auto findUnits = [&](const uint8_t* ids, int len, std::vector<std::pair<int, uint32_t>>& out) {
        out.clear();
        for (int l : langList) {
            const auto* v = bank.find(l, ids, len);
            if (!v) continue;
            for (uint32_t idx : *v) out.push_back({l, idx});
        }
    };

    auto firstIds = [&](int i) {
        std::array<uint8_t, 8> seq{};
        for (int k = 0; k < 8 && i + k < M; ++k) {
            const int id = bank.labelId(t.phones[i + k].label);
            seq[k] = static_cast<uint8_t>(id >= 0 && id < 255 ? id : 255);
        }
        return seq;
    };

    auto anyPrevSP = [&](int firstId) {
        if (firstId < 0 || firstId > 255) return false;
        const uint8_t id = static_cast<uint8_t>(firstId);
        for (int l : langList) {
            const auto* v = bank.find(l, &id, 1);
            if (!v) continue;
            for (uint32_t idx : *v)
                if (bank.units(l)[idx].prev == bank.spId()) return true;
        }
        return false;
    };
    auto anyNextSP = [&](int lastId) {
        if (lastId < 0 || lastId > 255) return false;
        const uint8_t id = static_cast<uint8_t>(lastId);
        for (int l : langList) {
            const auto* v = bank.find(l, &id, 1);
            if (!v) continue;
            for (uint32_t idx : *v)
                if (bank.units(l)[idx].next == bank.spId()) return true;
        }
        return false;
    };

    std::vector<std::vector<Candidate>> cands(M);
    std::vector<std::pair<int, uint32_t>> found;
    for (int i = 0; i < M; ++i) {
        const bool pstart = (i == 0) || isGap(t.phones[i - 1], t.phones[i]);
        const bool firstSonorantOrVowel =
            sonorantSet().count(t.phones[i].label) || vowelsSet().count(t.phones[i].label);
        const auto seq = firstIds(i);
        const int firstId = seq[0] == 255 ? -1 : seq[0];
        const bool haveClean = pstart && firstSonorantOrVowel && anyPrevSP(firstId);
        for (int L = 1; L <= maxLen; ++L) {
            const int j = i + L;
            if (j > M) break;
            if (L > 1 && isGap(t.phones[j - 2], t.phones[j - 1])) break;
            bool hasUnknown = false;
            for (int k = 0; k < L; ++k)
                if (seq[k] == 255) hasUnknown = true;
            if (hasUnknown) continue;
            findUnits(seq.data(), L, found);
            if (found.empty()) continue;
            const bool wordOnset = (i > 0) || t.wordStart;
            if (pstart && haveClean && wordOnset) {
                std::vector<std::pair<int, uint32_t>> clean;
                for (auto& fl : found)
                    if (bank.units(fl.first)[fl.second].prev == bank.spId()) clean.push_back(fl);
                // Prefer a clean phrase-initial unit. Consonants must keep the
                // strict clean onset (the "r ay" -> clean "r" test). For a
                // phrase-initial vowel, fall back to the other candidates when
                // no clean one exists: dropping the span forced a split such as
                // "on" -> lone "aa" (from an "aa rr" rhotic context) + separate
                // "n", which made "on" sound like "or". A whole "aa+n" unit
                // keeps the vowel and its nasal coda together and natural.
                if (!clean.empty()) found.swap(clean);
                else if (!lemPhoneIsVowel(t.phones[i].label)) continue;
            }
            const bool pend = (j == M) || isGap(t.phones[j - 1], t.phones[j]);
            if (pend) {
                const int lastId = seq[L - 1];
                if (anyNextSP(lastId)) {
                    std::vector<std::pair<int, uint32_t>> clean;
                    for (auto& fl : found)
                        if (bank.units(fl.first)[fl.second].next == bank.spId()) clean.push_back(fl);
                    if (!clean.empty()) found.swap(clean);
                }
            }
            std::vector<Candidate> scored;
            scored.reserve(found.size());
            for (const auto& fl : found) {
                const UnitRec& u = bank.units(fl.first)[fl.second];
                Candidate c;
                c.j = j;
                c.lang = fl.first;
                c.unit = fl.second;
                fillSpans(u, c.spans, c.nspan);
                c.cost = lemTargetCost(bank, fl.first, u, t, i, j, tMidi, c.spans, opt);
                if (cache && opt.cachedTakeBonus > 0.0 && !cache->contains(u.take))
                    c.cost += opt.cachedTakeBonus;
                scored.push_back(c);
            }
            std::stable_sort(scored.begin(), scored.end(), [](const Candidate& a, const Candidate& b) {
                return a.cost < b.cost;
            });
            const int keep = std::max(1, std::min<int>(opt.topK, static_cast<int>(scored.size())));
            for (int k = 0; k < keep; ++k) cands[static_cast<size_t>(i)].push_back(scored[static_cast<size_t>(k)]);
        }
    }

    std::vector<State> arena;
    std::vector<std::vector<int>> dpEnd(M + 1);
    for (int i = 0; i < M; ++i) {
        if (i > 0 && dpEnd[static_cast<size_t>(i)].empty()) continue;
        for (const auto& c : cands[static_cast<size_t>(i)]) {
            const UnitRec& cu = bank.units(c.lang)[c.unit];
            State st;
            st.i = i;
            st.j = c.j;
            st.lang = c.lang;
            st.unit = c.unit;
            st.spans = c.spans;
            if (i == 0) {
                st.cost = c.cost;
                st.prev = -1;
            } else {
                double bestCost = std::numeric_limits<double>::infinity();
                int bestIdx = -1;
                for (int psIdx : dpEnd[static_cast<size_t>(i)]) {
                    const State& ps = arena[static_cast<size_t>(psIdx)];
                    const UnitRec& pu = bank.units(ps.lang)[ps.unit];
                    const double tot = ps.cost + c.cost + lemConcatCost(bank, ps.lang, pu, c.lang, cu);
                    if (tot < bestCost) {
                        bestCost = tot;
                        bestIdx = psIdx;
                    }
                }
                if (bestIdx < 0) continue;
                st.cost = bestCost;
                st.prev = bestIdx;
            }
            const int idx = static_cast<int>(arena.size());
            arena.push_back(st);
            dpEnd[static_cast<size_t>(c.j)].push_back(idx);
        }
        auto& list = dpEnd[static_cast<size_t>(i)];
        if (static_cast<int>(list.size()) > opt.prune) {
            std::stable_sort(list.begin(), list.end(), [&](int a, int b) {
                return arena[static_cast<size_t>(a)].cost < arena[static_cast<size_t>(b)].cost;
            });
            list.resize(static_cast<size_t>(opt.prune));
        }
    }
    if (dpEnd[static_cast<size_t>(M)].empty()) {
        if (error) *error = "no unit-selection path";
        return false;
    }
    auto bestList = dpEnd[static_cast<size_t>(M)];
    std::stable_sort(bestList.begin(), bestList.end(), [&](int a, int b) {
        return arena[static_cast<size_t>(a)].cost < arena[static_cast<size_t>(b)].cost;
    });
    int cur = bestList.front();
    while (cur >= 0) {
        const State& st = arena[static_cast<size_t>(cur)];
        LemSelection s;
        s.i = st.i;
        s.j = st.j;
        s.unit = st.unit;
        s.lang = st.lang;
        s.spans = st.spans;
        path.push_back(s);
        cur = st.prev;
    }
    std::reverse(path.begin(), path.end());
    return true;
}

// ---------- EQ ----------
namespace {
struct Biquad {
    double b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0;
};

void applyBiquad(std::vector<double>& y, const Biquad& q) {
    double z1 = 0.0, z2 = 0.0;
    for (double& x : y) {
        const double in = x;
        const double out = q.b0 * in + z1;
        z1 = q.b1 * in - q.a1 * out + z2;
        z2 = q.b2 * in - q.a2 * out;
        x = out;
    }
}

Biquad makeHighpass(double sr, double f, double q) {
    const double w0 = 2.0 * kPi * f / sr;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double c = std::cos(w0);
    const double a0 = 1.0 + alpha;
    Biquad b;
    b.b0 = ((1.0 + c) / 2.0) / a0;
    b.b1 = (-(1.0 + c)) / a0;
    b.b2 = ((1.0 + c) / 2.0) / a0;
    b.a1 = (-2.0 * c) / a0;
    b.a2 = (1.0 - alpha) / a0;
    return b;
}

Biquad makePeaking(double sr, double f, double q, double gainDb) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * f / sr;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double c = std::cos(w0);
    const double b0 = 1 + alpha * A, b1 = -2 * c, b2 = 1 - alpha * A;
    const double a0 = 1 + alpha / A, a1 = -2 * c, a2 = 1 - alpha / A;
    return Biquad{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}

Biquad makeHighShelf(double sr, double f, double gainDb, double q) {
    const double A = std::pow(10.0, gainDb / 40.0);
    const double w0 = 2.0 * kPi * f / sr;
    const double alpha = std::sin(w0) / (2.0 * q);
    const double c = std::cos(w0);
    const double s = 2.0 * std::sqrt(A) * alpha;
    const double b0 = A * ((A + 1) + (A - 1) * c + s);
    const double b1 = -2 * A * ((A - 1) + (A + 1) * c);
    const double b2 = A * ((A + 1) + (A - 1) * c - s);
    const double a0 = (A + 1) - (A - 1) * c + s;
    const double a1 = 2 * ((A - 1) - (A + 1) * c);
    const double a2 = (A + 1) - (A - 1) * c - s;
    return Biquad{b0 / a0, b1 / a0, b2 / a0, a1 / a0, a2 / a0};
}
}  // namespace

void lemApplyRefEQ(std::vector<double>& y, int sr) {
    // Dry calibration to the reference LTAS (no reverb, no compressor, no delay):
    // HP 160 Hz, -3.5 dB @450 Hz, +2.5 dB @1.8 kHz, -2.5 dB @3.5 kHz,
    // +22 dB high shelf @6.5 kHz.
    applyBiquad(y, makeHighpass(sr, 160.0, 0.70710678));
    applyBiquad(y, makePeaking(sr, 450.0, 0.8, -3.5));
    applyBiquad(y, makePeaking(sr, 1800.0, 0.7, 2.5));
    applyBiquad(y, makePeaking(sr, 3500.0, 0.8, -2.5));
    applyBiquad(y, makeHighShelf(sr, 6500.0, 22.0, 0.70710678));
}

// ---------- performance f0 ----------
std::vector<double> buildLemF0(const LemTarget& t, int transpose, int voicedLang, int nFrames,
                               const LemOptions& opt) {
    // F0 locked to the note grid, phrase-aware:
    //  - inside a legato run the melody changes on note.start; an anticipated
    //    onset consonant of the next note stays in the previous note's pitch
    //    region and the pitch glides from the beat over opt.glideMs;
    //  - after a rest (phrase start) the anticipated onset already sings the
    //    new note's pitch, without gliding from the previous phrase;
    //  - vibrato phase and micro-intonation are functions of absolute time and
    //    vibrato depth fades out at the note end, so note boundaries never
    //    step the pitch.
    std::vector<double> f0(static_cast<size_t>(nFrames), 0.0);
    const int N = static_cast<int>(t.notes.size());
    if (N == 0) return f0;
    std::vector<double> starts(static_cast<size_t>(N)), ends(static_cast<size_t>(N)),
        durs(static_cast<size_t>(N)), pitches(static_cast<size_t>(N)), region(static_cast<size_t>(N));
    std::vector<char> phraseStart(static_cast<size_t>(N), 0);
    for (int ni = 0; ni < N; ++ni) {
        const LemNote& n = t.notes[static_cast<size_t>(ni)];
        starts[static_cast<size_t>(ni)] = n.start;
        ends[static_cast<size_t>(ni)] = n.end;
        durs[static_cast<size_t>(ni)] = n.end - n.start;
        pitches[static_cast<size_t>(ni)] =
            440.0 * std::pow(2.0, (n.midi + transpose - 69) / 12.0);
        region[static_cast<size_t>(ni)] = n.start;
        phraseStart[static_cast<size_t>(ni)] =
            (ni == 0) || (n.start - t.notes[static_cast<size_t>(ni - 1)].end > 0.020);
    }
    // A phrase-start note's anticipated onset in the rest belongs to the new
    // phrase: its pitch region starts at its earliest phone.
    for (const auto& ph : t.phones) {
        const int nid = ph.note;
        if (nid >= 0 && nid < N && phraseStart[static_cast<size_t>(nid)])
            region[static_cast<size_t>(nid)] = std::min(region[static_cast<size_t>(nid)], ph.start);
    }
    for (int ni = 1; ni < N; ++ni)
        region[static_cast<size_t>(ni)] = std::max(region[static_cast<size_t>(ni)], region[static_cast<size_t>(ni - 1)]);

    const double glide = std::max(0.0, opt.glideMs) / 1000.0;
    const double vibRate = std::max(0.0, opt.vibratoRateHz);
    const double vibDepth = opt.vibratoDepthCents;
    const double vibDelay = opt.vibratoDelayS;
    const double vibRamp = std::max(1e-6, opt.vibratoRampS);
    const double vibFade = std::max(1e-6, opt.vibratoFadeS);
    const double microScale = opt.microCents / 3.0;
    const auto& tph = t.phones;
    for (size_t k = 0; k < tph.size(); ++k) {
        const LemPhone& ph = tph[k];
        const double a = ph.start, b = ph.end;
        if (b <= a) continue;
        const int fLo = static_cast<int>(std::ceil(a * 1000.0 / kFrameMs - 1e-9));
        const int fHi = static_cast<int>(std::ceil(b * 1000.0 / kFrameMs - 1e-9));
        const bool voiced = lemPhoneIsVoiced(voicedLang, ph.label);
        if (!voiced) {
            for (int f = std::max(0, fLo); f < std::min(nFrames, fHi); ++f) f0[static_cast<size_t>(f)] = 0.0;
            continue;
        }
        for (int fi = std::max(0, fLo); fi < std::min(nFrames, fHi); ++fi) {
            const double tt = fi * kFrameMs / 1000.0;
            if (tt < a - 1e-9 || tt >= b - 1e-9) continue;
            // Last note whose pitch region has started by tt.
            int ni = static_cast<int>(
                std::upper_bound(region.begin(), region.end(), tt + 1e-9) - region.begin()) - 1;
            if (ni < 0) ni = 0;
            if (ni >= N) ni = N - 1;
            const double f = pitches[static_cast<size_t>(ni)];
            double base = f;
            if (ni > 0 && !phraseStart[static_cast<size_t>(ni)] && tt >= starts[static_cast<size_t>(ni)] - 1e-9) {
                const double prevF = pitches[static_cast<size_t>(ni - 1)];
                if (std::abs(prevF - f) > 1e-6) {
                    const double g = glide > 1e-9
                        ? smoothstep((tt - starts[static_cast<size_t>(ni)]) / glide)
                        : 1.0;
                    base = prevF + (f - prevF) * g;
                }
            }
            double cents = 0.0;
            if (opt.perf) {
                const double ndur = durs[static_cast<size_t>(ni)];
                const double tNote = tt - starts[static_cast<size_t>(ni)];
                double env = 0.0;
                if (ndur > opt.vibratoMinNoteS) {
                    const double envIn = smoothstep((tNote - vibDelay) / vibRamp);
                    const double envOut = 1.0 - smoothstep((tt - (starts[static_cast<size_t>(ni)] + ndur - vibFade)) / vibFade);
                    env = envIn * envOut;
                }
                cents += vibDepth * env * std::sin(2.0 * kPi * vibRate * tt);
                cents += microScale * (3.0 * std::sin(2.0 * kPi * 0.37 * tt + 0.7) +
                                       1.5 * std::sin(2.0 * kPi * 0.83 * tt + 1.1));
            }
            f0[static_cast<size_t>(fi)] = base * std::pow(2.0, cents / 1200.0);
        }
    }
    return f0;
}

namespace {

// Render-target frame -> source time mapping for one selected unit (phone aligned).
void mapUnitFrames(const LemSelection& sel, const LemTarget& t, int nFrames, bool protect,
                   std::vector<int>& fidx, std::vector<double>& srcT) {
    const int i = sel.i, j = sel.j;
    const int L = j - i;
    const double t0 = t.phones[static_cast<size_t>(i)].start;
    const double t1 = t.phones[static_cast<size_t>(j - 1)].end;
    const double tdur = t1 - t0;
    std::vector<double> tb(static_cast<size_t>(L + 1), 0.0);
    std::vector<double> srcA(static_cast<size_t>(L)), srcD(static_cast<size_t>(L));
    for (int k = 0; k < L; ++k) {
        srcA[static_cast<size_t>(k)] = sel.spans[static_cast<size_t>(k)].first;
        srcD[static_cast<size_t>(k)] = sel.spans[static_cast<size_t>(k)].second - sel.spans[static_cast<size_t>(k)].first;
    }
    if (protect && tdur > 1e-9) {
        std::vector<double> tk(static_cast<size_t>(L));
        for (int k = 0; k < L; ++k)
            tk[static_cast<size_t>(k)] = t.phones[static_cast<size_t>(i + k)].end - t.phones[static_cast<size_t>(i + k)].start;
        std::vector<double> rt(static_cast<size_t>(L), 0.0);
        for (int k = 0; k < L; ++k) {
            const std::string& lab = t.phones[static_cast<size_t>(i + k)].label;
            if (lemPhoneIsVowel(lab)) {
                rt[static_cast<size_t>(k)] = std::max(tk[static_cast<size_t>(k)], 0.020);
            } else {
                const double floor = std::min({phoneMinDur(lab), 0.8 * srcD[static_cast<size_t>(k)],
                                               tk[static_cast<size_t>(k)] + 0.025});
                rt[static_cast<size_t>(k)] = std::max(tk[static_cast<size_t>(k)], floor);
            }
        }
        double total = 0.0;
        for (double x : rt) total += x;
        if (total > tdur) {
            double over = total - tdur;
            double spare = 0.0;
            for (int k = 0; k < L; ++k)
                if (lemPhoneIsVowel(t.phones[static_cast<size_t>(i + k)].label))
                    spare += std::max(0.0, rt[static_cast<size_t>(k)] - 0.025);
            if (spare > 0.0) {
                const double take = std::min(over, spare);
                for (int k = 0; k < L; ++k)
                    if (lemPhoneIsVowel(t.phones[static_cast<size_t>(i + k)].label))
                        rt[static_cast<size_t>(k)] -= take * (std::max(0.0, rt[static_cast<size_t>(k)] - 0.025) / spare);
                over = total - tdur - take;
            }
            total = 0.0;
            for (double x : rt) total += x;
            if (total > tdur + 1e-9) {
                for (double& x : rt) x *= tdur / total;
            }
        }
        tb[0] = t0;
        for (int k = 0; k < L; ++k) tb[static_cast<size_t>(k + 1)] = tb[static_cast<size_t>(k)] + rt[static_cast<size_t>(k)];
        const double scale = tdur / std::max(tb[static_cast<size_t>(L)] - t0, 1e-9);
        for (int k = 0; k <= L; ++k) tb[static_cast<size_t>(k)] = t0 + (tb[static_cast<size_t>(k)] - t0) * scale;
    } else {
        for (int k = 0; k < L; ++k) tb[static_cast<size_t>(k)] = t.phones[static_cast<size_t>(i + k)].start;
        tb[static_cast<size_t>(L)] = t1;
    }
    fidx.clear();
    srcT.clear();
    const int fLo = static_cast<int>(std::floor(t0 * 1000.0 / kFrameMs - 1e-9));
    const int fHi = static_cast<int>(std::ceil(t1 * 1000.0 / kFrameMs));
    for (int f = std::max(0, fLo); f < std::min(nFrames, fHi); ++f) {
        const double tt = f * kFrameMs / 1000.0;
        if (tt < t0 - 1e-9 || tt >= t1 - 1e-9) continue;
        int k = 0;
        while (k < L - 1 && tt >= tb[static_cast<size_t>(k + 1)] - 1e-9) ++k;
        if (tt < tb[static_cast<size_t>(k)] - 1e-9 || tt > tb[static_cast<size_t>(k + 1)] + 1e-9) continue;
        const double r = clampd((tt - tb[static_cast<size_t>(k)]) /
                                    std::max(tb[static_cast<size_t>(k + 1)] - tb[static_cast<size_t>(k)], 1e-6),
                                0.0, 1.0);
        fidx.push_back(f);
        srcT.push_back(srcA[static_cast<size_t>(k)] + r * srcD[static_cast<size_t>(k)]);
    }
}

}  // namespace

// ---------- full render ----------
namespace {
struct LemResolved {
    LemTarget target;
    std::vector<LemSelection> path;
    int transpose = 0;
    int bankSel = 0;
    int voicedLang = 0;
};

bool resolveLem(const UnitBank& bank, const LemTarget& targetIn, const LemOptions& opt,
                const TakeAnalysisCache* cache, LemResolved& out, std::string* error) {
    const double acc = clampd(opt.accent, 0.0, 1.0);
    LemTarget base = targetIn;
    applyLemPronOverrides(base);
    if (acc >= 0.999) {
        accentTransform(base, 1.0, out.target);
        out.bankSel = 1;
        out.voicedLang = 1;
    } else if (acc <= 0.001) {
        out.target = base;
        out.bankSel = 0;
        out.voicedLang = 0;
    } else {
        accentTransform(base, acc, out.target);
        out.bankSel = 2;
        out.voicedLang = 2;
    }
    out.transpose = opt.autoTranspose ? defaultTranspose(out.target.notes, opt.refMidi) : opt.transpose;
    out.path.clear();
    if (!selectLemUnits(bank, out.target, out.transpose, opt, out.bankSel, out.path, error, cache))
        return false;
    if (out.target.phones.empty()) {
        if (error) *error = "empty target phones";
        return false;
    }
    return true;
}

// Fetch/prepare a unique set of takes. Analysis is CPU-heavy and independent
// per take, so missing takes are analyzed in parallel on a bounded pool. The
// cache itself is single-flight, so overlapping requests from the live worker
// and the prewarm thread share one analysis instead of duplicating WORK.
bool prepareTakeJobs(const std::vector<std::pair<uint32_t, std::string>>& jobs,
                     TakeAnalysisCache& cache, bool computeIfMissing, std::string* error,
                     const std::function<bool()>* pause = nullptr, bool* complete = nullptr,
                     unsigned maxThreads = 8) {
    if (complete) *complete = true;
    if (jobs.empty()) return true;
    if (!computeIfMissing) {
        std::string e;
        for (const auto& j : jobs) {
            if (!cache.get(j.first, j.second, false, &e)) {
                if (error) *error = e;
                return false;
            }
        }
        return true;
    }
    std::vector<std::pair<uint32_t, std::string>> missing;
    missing.reserve(jobs.size());
    for (const auto& j : jobs)
        if (!cache.contains(j.first)) missing.push_back(j);
    if (missing.empty()) return true;

    unsigned hw = std::thread::hardware_concurrency();
    if (hw == 0) hw = 1;
    // Leave one core free for the audio/worker side when possible.
    const unsigned budget = hw > 1 ? hw - 1 : 1;
    const unsigned cap = std::max(1u, std::min<unsigned>(budget, maxThreads));
    const unsigned nThreads = std::max(1u, std::min<unsigned>(cap, static_cast<unsigned>(missing.size())));
    std::atomic<size_t> next{0};
    std::atomic<bool> failed{false};
    std::atomic<bool> paused{false};
    std::mutex errMu;
    std::string firstError;
    auto worker = [&]() {
        while (!failed.load(std::memory_order_relaxed)) {
            if (pause && (*pause)()) {
                paused.store(true, std::memory_order_relaxed);
                break;
            }
            const size_t i = next.fetch_add(1);
            if (i >= missing.size()) break;
            std::string e;
            if (!cache.get(missing[i].first, missing[i].second, true, &e)) {
                std::lock_guard<std::mutex> lock(errMu);
                if (!failed.exchange(true)) firstError = e;
            }
        }
    };
    std::vector<std::thread> pool;
    pool.reserve(nThreads > 1 ? nThreads - 1 : 0);
    for (unsigned t = 1; t < nThreads; ++t) pool.emplace_back(worker);
    worker();
    for (auto& th : pool) th.join();
    if (failed.load()) {
        if (error) *error = firstError.empty() ? "take analysis failed" : firstError;
        return false;
    }
    if (paused.load(std::memory_order_relaxed) && complete) *complete = false;
    return true;
}
}  // namespace

bool prepareLem(const UnitBank& bank, const std::string& audioDir, const LemTarget& targetIn,
                const LemOptions& opt, TakeAnalysisCache& cache, std::string* error) {
    LemResolved res;
    if (!resolveLem(bank, targetIn, opt, &cache, res, error)) return false;
    // Unique takes selected for this phrase. Analysis is CPU-heavy and
    // independent per take, so warm them in parallel on a bounded pool.
    std::vector<std::pair<uint32_t, std::string>> jobs;
    std::unordered_map<uint32_t, bool> seen;
    for (const LemSelection& s : res.path) {
        const UnitRec& u = bank.units(s.lang)[s.unit];
        if (seen.count(u.take)) continue;
        seen[u.take] = true;
        jobs.emplace_back(u.take, audioDir + "/" + bank.takes()[u.take]);
    }
    return prepareTakeJobs(jobs, cache, true, error);
}

bool prepareLemTargets(const UnitBank& bank, const std::string& audioDir,
                       const std::vector<LemTarget>& targets, const LemOptions& opt,
                       TakeAnalysisCache& cache, std::string* error,
                       const std::function<bool()>* pause, bool* complete, unsigned maxThreads) {
    std::vector<std::pair<uint32_t, std::string>> jobs;
    std::unordered_set<uint32_t> seen;
    for (const auto& target : targets) {
        LemResolved res;
        if (!resolveLem(bank, target, opt, &cache, res, error)) return false;
        for (const LemSelection& s : res.path) {
            const UnitRec& u = bank.units(s.lang)[s.unit];
            if (!seen.insert(u.take).second) continue;
            jobs.emplace_back(u.take, audioDir + "/" + bank.takes()[u.take]);
        }
    }
    return prepareTakeJobs(jobs, cache, true, error, pause, complete, maxThreads);
}

// Source takes render many consonants 15-30 dB below the vowel, and the
// phrase-level RMS normalisation keeps that balance, so quiet onsets and
// codas (voiceless stops, fricatives, "dh", ...) can become almost inaudible
// in a mix. Lift every consonant to a natural floor relative to the vowel of
// its own syllable (never attenuating consonants that are already strong).
// Done in the synth core so offline rendering, full live notes and the live
// wavetable/coda release all share the same balance.
void liftConsonants(const LemTarget& t, std::vector<float>& out, int SR) {
    if (out.empty() || t.phones.size() < 2) return;
    const int n = static_cast<int>(t.phones.size());
    const int N = static_cast<int>(out.size());
    auto sampleAt = [&](double sec) {
        return std::max(0, std::min(N, static_cast<int>(std::llround(sec * SR))));
    };
    auto rmsRange = [&](int a, int b) {
        if (b <= a) return 0.0;
        double e = 0.0;
        for (int i = a; i < b; ++i) e += static_cast<double>(out[static_cast<size_t>(i)]) *
                                        static_cast<double>(out[static_cast<size_t>(i)]);
        return std::sqrt(e / static_cast<double>(b - a));
    };
    constexpr double kConsFloorRatio = 0.55;  // about -5 dB RMS relative to the vowel
    // Voiced stops (b d g jh) carry a strong low-frequency burst; lifting them
    // to the voiceless floor makes them dominate a nasal and sound like t/k/p
    // ("and" -> "at"). Keep them clearly audible but softer (~ -10.5 dB).
    constexpr double kVoicedStopFloorRatio = 0.30;
    constexpr double kMaxConsGain = 16.0;     // up to +24 dB for very quiet plosives
    const int rampIn = std::max(1, static_cast<int>(0.004 * SR));
    const int lead = static_cast<int>(0.002 * SR);
    for (int pi = 0; pi < n; ++pi) {
        const LemPhone& cp = t.phones[static_cast<size_t>(pi)];
        if (lemPhoneIsVowel(cp.label)) continue;
        // Vowel reference: the nearest vowel of the same syllable/word/note.
        int vi = -1;
        for (int d = 1; d < n && vi < 0; ++d) {
            for (int sgn : {-1, 1}) {
                const int k = pi + sgn * d;
                if (k < 0 || k >= n) continue;
                const LemPhone& vp = t.phones[static_cast<size_t>(k)];
                if (lemPhoneIsVowel(vp.label) && vp.syllable == cp.syllable &&
                    vp.word == cp.word && vp.note == cp.note) {
                    vi = k;
                    break;
                }
            }
        }
        if (vi < 0) continue;
        const LemPhone& vp = t.phones[static_cast<size_t>(vi)];
        const double vr = rmsRange(sampleAt(vp.start), sampleAt(vp.end));
        if (vr < 1e-5) continue;
        const int ca = sampleAt(cp.start);
        const int cb = sampleAt(cp.end);
        const double cr = rmsRange(ca, cb);
        if (cr < 1e-6) continue;
        const bool voicedStop = cp.label == "b" || cp.label == "d" ||
                                cp.label == "g" || cp.label == "jh";
        // Onsets need less lift than codas: raw phrase-initial stops are quiet
        // because of the lack of a preceding vowel, but pushing them to the
        // coda floor creates a huge plosive burst (e.g. k in "broken" peaked
        // at the vowel level and sounded like "th"). Keep onsets at the voiced
        // stop floor (~ -10.5 dB); codas keep the stronger floor.
        const double floorRatio = (pi < vi || voicedStop) ? kVoicedStopFloorRatio : kConsFloorRatio;
        const double gain = std::max(1.0, std::min(kMaxConsGain, floorRatio * vr / cr));
        if (gain <= 1.001) continue;
        const bool atStart = ca <= 0;
        const int rampFrom = atStart ? 0 : std::max(0, ca - lead);
        for (int i = rampFrom; i < cb && i < N; ++i) {
            double g = gain;
            if (!atStart && i < rampFrom + rampIn) {
                const double x = static_cast<double>(i - rampFrom + 1) / static_cast<double>(rampIn);
                g = 1.0 + (gain - 1.0) * (x * x * (3.0 - 2.0 * x));
            }
            double v = static_cast<double>(out[static_cast<size_t>(i)]) * g;
            if (v > 0.97) v = 0.97;
            else if (v < -0.97) v = -0.97;
            out[static_cast<size_t>(i)] = static_cast<float>(v);
        }
    }
}

bool renderLem(const UnitBank& bank, const std::string& audioDir, const LemTarget& targetIn,
               const LemOptions& opt, std::vector<float>& out, int* outSampleRate, std::string* error,
               TakeAnalysisCache* cache, bool requirePrepared) {
    out.clear();
    const int SR = kSR;
    LemResolved res;
    if (!resolveLem(bank, targetIn, opt, cache, res, error)) return false;
    const LemTarget& t = res.target;
    const std::vector<LemSelection>& path = res.path;
    const int transpose = res.transpose;
    const int voicedLang = res.voicedLang;
    const double total = t.phones.back().end + 0.05;
    const int nFrames = static_cast<int>(std::llround(total * 1000.0 / kFrameMs)) + 1;
    std::vector<double> f0g = buildLemF0(t, transpose, voicedLang, nFrames, opt);

    // group selected units by take
    std::map<uint32_t, std::vector<size_t>> byTake;
    for (size_t si = 0; si < path.size(); ++si) {
        const LemSelection& s = path[si];
        const UnitRec& u = bank.units(s.lang)[s.unit];
        byTake[u.take].push_back(si);
    }
    int fftSize = 2048;
    int spDim = 1025;
    std::vector<double> spg, apg;
    bool haveFft = false;
    std::vector<int> fidx;
    std::vector<double> srcT;
    std::unique_ptr<TakeAnalysisCache> localCache;
    if (!cache) {
        localCache = std::make_unique<TakeAnalysisCache>();
        cache = localCache.get();
    }
    // Cold path: render the phrase's missing takes in parallel before the
    // sequential WORLD synthesis pass. On a warm cache this is a no-op.
    {
        std::vector<std::pair<uint32_t, std::string>> jobs;
        jobs.reserve(byTake.size());
        for (const auto& kv : byTake) {
            const UnitRec& u0 = bank.units(path[kv.second.front()].lang)[path[kv.second.front()].unit];
            jobs.emplace_back(u0.take, audioDir + "/" + bank.takes()[u0.take]);
        }
        if (!prepareTakeJobs(jobs, *cache, !requirePrepared, error)) return false;
    }
    for (const auto& kv : byTake) {
        const size_t firstSi = kv.second.front();
        const UnitRec& u0 = bank.units(path[firstSi].lang)[path[firstSi].unit];
        const std::string wavPath = audioDir + "/" + bank.takes()[u0.take];
        std::shared_ptr<const TakeAnalysis> an = cache->get(u0.take, wavPath, !requirePrepared, error);
        if (!an) return false;
        if (!haveFft) {
            fftSize = an->fftSize;
            spDim = an->spDim;
            spg.assign(static_cast<size_t>(nFrames) * static_cast<size_t>(spDim), 0.0);
            apg.assign(static_cast<size_t>(nFrames) * static_cast<size_t>(spDim), 1.0);
            haveFft = true;
        } else if (an->spDim != spDim) {
            if (error) *error = "inconsistent WORLD fft size";
            return false;
        }
        const int f0Len = an->f0Len;
        const double ref = an->ref;
        const float* spBase = an->sp.data();
        const float* apBase = an->ap.data();
        // process the selected units of this take
        for (size_t si : kv.second) {
            const LemSelection& sel = path[si];
            mapUnitFrames(sel, t, nFrames, opt.protectConsonants, fidx, srcT);
            if (fidx.empty()) continue;
            const size_t n = fidx.size();
            std::vector<double> spU(n * static_cast<size_t>(spDim));
            std::vector<double> apU(n * static_cast<size_t>(spDim));
            std::vector<double> vmPow;
            vmPow.reserve(n);
            for (size_t m = 0; m < n; ++m) {
                const double sf = clampd(srcT[m] * 1000.0 / kFrameMs, 0.0, static_cast<double>(f0Len) - 1.001);
                const int i0 = static_cast<int>(std::floor(sf));
                const double frac = sf - i0;
                const float* s0 = spBase + static_cast<size_t>(i0) * static_cast<size_t>(spDim);
                const float* s1 = spBase + static_cast<size_t>(i0 + 1) * static_cast<size_t>(spDim);
                const float* a0 = apBase + static_cast<size_t>(i0) * static_cast<size_t>(spDim);
                const float* a1 = apBase + static_cast<size_t>(i0 + 1) * static_cast<size_t>(spDim);
                double* so = &spU[m * static_cast<size_t>(spDim)];
                double* ao = &apU[m * static_cast<size_t>(spDim)];
                double rowSum = 0.0;
                for (int b = 0; b < spDim; ++b) {
                    const double v = (static_cast<double>(s0[b]) * (1.0 - frac) +
                                      static_cast<double>(s1[b]) * frac) / ref;
                    so[b] = v;
                    rowSum += v;
                    ao[b] = static_cast<double>(a0[b]) * (1.0 - frac) + static_cast<double>(a1[b]) * frac;
                }
                if (f0g[static_cast<size_t>(fidx[m])] > 0.0) vmPow.push_back(rowSum);
            }
            double gainU = 1.0;
            if (!vmPow.empty()) {
                const double refU = std::max(medianVec(vmPow), 0.08);
                gainU = std::min(1.0 / refU, 2.0);
            }
            for (size_t m = 0; m < n; ++m) {
                double* so = &spU[m * static_cast<size_t>(spDim)];
                double* ao = &apU[m * static_cast<size_t>(spDim)];
                double rowSum = 0.0;
                for (int b = 0; b < spDim; ++b) {
                    so[b] *= gainU;
                    rowSum += so[b];
                }
                if (!vmPow.empty() && rowSum > 6.0) {
                    const double g = 6.0 / rowSum;
                    for (int b = 0; b < spDim; ++b) so[b] *= g;
                }
                const int f = fidx[m];
                std::memcpy(&spg[static_cast<size_t>(f) * static_cast<size_t>(spDim)], so,
                            sizeof(double) * static_cast<size_t>(spDim));
                std::memcpy(&apg[static_cast<size_t>(f) * static_cast<size_t>(spDim)], ao,
                            sizeof(double) * static_cast<size_t>(spDim));
            }
        }
    }
    if (!haveFft) {
        if (error) *error = "no takes rendered";
        return false;
    }
    // envelope crossfade at voiced-voiced joins
    const int w = static_cast<int>(std::llround(opt.xfadeFrames));
    for (size_t si = 1; si < path.size(); ++si) {
        const int i = path[si].i;
        const int fb = static_cast<int>(std::llround(t.phones[static_cast<size_t>(i)].start * 1000.0 / kFrameMs));
        const UnitRec& pa = bank.units(path[si - 1].lang)[path[si - 1].unit];
        const UnitRec& pb = bank.units(path[si].lang)[path[si].unit];
        const std::string& la = bank.label(pa.phones[pa.n_phones - 1]);
        const std::string& lb = bank.label(pb.phones[0]);
        const bool voA = lemPhoneIsVoiced(voicedLang, la);
        const bool voB = lemPhoneIsVoiced(voicedLang, lb);
        if (voA && voB && fb >= 0 && fb < nFrames) {
            const int fa = std::max(0, fb - 1), fc = std::min(nFrames - 1, fb);
            std::vector<double> sEnv(static_cast<size_t>(spDim)), aEnv(static_cast<size_t>(spDim));
            for (int b = 0; b < spDim; ++b) {
                sEnv[static_cast<size_t>(b)] = 0.5 * (spg[static_cast<size_t>(fa) * spDim + b] +
                                                      spg[static_cast<size_t>(fc) * spDim + b]);
                aEnv[static_cast<size_t>(b)] = 0.5 * (apg[static_cast<size_t>(fa) * spDim + b] +
                                                      apg[static_cast<size_t>(fc) * spDim + b]);
            }
            for (int k = std::max(1, fb - w); k < std::min(nFrames, fb + w + 1); ++k) {
                const double r = 1.0 - std::abs(k - fb) / (w + 1.0);
                for (int b = 0; b < spDim; ++b) {
                    const double blend = r * 0.5;
                    spg[static_cast<size_t>(k) * spDim + b] =
                        (1.0 - blend) * spg[static_cast<size_t>(k) * spDim + b] + blend * sEnv[static_cast<size_t>(b)];
                    apg[static_cast<size_t>(k) * spDim + b] =
                        (1.0 - blend) * apg[static_cast<size_t>(k) * spDim + b] + blend * aEnv[static_cast<size_t>(b)];
                }
            }
        }
    }
    // High-band balance in the envelope domain (frequency-domain de-esser):
    // the +22 dB air shelf boosts 7-10 kHz fricative bursts by the same amount
    // as the vowels' air. Cap the >4 kHz share of every frame so that even
    // sharp reclist /z/, /s/, /ts/ bursts stay below the vowel level after EQ.
    if (opt.hfRatio > 0.0 && opt.hfRatio < 0.9) {
        const double binHz = (SR / 2.0) / std::max(1, spDim - 1);
        const int hb0 = static_cast<int>(std::ceil(4000.0 / binHz - 1e-9));
        for (int f = 0; f < nFrames; ++f) {
            double* row = &spg[static_cast<size_t>(f) * spDim];
            double tot = 0.0, hi = 0.0;
            for (int b = 0; b < spDim; ++b) {
                tot += row[b];
                if (b >= hb0) hi += row[b];
            }
            const double lo = tot - hi;
            const double lim = (opt.hfRatio / (1.0 - opt.hfRatio)) * lo;
            if (hi > lim && hi > 0.0) {
                const double g = lim / hi;
                for (int b = hb0; b < spDim; ++b) row[b] *= g;
            }
        }
    }
    // tail/gap frames: tiny floor, unvoiced
    for (int f = 0; f < nFrames; ++f) {
        double s = 0.0;
        for (int b = 0; b < spDim; ++b) s += spg[static_cast<size_t>(f) * spDim + b];
        if (s <= 0.0) {
            for (int b = 0; b < spDim; ++b) {
                spg[static_cast<size_t>(f) * spDim + b] = 1e-10;
                apg[static_cast<size_t>(f) * spDim + b] = 1.0;
            }
            f0g[static_cast<size_t>(f)] = 0.0;
        }
    }
    // one continuous WORLD synthesis pass for the whole phrase
    std::vector<double*> spPtrsG(static_cast<size_t>(nFrames)), apPtrsG(static_cast<size_t>(nFrames));
    for (int f = 0; f < nFrames; ++f) {
        spPtrsG[static_cast<size_t>(f)] = &spg[static_cast<size_t>(f) * spDim];
        apPtrsG[static_cast<size_t>(f)] = &apg[static_cast<size_t>(f) * spDim];
    }
    const int yLen = static_cast<int>((nFrames - 1) * kFrameMs / 1000.0 * SR) + 1;
    std::vector<double> wav(static_cast<size_t>(std::max(yLen, 1)), 0.0);
    Synthesis(f0g.data(), nFrames, spPtrsG.data(), apPtrsG.data(), fftSize, kFrameMs, SR, yLen, wav.data());
    const int N = static_cast<int>(wav.size());
    // dynamics: velocity accents + phrase arc / support
    if (opt.perf && N > 0) {
        std::vector<double> gain(static_cast<size_t>(N), 1.0);
        for (const auto& note : t.notes) {
            const int a = std::max(0, static_cast<int>(note.start * SR));
            const int b = std::min(N, static_cast<int>(note.end * SR));
            if (b > a) {
                const double dyn = std::max(0.0, opt.dynamics);
                const double g = clampd(1.0 + 0.8 * dyn * (note.velocity - 0.85), 0.55, 1.45);
                for (int n = a; n < b; ++n) gain[static_cast<size_t>(n)] = g;
            }
        }
        // 20 ms centred box smoothing (equivalent to np.convolve(..., mode='same'))
        const int k = std::max(1, static_cast<int>(0.020 * SR));
        std::vector<double> sm(static_cast<size_t>(N), 1.0);
        const int left = (k - 1) / 2;
        std::vector<double> prefix(static_cast<size_t>(N + 1), 0.0);
        for (int n = 0; n < N; ++n) prefix[static_cast<size_t>(n + 1)] = prefix[static_cast<size_t>(n)] + gain[static_cast<size_t>(n)];
        for (int n = 0; n < N; ++n) {
            const int a = std::max(0, n - left), b = std::min(N, a + k);
            sm[static_cast<size_t>(n)] = (prefix[static_cast<size_t>(b)] - prefix[static_cast<size_t>(a)]) / k;
        }
        const double totalT = (N - 1) / static_cast<double>(SR);
        for (int n = 0; n < N; ++n) {
            const double tt = n / static_cast<double>(SR);
            const double x = clampd(tt / std::max(1e-6, totalT), 0.0, 1.0);
            const double dyn = std::max(0.0, opt.dynamics);
            const double arc = 1.0 + dyn * (-0.05 + 0.06 * std::sin(kPi * x));
            const double support = dyn * (0.03 * smoothstep(x / 0.20) - 0.03 * smoothstep((x - 0.68) / 0.32));
            wav[static_cast<size_t>(n)] *= sm[static_cast<size_t>(n)] * arc * (1.0 + support);
        }
    }
    if (opt.eq) lemApplyRefEQ(wav, SR);
    double sumSq = 0.0;
    for (double v : wav) sumSq += v * v;
    const double rms = std::sqrt(sumSq / std::max<size_t>(1, wav.size())) + 1e-12;
    const double gain = dbToLin(-19.4) / rms;
    double peak = 0.0;
    for (double& v : wav) {
        v *= gain;
        peak = std::max(peak, std::abs(v));
    }
    if (peak > 0.97) {
        const double g = 0.97 / peak;
        for (double& v : wav) v *= g;
    }
    out.resize(wav.size());
    for (size_t n = 0; n < wav.size(); ++n) out[n] = static_cast<float>(wav[n]);
    liftConsonants(t, out, SR);
    if (outSampleRate) *outSampleRate = SR;
    return true;
}

}  // namespace vox
