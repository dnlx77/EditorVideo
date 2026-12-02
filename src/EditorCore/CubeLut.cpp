#include "EditorCore/CubeLut.h"

#include "EditorCore/PathUtil.h"

#include <algorithm>
#include <cctype>
#include <charconv>
#include <chrono>
#include <cmath>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <mutex>
#include <sstream>

namespace editor::core {

namespace {

constexpr std::uintmax_t kMaxFileBytes = 100ull * 1024 * 1024;

bool isSpace(char c)
{
    return c == ' ' || c == '\t' || c == '\r' || c == '\n';
}

// Le parole di una riga separate da spazi.
std::vector<std::string_view> words(std::string_view line)
{
    std::vector<std::string_view> result;
    std::size_t i = 0;
    while (i < line.size()) {
        while (i < line.size() && isSpace(line[i]))
            ++i;
        const std::size_t start = i;
        while (i < line.size() && !isSpace(line[i]))
            ++i;
        if (i > start)
            result.push_back(line.substr(start, i - start));
    }
    return result;
}

bool toDouble(std::string_view word, double& value)
{
    if (!word.empty() && word.front() == '+')
        word.remove_prefix(1);
    const auto result = std::from_chars(word.data(), word.data() + word.size(), value);
    return result.ec == std::errc() && result.ptr == word.data() + word.size() && std::isfinite(value);
}

bool toInt(std::string_view word, int& value)
{
    const auto result = std::from_chars(word.data(), word.data() + word.size(), value);
    return result.ec == std::errc() && result.ptr == word.data() + word.size();
}

CubeLutResult fail(int line, const std::string& message)
{
    CubeLutResult r;
    r.error = line > 0 ? "Riga " + std::to_string(line) + ": " + message : message;
    return r;
}

// Un valore della curva 1D (`curve`, terne r, g, b) per il canale `c` nel punto t (0..1), interpolato.
float curveAt(const std::vector<float>& curve, int count, int c, double t)
{
    const double position = std::clamp(t, 0.0, 1.0) * (count - 1);
    const int i0 = static_cast<int>(std::floor(position));
    const int i1 = std::min(i0 + 1, count - 1);
    const double f = position - i0;
    return static_cast<float>(curve[static_cast<std::size_t>(i0) * 3 + static_cast<std::size_t>(c)] * (1.0 - f)
                              + curve[static_cast<std::size_t>(i1) * 3 + static_cast<std::size_t>(c)] * f);
}

}  // namespace

void CubeLut::sample(const float rgb[3], float out[3]) const
{
    if (size < 2 || data.size() < static_cast<std::size_t>(size) * size * size * 3) {
        out[0] = rgb[0];
        out[1] = rgb[1];
        out[2] = rgb[2];
        return;
    }
    const int last = size - 1;
    int i0[3];
    int i1[3];
    float f[3];
    for (int c = 0; c < 3; ++c) {
        const float range = domainMax[static_cast<std::size_t>(c)] - domainMin[static_cast<std::size_t>(c)];
        const float u = std::clamp((rgb[c] - domainMin[static_cast<std::size_t>(c)]) / range, 0.0f, 1.0f) * static_cast<float>(last);
        const int base = std::min(static_cast<int>(u), last);
        i0[c] = base;
        i1[c] = std::min(base + 1, last);
        f[c] = u - static_cast<float>(base);
    }
    const auto at = [&](int r, int g, int b, int channel) {
        return data[((static_cast<std::size_t>(b) * static_cast<std::size_t>(size) + static_cast<std::size_t>(g)) * static_cast<std::size_t>(size)
                     + static_cast<std::size_t>(r))
                        * 3
                    + static_cast<std::size_t>(channel)];
    };
    for (int channel = 0; channel < 3; ++channel) {
        const float c00 = at(i0[0], i0[1], i0[2], channel) * (1.0f - f[0]) + at(i1[0], i0[1], i0[2], channel) * f[0];
        const float c10 = at(i0[0], i1[1], i0[2], channel) * (1.0f - f[0]) + at(i1[0], i1[1], i0[2], channel) * f[0];
        const float c01 = at(i0[0], i0[1], i1[2], channel) * (1.0f - f[0]) + at(i1[0], i0[1], i1[2], channel) * f[0];
        const float c11 = at(i0[0], i1[1], i1[2], channel) * (1.0f - f[0]) + at(i1[0], i1[1], i1[2], channel) * f[0];
        const float c0 = c00 * (1.0f - f[1]) + c10 * f[1];
        const float c1 = c01 * (1.0f - f[1]) + c11 * f[1];
        out[channel] = c0 * (1.0f - f[2]) + c1 * f[2];
    }
}

CubeLutResult parseCubeLut(std::string_view text)
{
    int size3d = 0;
    int size1d = 0;
    std::array<double, 3> dmin{0.0, 0.0, 0.0};
    std::array<double, 3> dmax{1.0, 1.0, 1.0};
    std::string title;
    std::vector<float> values;  // terne dei dati
    int lineNumber = 0;
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find('\n', pos);
        if (end == std::string_view::npos)
            end = text.size();
        std::string_view line = text.substr(pos, end - pos);
        pos = end + 1;
        ++lineNumber;
        if (lineNumber == 1 && line.size() >= 3 && static_cast<unsigned char>(line[0]) == 0xEF && static_cast<unsigned char>(line[1]) == 0xBB
            && static_cast<unsigned char>(line[2]) == 0xBF)
            line.remove_prefix(3);  // BOM UTF-8
        const std::size_t hash = line.find('#');
        if (hash != std::string_view::npos)
            line = line.substr(0, hash);
        const std::vector<std::string_view> w = words(line);
        if (w.empty())
            continue;
        const std::string_view key = w[0];
        if (key == "TITLE") {
            const std::size_t quote = line.find('"');
            const std::size_t closing = line.rfind('"');
            if (quote != std::string_view::npos && closing > quote)
                title = std::string(line.substr(quote + 1, closing - quote - 1));
            continue;
        }
        if (key == "DOMAIN_MIN" || key == "DOMAIN_MAX") {
            std::array<double, 3>& target = key == "DOMAIN_MIN" ? dmin : dmax;
            if (w.size() != 4 || !toDouble(w[1], target[0]) || !toDouble(w[2], target[1]) || !toDouble(w[3], target[2]))
                return fail(lineNumber, std::string(key) + " vuole tre numeri");
            continue;
        }
        if (key == "LUT_1D_INPUT_RANGE" || key == "LUT_3D_INPUT_RANGE") {
            double a = 0.0;
            double b = 1.0;
            if (w.size() != 3 || !toDouble(w[1], a) || !toDouble(w[2], b))
                return fail(lineNumber, std::string(key) + " vuole due numeri");
            dmin = {a, a, a};
            dmax = {b, b, b};
            continue;
        }
        if (key == "LUT_3D_SIZE" || key == "LUT_1D_SIZE") {
            int n = 0;
            if (w.size() != 2 || !toInt(w[1], n))
                return fail(lineNumber, std::string(key) + " vuole un numero intero");
            if (key == "LUT_3D_SIZE") {
                if (n < 2 || n > kLut3dMaxSize)
                    return fail(lineNumber, "LUT_3D_SIZE deve stare fra 2 e " + std::to_string(kLut3dMaxSize));
                size3d = n;
            } else {
                if (n < 2 || n > kLut1dMaxSize)
                    return fail(lineNumber, "LUT_1D_SIZE deve stare fra 2 e " + std::to_string(kLut1dMaxSize));
                size1d = n;
            }
            continue;
        }
        // Una riga di dati: tre numeri (le parole che non sono numeri sono parole chiave che non si conoscono).
        double r = 0.0;
        double g = 0.0;
        double b = 0.0;
        if (w.size() == 3 && toDouble(w[0], r) && toDouble(w[1], g) && toDouble(w[2], b)) {
            values.push_back(static_cast<float>(r));
            values.push_back(static_cast<float>(g));
            values.push_back(static_cast<float>(b));
            if (values.size() > static_cast<std::size_t>(kLut3dMaxSize) * kLut3dMaxSize * kLut3dMaxSize * 3 && size1d == 0)
                return fail(lineNumber, "troppi dati");
            continue;
        }
        if (w.size() == 3 && (std::isdigit(static_cast<unsigned char>(w[0][0])) || w[0][0] == '-' || w[0][0] == '+' || w[0][0] == '.'))
            return fail(lineNumber, "tre numeri attesi, trovato qualcosa che non è un numero");
        if (!std::isdigit(static_cast<unsigned char>(key[0])) && key[0] != '-' && key[0] != '+' && key[0] != '.')
            continue;  // una parola chiave che non conosciamo (es. di un'altra versione): si salta
        return fail(lineNumber, "ogni riga di dati vuole tre numeri");
    }
    if (size3d == 0 && size1d == 0)
        return fail(0, "manca LUT_3D_SIZE (o LUT_1D_SIZE)");
    if (size3d != 0 && size1d != 0)
        return fail(0, "il file ha sia LUT_3D_SIZE sia LUT_1D_SIZE: non è supportato");
    for (int c = 0; c < 3; ++c) {
        if (!(dmax[static_cast<std::size_t>(c)] > dmin[static_cast<std::size_t>(c)]))
            return fail(0, "DOMAIN_MAX deve essere più grande di DOMAIN_MIN");
    }
    auto lut = std::make_shared<CubeLut>();
    lut->title = title;
    for (int c = 0; c < 3; ++c) {
        lut->domainMin[static_cast<std::size_t>(c)] = static_cast<float>(dmin[static_cast<std::size_t>(c)]);
        lut->domainMax[static_cast<std::size_t>(c)] = static_cast<float>(dmax[static_cast<std::size_t>(c)]);
    }
    if (size3d != 0) {
        const std::size_t expected = static_cast<std::size_t>(size3d) * size3d * size3d;
        if (values.size() / 3 != expected)
            return fail(0, "il cubo di " + std::to_string(size3d) + " lati vuole " + std::to_string(expected) + " righe di dati, ce ne sono "
                               + std::to_string(values.size() / 3));
        lut->size = size3d;
        lut->data = std::move(values);
    } else {
        if (values.size() / 3 != static_cast<std::size_t>(size1d))
            return fail(0, "la curva di " + std::to_string(size1d) + " punti vuole " + std::to_string(size1d) + " righe di dati, ce ne sono "
                               + std::to_string(values.size() / 3));
        // Una curva per canale: si trasforma in un cubo (ogni canale di uscita dipende solo dal suo canale di ingresso).
        const int n = kLut1dCubeSize;
        lut->size = n;
        lut->data.resize(static_cast<std::size_t>(n) * n * n * 3);
        for (int b = 0; b < n; ++b)
            for (int g = 0; g < n; ++g)
                for (int r = 0; r < n; ++r) {
                    float* out = &lut->data[((static_cast<std::size_t>(b) * n + g) * n + r) * 3];
                    out[0] = curveAt(values, size1d, 0, static_cast<double>(r) / (n - 1));
                    out[1] = curveAt(values, size1d, 1, static_cast<double>(g) / (n - 1));
                    out[2] = curveAt(values, size1d, 2, static_cast<double>(b) / (n - 1));
                }
    }
    CubeLutResult result;
    result.lut = std::move(lut);
    return result;
}

CubeLutResult loadCubeLut(const std::string& utf8Path)
{
    const std::filesystem::path path = pathFromUtf8(utf8Path);
    std::error_code ec;
    const std::uintmax_t size = std::filesystem::file_size(path, ec);
    if (ec)
        return fail(0, "il file non si apre: " + fileNameOf(utf8Path));
    if (size > kMaxFileBytes)
        return fail(0, "il file è troppo grande (oltre 100 MB)");
    std::ifstream in(path, std::ios::binary);
    if (!in)
        return fail(0, "il file non si apre: " + fileNameOf(utf8Path));
    std::string text(static_cast<std::size_t>(size), '\0');
    in.read(text.data(), static_cast<std::streamsize>(size));
    text.resize(static_cast<std::size_t>(in.gcount()));
    return parseCubeLut(text);
}

namespace {

struct CacheEntry
{
    std::shared_ptr<const CubeLut> lut;
    std::string error;
    std::filesystem::file_time_type time{};
    std::uintmax_t bytes = 0;
    std::chrono::steady_clock::time_point checked{};
};

std::mutex& cacheMutex()
{
    static std::mutex m;
    return m;
}

std::map<std::string, CacheEntry>& cache()
{
    static std::map<std::string, CacheEntry> c;
    return c;
}

}  // namespace

std::shared_ptr<const CubeLut> cachedCubeLut(const std::string& utf8Path, std::string* error)
{
    if (utf8Path.empty())
        return nullptr;
    const auto now = std::chrono::steady_clock::now();
    const std::lock_guard<std::mutex> lock(cacheMutex());
    CacheEntry& entry = cache()[utf8Path];
    const bool fresh = entry.checked != std::chrono::steady_clock::time_point{} && now - entry.checked < std::chrono::seconds(1);
    if (!fresh) {
        const std::filesystem::path path = pathFromUtf8(utf8Path);
        std::error_code ec;
        const auto time = std::filesystem::last_write_time(path, ec);
        const std::uintmax_t bytes = ec ? 0 : std::filesystem::file_size(path, ec);
        const bool exists = !ec;
        const bool known = entry.lut != nullptr || !entry.error.empty();
        if (!known || !exists || time != entry.time || bytes != entry.bytes) {
            CubeLutResult r = loadCubeLut(utf8Path);
            entry.lut = std::move(r.lut);
            entry.error = std::move(r.error);
            entry.time = exists ? time : std::filesystem::file_time_type{};
            entry.bytes = bytes;
        }
        entry.checked = now;
    }
    if (error != nullptr)
        *error = entry.error;
    return entry.lut;
}

std::uint16_t floatToHalfBits(float value)
{
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    const std::uint32_t sign = (bits >> 16) & 0x8000u;
    const std::uint32_t magnitude = bits & 0x7fffffffu;
    if (magnitude >= 0x7f800000u)  // infinito o NaN
        return static_cast<std::uint16_t>(sign | (magnitude > 0x7f800000u ? 0x7e00u : 0x7c00u));
    if (magnitude >= 0x477ff000u)  // troppo grande: infinito
        return static_cast<std::uint16_t>(sign | 0x7c00u);
    if (magnitude < 0x33000001u)  // troppo piccolo: zero
        return static_cast<std::uint16_t>(sign);
    if (magnitude < 0x38800000u) {  // sub-normale in mezza precisione
        const int shift = 126 - static_cast<int>(magnitude >> 23);
        const std::uint32_t mantissa = (magnitude & 0x7fffffu) | 0x800000u;
        std::uint32_t half = mantissa >> (shift - 1);
        half = (half + 1) >> 1;  // arrotonda
        return static_cast<std::uint16_t>(sign | half);
    }
    std::uint32_t half = ((magnitude - 0x38000000u) >> 13);
    const std::uint32_t rest = magnitude & 0x1fffu;
    if (rest > 0x1000u || (rest == 0x1000u && (half & 1u)))
        ++half;  // arrotonda al più vicino (pari nei pareggi)
    return static_cast<std::uint16_t>(sign | half);
}

}  // namespace editor::core
