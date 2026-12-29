#include "voxcore/lem_synth.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <vector>

namespace vox {
namespace {
uint16_t rd16(const unsigned char* p) { return static_cast<uint16_t>(p[0] | (p[1] << 8)); }
uint32_t rd32(const unsigned char* p) {
    return static_cast<uint32_t>(p[0]) | (static_cast<uint32_t>(p[1]) << 8) |
           (static_cast<uint32_t>(p[2]) << 16) | (static_cast<uint32_t>(p[3]) << 24);
}
}  // namespace

// ---------- WAV I/O ----------
bool readWavMono(const std::string& path, std::vector<double>& out, int* sampleRate) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    f.seekg(0, std::ios::end);
    const std::streamoff sz = f.tellg();
    f.seekg(0, std::ios::beg);
    if (sz < 44) return false;
    std::vector<unsigned char> buf(static_cast<size_t>(sz));
    if (!f.read(reinterpret_cast<char*>(buf.data()), sz)) return false;
    if (std::memcmp(buf.data(), "RIFF", 4) != 0 || std::memcmp(buf.data() + 8, "WAVE", 4) != 0) return false;
    size_t pos = 12;
    int fmt = 0, channels = 0, bits = 0;
    uint32_t sr = 0;
    const unsigned char* dataPtr = nullptr;
    uint32_t dataBytes = 0;
    while (pos + 8 <= buf.size()) {
        const unsigned char* p = buf.data() + pos;
        const uint32_t csize = rd32(p + 4);
        if (std::memcmp(p, "fmt ", 4) == 0 && pos + 8 + csize <= buf.size()) {
            const unsigned char* q = p + 8;
            fmt = rd16(q);
            channels = rd16(q + 2);
            sr = rd32(q + 4);
            bits = rd16(q + 14);
            if (fmt == 0xFFFE && csize >= 26) fmt = rd16(q + 24);
        } else if (std::memcmp(p, "data", 4) == 0) {
            dataPtr = p + 8;
            dataBytes = std::min<uint32_t>(csize, static_cast<uint32_t>(buf.size() - (pos + 8)));
            break;
        }
        pos += 8 + csize + (csize & 1u);
    }
    if (!dataPtr || channels <= 0 || bits <= 0 || sr == 0) return false;
    if (fmt != 1 && fmt != 3) return false;
    const int bytes = bits / 8;
    if (bytes <= 0) return false;
    const size_t nFrames = dataBytes / (static_cast<size_t>(bytes) * channels);
    out.resize(nFrames);
    for (size_t i = 0; i < nFrames; ++i) {
        double acc = 0.0;
        for (int c = 0; c < channels; ++c) {
            const unsigned char* p = dataPtr + (i * channels + c) * bytes;
            double v = 0.0;
            if (fmt == 3 && bits == 32) {
                float fv;
                std::memcpy(&fv, p, 4);
                v = fv;
            } else if (bits == 16) {
                int16_t iv = static_cast<int16_t>(rd16(p));
                v = static_cast<double>(iv) / 32768.0;
            } else if (bits == 24) {
                int32_t iv = static_cast<int32_t>(p[0]) | (static_cast<int32_t>(p[1]) << 8) |
                             (static_cast<int32_t>(p[2]) << 16);
                if (iv & 0x800000) iv |= ~0xFFFFFF;
                v = static_cast<double>(iv) / 8388608.0;
            } else if (bits == 32) {
                int32_t iv = static_cast<int32_t>(rd32(p));
                v = static_cast<double>(iv) / 2147483648.0;
            }
            acc += v;
        }
        out[i] = acc / channels;
    }
    if (sampleRate) *sampleRate = static_cast<int>(sr);
    return true;
}

bool writeWavFloat32(const std::string& path, const std::vector<float>& data, int sampleRate) {
    std::ofstream f(path, std::ios::binary);
    if (!f) return false;
    const uint32_t dataBytes = static_cast<uint32_t>(data.size() * 4);
    const uint32_t riffSize = 36 + dataBytes;
    auto w32 = [&](uint32_t v) { f.write(reinterpret_cast<const char*>(&v), 4); };
    auto w16 = [&](uint16_t v) { f.write(reinterpret_cast<const char*>(&v), 2); };
    f.write("RIFF", 4); w32(riffSize); f.write("WAVE", 4);
    f.write("fmt ", 4); w32(16); w16(3); w16(1);
    w32(static_cast<uint32_t>(sampleRate)); w32(static_cast<uint32_t>(sampleRate * 4));
    w16(4); w16(32);
    f.write("data", 4); w32(dataBytes);
    f.write(reinterpret_cast<const char*>(data.data()), static_cast<std::streamsize>(dataBytes));
    return static_cast<bool>(f);
}



}  // namespace vox
