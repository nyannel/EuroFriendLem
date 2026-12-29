#include "voxcore/take_cache.h"

#include "voxcore/lem_synth.h"
#include "world/cheaptrick.h"
#include "world/d4c.h"
#include "world/dio.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <limits>
#include <thread>

namespace vox {
namespace {
double medianCopy(std::vector<double> v) {
    if (v.empty()) return 0.0;
    const size_t n = v.size();
    std::sort(v.begin(), v.end());
    if (n % 2 == 1) return v[n / 2];
    return 0.5 * (v[n / 2 - 1] + v[n / 2]);
}

constexpr double kFrameMs = 5.0;
constexpr int kSampleRate = 44100;
constexpr uint32_t kDiskMagic = 0x56454341u;  // "VECA"
constexpr uint32_t kDiskVersion = 1u;

struct WavIdentity {
    int64_t size = 0;
    int64_t mtime = 0;
};

WavIdentity wavIdentity(const std::string& wavPath) {
    std::error_code ec;
    WavIdentity id;
    const auto sz = std::filesystem::file_size(wavPath, ec);
    if (!ec) id.size = static_cast<int64_t>(sz);
    const auto mt = std::filesystem::last_write_time(wavPath, ec);
    if (!ec) id.mtime = static_cast<int64_t>(mt.time_since_epoch().count());
    return id;
}

template <typename T>
void writePod(std::ostream& os, const T& v) {
    os.write(reinterpret_cast<const char*>(&v), static_cast<std::streamsize>(sizeof(T)));
}

template <typename T>
bool readPod(std::istream& is, T& v) {
    is.read(reinterpret_cast<char*>(&v), static_cast<std::streamsize>(sizeof(T)));
    return static_cast<bool>(is);
}

std::string diskPathFor(const std::string& dir, uint32_t take) {
    return (std::filesystem::path(dir) / (std::to_string(take) + ".vxa")).string();
}

std::string tempSuffix() {
    static std::atomic<uint64_t> counter{0};
    const uint64_t n = counter.fetch_add(1, std::memory_order_relaxed);
    const auto tid = std::hash<std::thread::id>{}(std::this_thread::get_id());
    return ".tmp." + std::to_string(tid) + "." + std::to_string(n);
}
}  // namespace

bool analyzeTakeWav(const std::string& wavPath, TakeAnalysis& out, std::string* error) {
    std::vector<double> y;
    int fs = 0;
    if (!readWavMono(wavPath, y, &fs)) {
        if (error) *error = "cannot read take wav: " + wavPath;
        return false;
    }
    if (fs != kSampleRate) {
        if (error) *error = "expected 44100 Hz take wav: " + wavPath;
        return false;
    }
    const int xLen = static_cast<int>(y.size());
    if (xLen <= 0) {
        if (error) *error = "empty take wav: " + wavPath;
        return false;
    }
    DioOption dioOpt;
    InitializeDioOption(&dioOpt);
    dioOpt.frame_period = kFrameMs;
    dioOpt.f0_floor = 71.0;
    dioOpt.f0_ceil = 800.0;
    const int f0Len = GetSamplesForDIO(fs, xLen, kFrameMs);
    std::vector<double> tp(static_cast<size_t>(f0Len)), f0(static_cast<size_t>(f0Len));
    Dio(y.data(), xLen, fs, &dioOpt, tp.data(), f0.data());

    CheapTrickOption ctOpt;
    InitializeCheapTrickOption(fs, &ctOpt);
    const int fftSize = GetFFTSizeForCheapTrick(fs, &ctOpt);
    const int spDim = fftSize / 2 + 1;
    std::vector<double> spData(static_cast<size_t>(f0Len) * static_cast<size_t>(spDim));
    std::vector<double*> spPtrs(static_cast<size_t>(f0Len));
    for (int f = 0; f < f0Len; ++f)
        spPtrs[static_cast<size_t>(f)] = &spData[static_cast<size_t>(f) * static_cast<size_t>(spDim)];
    CheapTrick(y.data(), xLen, fs, tp.data(), f0.data(), f0Len, &ctOpt, spPtrs.data());

    D4COption d4cOpt;
    InitializeD4COption(&d4cOpt);
    std::vector<double> apData(static_cast<size_t>(f0Len) * static_cast<size_t>(spDim));
    std::vector<double*> apPtrs(static_cast<size_t>(f0Len));
    for (int f = 0; f < f0Len; ++f)
        apPtrs[static_cast<size_t>(f)] = &apData[static_cast<size_t>(f) * static_cast<size_t>(spDim)];
    D4C(y.data(), xLen, fs, tp.data(), f0.data(), f0Len, fftSize, &d4cOpt, apPtrs.data());

    // Per-take loudness reference: median power of voiced frames (fallback all).
    std::vector<double> pwAll(static_cast<size_t>(f0Len));
    std::vector<double> voicedPw;
    voicedPw.reserve(static_cast<size_t>(f0Len));
    for (int f = 0; f < f0Len; ++f) {
        double s = 0.0;
        for (int b = 0; b < spDim; ++b) s += spPtrs[static_cast<size_t>(f)][b];
        pwAll[static_cast<size_t>(f)] = s;
        if (f0[static_cast<size_t>(f)] > 0.0) voicedPw.push_back(s);
    }
    double ref = voicedPw.empty() ? medianCopy(pwAll) : medianCopy(voicedPw);
    ref = std::max(ref, 1e-9);

    out.fftSize = fftSize;
    out.spDim = spDim;
    out.f0Len = f0Len;
    out.ref = ref;
    out.sp.resize(spData.size());
    out.ap.resize(apData.size());
    for (size_t i = 0; i < spData.size(); ++i) {
        out.sp[i] = static_cast<float>(spData[i]);
        out.ap[i] = static_cast<float>(apData[i]);
    }
    return true;
}

TakeAnalysisCache::TakeAnalysisCache(std::size_t maxBytes) : maxBytes_(maxBytes) {}
TakeAnalysisCache::~TakeAnalysisCache() = default;

void TakeAnalysisCache::touchLocked(uint32_t take) {
    auto it = std::find(lru_.begin(), lru_.end(), take);
    if (it != lru_.end()) lru_.erase(it);
    lru_.push_front(take);
}

std::shared_ptr<const TakeAnalysis> TakeAnalysisCache::insertEntry(
    uint32_t take, std::shared_ptr<const TakeAnalysis> analysis) {
    const std::size_t entryBytes =
        analysis->sp.size() * sizeof(float) + analysis->ap.size() * sizeof(float) + sizeof(TakeAnalysis);
    std::lock_guard<std::mutex> lock(mu_);
    auto it = entries_.find(take);
    if (it != entries_.end()) {
        touchLocked(take);
        return it->second.data;
    }
    entries_[take] = Entry{analysis, entryBytes};
    bytes_ += entryBytes;
    touchLocked(take);
    // LRU eviction; the fresh entry is at the front and is never evicted here.
    while (bytes_ > maxBytes_ && entries_.size() > 1) {
        const uint32_t old = lru_.back();
        if (old == take) break;
        lru_.pop_back();
        auto eit = entries_.find(old);
        if (eit != entries_.end()) {
            bytes_ -= eit->second.bytes;
            entries_.erase(eit);
        }
    }
    return analysis;
}

bool TakeAnalysisCache::loadFromDisk(uint32_t take, const std::string& wavPath, TakeAnalysis& out) const {
    std::string dir;
    {
        std::lock_guard<std::mutex> lock(mu_);
        dir = diskDir_;
    }
    if (dir.empty()) return false;
    std::ifstream f(diskPathFor(dir, take), std::ios::binary);
    if (!f) return false;
    uint32_t magic = 0, version = 0, fftSize = 0, spDim = 0, f0Len = 0;
    int64_t wavSize = 0, wavMtime = 0;
    double ref = 1.0;
    if (!readPod(f, magic) || !readPod(f, version) || magic != kDiskMagic || version != kDiskVersion) return false;
    if (!readPod(f, fftSize) || !readPod(f, spDim) || !readPod(f, f0Len)) return false;
    if (!readPod(f, wavSize) || !readPod(f, wavMtime) || !readPod(f, ref)) return false;
    if (fftSize < 64 || fftSize > 65536 || spDim != fftSize / 2 + 1 || f0Len <= 0 || f0Len > 4000000) return false;
    const WavIdentity id = wavIdentity(wavPath);
    if (id.size != 0 && (id.size != wavSize || id.mtime != wavMtime)) return false;
    const size_t n = static_cast<size_t>(f0Len) * static_cast<size_t>(spDim);
    if (n > (1ull << 28)) return false;
    out.fftSize = static_cast<int>(fftSize);
    out.spDim = static_cast<int>(spDim);
    out.f0Len = static_cast<int>(f0Len);
    out.ref = ref;
    out.sp.resize(n);
    out.ap.resize(n);
    f.read(reinterpret_cast<char*>(out.sp.data()), static_cast<std::streamsize>(n * sizeof(float)));
    if (!f) return false;
    f.read(reinterpret_cast<char*>(out.ap.data()), static_cast<std::streamsize>(n * sizeof(float)));
    return static_cast<bool>(f);
}

void TakeAnalysisCache::saveToDisk(uint32_t take, const std::string& wavPath,
                                   const TakeAnalysis& analysis) {
    std::string dir;
    {
        std::lock_guard<std::mutex> lock(mu_);
        dir = diskDir_;
    }
    if (dir.empty()) return;
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    if (ec) return;
    const std::string finalPath = diskPathFor(dir, take);
    const std::string tmpPath = finalPath + tempSuffix();
    const WavIdentity id = wavIdentity(wavPath);
    {
        std::ofstream f(tmpPath, std::ios::binary | std::ios::trunc);
        if (!f) return;
        const uint32_t magic = kDiskMagic;
        const uint32_t version = kDiskVersion;
        const uint32_t fftSize = static_cast<uint32_t>(analysis.fftSize);
        const uint32_t spDim = static_cast<uint32_t>(analysis.spDim);
        const uint32_t f0Len = static_cast<uint32_t>(analysis.f0Len);
        writePod(f, magic);
        writePod(f, version);
        writePod(f, fftSize);
        writePod(f, spDim);
        writePod(f, f0Len);
        writePod(f, id.size);
        writePod(f, id.mtime);
        writePod(f, analysis.ref);
        f.write(reinterpret_cast<const char*>(analysis.sp.data()),
                static_cast<std::streamsize>(analysis.sp.size() * sizeof(float)));
        f.write(reinterpret_cast<const char*>(analysis.ap.data()),
                static_cast<std::streamsize>(analysis.ap.size() * sizeof(float)));
        if (!f) {
            f.close();
            std::filesystem::remove(tmpPath, ec);
            return;
        }
    }
    std::filesystem::rename(tmpPath, finalPath, ec);
    if (ec) {
        std::error_code ec2;
        std::filesystem::remove(finalPath, ec2);
        std::filesystem::rename(tmpPath, finalPath, ec);
        if (ec) {
            std::filesystem::remove(tmpPath, ec2);
            return;
        }
    }
    std::lock_guard<std::mutex> lock(mu_);
    ++diskWrites_;
}

std::shared_ptr<const TakeAnalysis> TakeAnalysisCache::get(uint32_t take, const std::string& wavPath,
                                                           bool computeIfMissing,
                                                           std::string* error) {
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto it = entries_.find(take);
        if (it != entries_.end()) {
            touchLocked(take);
            return it->second.data;
        }
    }
    if (!computeIfMissing) {
        if (error) *error = "take " + std::to_string(take) + " is not prepared in the analysis cache";
        return nullptr;
    }
    // Disk cache first: a warm persistent cache turns a 0.4-0.8 s WORLD
    // analysis into a few milliseconds of file I/O.
    {
        auto fromDisk = std::make_shared<TakeAnalysis>();
        std::string dir;
        {
            std::lock_guard<std::mutex> lock(mu_);
            dir = diskDir_;
        }
        if (!dir.empty() && loadFromDisk(take, wavPath, *fromDisk)) {
            auto stored = insertEntry(take, fromDisk);
            std::lock_guard<std::mutex> lock(mu_);
            ++diskHits_;
            return stored;
        }
    }

    // Single-flight: the worker thread and the prewarm thread often need the
    // same take at the same time. One computes it, the others wait for it.
    std::shared_ptr<InFlight> flight;
    bool leader = false;
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto mem = entries_.find(take);
        if (mem != entries_.end()) {
            touchLocked(take);
            return mem->second.data;
        }
        auto fit = inFlight_.find(take);
        if (fit != inFlight_.end()) {
            flight = fit->second;
        } else {
            flight = std::make_shared<InFlight>();
            inFlight_.emplace(take, flight);
            leader = true;
        }
    }
    if (!leader) {
        std::unique_lock<std::mutex> lock(flight->mu);
        flight->cv.wait(lock, [&] { return flight->done; });
        if (flight->data) return flight->data;
        if (error) *error = flight->error;
        return nullptr;
    }

    auto analysis = std::make_shared<TakeAnalysis>();
    std::string analyzeError;
    const bool ok = analyzeTakeWav(wavPath, *analysis, &analyzeError);
    if (ok) saveToDisk(take, wavPath, *analysis);
    std::shared_ptr<const TakeAnalysis> stored;
    if (ok) {
        {
            std::lock_guard<std::mutex> lock(mu_);
            ++misses_;
        }
        stored = insertEntry(take, analysis);
    }
    {
        std::lock_guard<std::mutex> lock(flight->mu);
        flight->done = true;
        flight->data = stored;
        flight->error = ok ? std::string()
                           : (analyzeError.empty() ? std::string("take analysis failed") : analyzeError);
    }
    flight->cv.notify_all();
    {
        std::lock_guard<std::mutex> lock(mu_);
        auto fit = inFlight_.find(take);
        if (fit != inFlight_.end() && fit->second == flight) inFlight_.erase(fit);
    }
    if (!ok) {
        if (error) *error = analyzeError.empty() ? "take analysis failed" : analyzeError;
        return nullptr;
    }
    return stored;
}

bool TakeAnalysisCache::contains(uint32_t take) const {
    std::lock_guard<std::mutex> lock(mu_);
    return entries_.count(take) != 0;
}

void TakeAnalysisCache::clear() {
    std::lock_guard<std::mutex> lock(mu_);
    entries_.clear();
    lru_.clear();
    bytes_ = 0;
}

void TakeAnalysisCache::setMaxBytes(std::size_t maxBytes) {
    std::lock_guard<std::mutex> lock(mu_);
    maxBytes_ = maxBytes;
    while (bytes_ > maxBytes_ && entries_.size() > 1) {
        const uint32_t old = lru_.back();
        lru_.pop_back();
        auto it = entries_.find(old);
        if (it != entries_.end()) {
            bytes_ -= it->second.bytes;
            entries_.erase(it);
        }
    }
}

std::size_t TakeAnalysisCache::maxBytes() const {
    std::lock_guard<std::mutex> lock(mu_);
    return maxBytes_;
}

std::size_t TakeAnalysisCache::bytes() const {
    std::lock_guard<std::mutex> lock(mu_);
    return bytes_;
}

std::size_t TakeAnalysisCache::takeCount() const {
    std::lock_guard<std::mutex> lock(mu_);
    return entries_.size();
}

std::size_t TakeAnalysisCache::misses() const {
    std::lock_guard<std::mutex> lock(mu_);
    return misses_;
}

void TakeAnalysisCache::setDiskCacheDir(const std::string& dir) {
    std::lock_guard<std::mutex> lock(mu_);
    diskDir_ = dir;
    if (!diskDir_.empty()) {
        std::error_code ec;
        std::filesystem::create_directories(diskDir_, ec);
    }
}

std::string TakeAnalysisCache::diskCacheDir() const {
    std::lock_guard<std::mutex> lock(mu_);
    return diskDir_;
}

std::size_t TakeAnalysisCache::diskHits() const {
    std::lock_guard<std::mutex> lock(mu_);
    return diskHits_;
}

std::size_t TakeAnalysisCache::diskWrites() const {
    std::lock_guard<std::mutex> lock(mu_);
    return diskWrites_;
}

}  // namespace vox
