// Thread-safe, LRU-bounded cache of WORLD analyses for Lem source takes.
//
// Analysis (DIO + CheapTrick + D4C) is the expensive part of a Lem render
// (seconds per phrase on a cold cache). The plugin/core prepares the takes of
// a phrase off the audio thread once, then re-renders the phrase from cached
// envelopes in a fraction of the time.
#pragma once

#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <list>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

namespace vox {

struct TakeAnalysis {
    int fftSize = 2048;
    int spDim = 1025;
    int f0Len = 0;
    double ref = 1.0;              // median voiced frame power, loudness reference
    std::vector<float> sp;         // f0Len * spDim spectral envelope
    std::vector<float> ap;         // f0Len * spDim aperiodicity
};

// Analyze one 44.1 kHz take WAV. Thread-safe; does not touch the cache.
bool analyzeTakeWav(const std::string& wavPath, TakeAnalysis& out, std::string* error = nullptr);

class TakeAnalysisCache {
public:
    explicit TakeAnalysisCache(std::size_t maxBytes = 512ull * 1024ull * 1024ull);
    ~TakeAnalysisCache();
    TakeAnalysisCache(const TakeAnalysisCache&) = delete;
    TakeAnalysisCache& operator=(const TakeAnalysisCache&) = delete;

    // Returns the cached analysis for `take`. On a miss: if computeIfMissing is
    // true the WAV at wavPath is analyzed now (may take a while, so callers on
    // an audio thread should pass false after prepareLem() warmed the cache);
    // otherwise returns null and writes an error.
    std::shared_ptr<const TakeAnalysis> get(uint32_t take, const std::string& wavPath,
                                            bool computeIfMissing = true,
                                            std::string* error = nullptr);
    bool contains(uint32_t take) const;
    void clear();
    void setMaxBytes(std::size_t maxBytes);
    std::size_t maxBytes() const;
    std::size_t bytes() const;
    std::size_t takeCount() const;
    std::size_t misses() const;   // analysis count (diagnostics / tests)

    // Optional persistent cache directory. On a memory miss the analysis is
    // loaded from (or after computing saved to) `<dir>/<take>.vxa`. This keeps
    // WORLD analyses across plug-in instances and sessions without shipping
    // the multi-gigabyte precomputed set inside the plug-in package.
    void setDiskCacheDir(const std::string& dir);
    std::string diskCacheDir() const;
    std::size_t diskHits() const;
    std::size_t diskWrites() const;

private:
    struct Entry {
        std::shared_ptr<const TakeAnalysis> data;
        std::size_t bytes = 0;
    };
    struct InFlight {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        std::shared_ptr<const TakeAnalysis> data;
        std::string error;
    };
    void touchLocked(uint32_t take);
    std::shared_ptr<const TakeAnalysis> insertEntry(uint32_t take,
                                                    std::shared_ptr<const TakeAnalysis> analysis);
    bool loadFromDisk(uint32_t take, const std::string& wavPath, TakeAnalysis& out) const;
    void saveToDisk(uint32_t take, const std::string& wavPath, const TakeAnalysis& analysis);

    mutable std::mutex mu_;
    std::unordered_map<uint32_t, Entry> entries_;
    std::unordered_map<uint32_t, std::shared_ptr<InFlight>> inFlight_;
    std::list<uint32_t> lru_;      // front = most recently used
    std::size_t bytes_ = 0;
    std::size_t maxBytes_ = 512ull * 1024ull * 1024ull;
    std::size_t misses_ = 0;
    std::size_t diskHits_ = 0;
    std::size_t diskWrites_ = 0;
    std::string diskDir_;
};

}  // namespace vox
