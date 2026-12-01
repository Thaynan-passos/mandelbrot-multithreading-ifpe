#ifndef MANDELBROT_HPP
#define MANDELBROT_HPP

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <ostream>
#include <string>
#include <thread>
#include <vector>

namespace mandelbrot {

// ============================================================================
// Constantes de Configuracao e Hashing
// ============================================================================
constexpr int DEFAULT_WIDTH = 1920;
constexpr int DEFAULT_HEIGHT = 1080;
constexpr int DEFAULT_MAX_ITER = 2000;
constexpr int DEFAULT_NUM_RUNS = 5;

constexpr double DEFAULT_CENTER_X = -0.6;
constexpr double DEFAULT_CENTER_Y = 0.0;
constexpr double DEFAULT_SCALE = 1.0;
constexpr double DEFAULT_ASPECT_RATIO =
    static_cast<double>(DEFAULT_WIDTH) / static_cast<double>(DEFAULT_HEIGHT);

constexpr double DEFAULT_X_MIN = DEFAULT_CENTER_X - DEFAULT_SCALE * DEFAULT_ASPECT_RATIO;
constexpr double DEFAULT_X_MAX = DEFAULT_CENTER_X + DEFAULT_SCALE * DEFAULT_ASPECT_RATIO;
constexpr double DEFAULT_Y_MIN = DEFAULT_CENTER_Y - DEFAULT_SCALE;
constexpr double DEFAULT_Y_MAX = DEFAULT_CENTER_Y + DEFAULT_SCALE;

constexpr double ESCAPE_RADIUS_SQUARED = 4.0;
constexpr unsigned FALLBACK_HARDWARE_THREADS = 8u;

// Constantes oficiais FNV-1a de 64 bits
constexpr uint64_t FNV1A_OFFSET_BASIS = 14695981039346656037ULL;
constexpr uint64_t FNV1A_PRIME = 1099511628211ULL;

using Image = std::vector<uint16_t>;

struct RenderConfig {
    int width = DEFAULT_WIDTH;
    int height = DEFAULT_HEIGHT;
    int maxIter = DEFAULT_MAX_ITER;
    double xMin = DEFAULT_X_MIN;
    double xMax = DEFAULT_X_MAX;
    double yMin = DEFAULT_Y_MIN;
    double yMax = DEFAULT_Y_MAX;

    static RenderConfig fromViewport(int w, int h, int iter,
                                     double centerX = DEFAULT_CENTER_X,
                                     double centerY = DEFAULT_CENTER_Y,
                                     double scale = DEFAULT_SCALE) {
        const int safeW = std::max(1, w);
        const int safeH = std::max(1, h);
        const int safeIter = std::max(1, iter);
        const double safeScale = (scale > 0.0) ? scale : DEFAULT_SCALE;
        const double aspect = static_cast<double>(safeW) / static_cast<double>(safeH);

        RenderConfig cfg;
        cfg.width = safeW;
        cfg.height = safeH;
        cfg.maxIter = safeIter;
        cfg.xMin = centerX - safeScale * aspect;
        cfg.xMax = centerX + safeScale * aspect;
        cfg.yMin = centerY - safeScale;
        cfg.yMax = centerY + safeScale;
        return cfg;
    }
};

struct TimingStats {
    double meanMs = 0.0;
    double stdDevMs = 0.0;
    double minMs = 0.0;
    double maxMs = 0.0;
};

struct CliOptions {
    std::filesystem::path dbPath;
    std::filesystem::path csvPath;
    std::filesystem::path imagePath;
    std::string hardwareLabel;
    bool saveToDb = true;
    bool saveToCsv = false;
    bool saveImage = false;
    bool showHelp = false;
};

// ============================================================================
// Funcoes Puras de Calculo do Conjunto de Mandelbrot
// ============================================================================
inline uint16_t mandelbrotPoint(double cr, double ci, int maxIter = DEFAULT_MAX_ITER) {
    double zr = 0.0;
    double zi = 0.0;
    int n = 0;

    while (n < maxIter && (zr * zr + zi * zi) <= ESCAPE_RADIUS_SQUARED) {
        const double tmp = zr * zr - zi * zi + cr;
        zi = 2.0 * zr * zi + ci;
        zr = tmp;
        ++n;
    }

    return static_cast<uint16_t>(n);
}

inline void computeRow(int y, Image& img, const RenderConfig& cfg = RenderConfig{}) {
    if (y < 0 || y >= cfg.height || cfg.width <= 0 || cfg.height <= 0) {
        return;
    }

    const double ci = (cfg.height <= 1)
                          ? cfg.yMin
                          : cfg.yMin + (cfg.yMax - cfg.yMin) * static_cast<double>(y) /
                                           static_cast<double>(cfg.height - 1);

    const size_t rowOffset = static_cast<size_t>(y) * static_cast<size_t>(cfg.width);
    for (int x = 0; x < cfg.width; ++x) {
        const double cr = (cfg.width <= 1)
                              ? cfg.xMin
                              : cfg.xMin + (cfg.xMax - cfg.xMin) * static_cast<double>(x) /
                                               static_cast<double>(cfg.width - 1);
        img[rowOffset + static_cast<size_t>(x)] = mandelbrotPoint(cr, ci, cfg.maxIter);
    }
}

inline void mandelbrotSerial(Image& img, const RenderConfig& cfg = RenderConfig{}) {
    for (int y = 0; y < cfg.height; ++y) {
        computeRow(y, img, cfg);
    }
}

inline void mandelbrotParallel(Image& img, unsigned numThreads,
                               const RenderConfig& cfg = RenderConfig{}) {
    const unsigned effectiveThreads = std::max(1u, numThreads);
    std::atomic<int> nextRow{0};

    auto worker = [&]() {
        for (;;) {
            const int y = nextRow.fetch_add(1, std::memory_order_relaxed);
            if (y >= cfg.height) {
                break;
            }
            computeRow(y, img, cfg);
        }
    };

    std::vector<std::thread> pool;
    pool.reserve(effectiveThreads);
    for (unsigned t = 0; t < effectiveThreads; ++t) {
        pool.emplace_back(worker);
    }
    for (auto& th : pool) {
        th.join();
    }
}

// ============================================================================
// Medicao, Checksum (FNV-1a 64 bits) e Estatisticas
// ============================================================================
template <typename F>
double timeMs(F&& f) {
    const auto t0 = std::chrono::steady_clock::now();
    f();
    const auto t1 = std::chrono::steady_clock::now();
    return std::chrono::duration<double, std::milli>(t1 - t0).count();
}

inline uint64_t checksum(const Image& img) {
    uint64_t hash = FNV1A_OFFSET_BASIS;
    for (uint16_t v : img) {
        hash ^= static_cast<uint8_t>(v & 0xFFu);
        hash *= FNV1A_PRIME;
        hash ^= static_cast<uint8_t>((v >> 8) & 0xFFu);
        hash *= FNV1A_PRIME;
    }
    return hash;
}

inline TimingStats computeTimingStats(const std::vector<double>& samples) {
    TimingStats stats;
    if (samples.empty()) {
        return stats;
    }

    double sum = 0.0;
    double minVal = samples.front();
    double maxVal = samples.front();

    for (double val : samples) {
        sum += val;
        if (val < minVal) {
            minVal = val;
        }
        if (val > maxVal) {
            maxVal = val;
        }
    }

    const double count = static_cast<double>(samples.size());
    const double mean = sum / count;

    double sumSqDiff = 0.0;
    for (double val : samples) {
        const double diff = val - mean;
        sumSqDiff += diff * diff;
    }

    stats.meanMs = mean;
    stats.stdDevMs = std::sqrt(sumSqDiff / count);
    stats.minMs = minVal;
    stats.maxMs = maxVal;
    return stats;
}

inline double computeSpeedup(double serialMs, double parallelMs) {
    if (serialMs <= 0.0 || parallelMs <= 0.0) {
        return 0.0;
    }
    return serialMs / parallelMs;
}

inline double computeEfficiency(double speedup, unsigned numThreads) {
    if (numThreads == 0u) {
        return 0.0;
    }
    return speedup / static_cast<double>(numThreads);
}

inline std::vector<unsigned> buildThreadCounts(unsigned maxThreads) {
    const unsigned effectiveMax = std::max(1u, maxThreads);
    std::vector<unsigned> threadCounts;
    for (unsigned t = 1u; t < effectiveMax; t *= 2u) {
        threadCounts.push_back(t);
    }
    if (threadCounts.empty() || threadCounts.back() != effectiveMax) {
        threadCounts.push_back(effectiveMax);
    }
    return threadCounts;
}

// ============================================================================
// Utilitarios de CLI e Caminho
// ============================================================================
inline std::filesystem::path resolveDefaultDbPath() {
    namespace fs = std::filesystem;
    if (fs::is_directory("results")) {
        return fs::path("results") / "mandelbrot_results.db";
    }
    if (fs::is_directory("../results")) {
        return fs::path("../results") / "mandelbrot_results.db";
    }
    return fs::path("results") / "mandelbrot_results.db";
}

inline bool isValidCliPathValue(const std::string& value) {
    return !value.empty() && value.find('\0') == std::string::npos;
}

inline bool parseArgs(int argc, const char* const argv[], CliOptions& opts,
                      std::ostream& errOut) {
    for (int i = 1; i < argc; ++i) {
        if (argv[i] == nullptr) {
            continue;
        }
        const std::string arg = argv[i];

        if (arg == "--help" || arg == "-h") {
            opts.showHelp = true;
            return true;
        }
        if (arg == "--no-db") {
            opts.saveToDb = false;
            continue;
        }
        if (arg == "--db") {
            if (i + 1 >= argc || argv[i + 1] == nullptr) {
                errOut << "Erro: o parametro --db exige um caminho de arquivo.\n";
                return false;
            }
            const std::string pathValue = argv[++i];
            if (!isValidCliPathValue(pathValue)) {
                errOut << "Erro: o caminho informado para --db e invalido ou vazio.\n";
                return false;
            }
            opts.dbPath = std::filesystem::u8path(pathValue);
            continue;
        }
        if (arg == "--csv") {
            if (i + 1 >= argc || argv[i + 1] == nullptr) {
                errOut << "Erro: o parametro --csv exige um caminho de arquivo.\n";
                return false;
            }
            const std::string pathValue = argv[++i];
            if (!isValidCliPathValue(pathValue)) {
                errOut << "Erro: o caminho informado para --csv e invalido ou vazio.\n";
                return false;
            }
            opts.csvPath = std::filesystem::u8path(pathValue);
            opts.saveToCsv = true;
            continue;
        }
        if (arg == "--image") {
            if (i + 1 >= argc || argv[i + 1] == nullptr) {
                errOut << "Erro: o parametro --image exige um caminho de arquivo.\n";
                return false;
            }
            const std::string pathValue = argv[++i];
            if (!isValidCliPathValue(pathValue)) {
                errOut << "Erro: o caminho informado para --image e invalido ou vazio.\n";
                return false;
            }
            opts.imagePath = std::filesystem::u8path(pathValue);
            opts.saveImage = true;
            continue;
        }
        if (arg == "--hardware") {
            if (i + 1 >= argc || argv[i + 1] == nullptr) {
                errOut << "Erro: o parametro --hardware exige um nome de configuracao.\n";
                return false;
            }
            const std::string labelValue = argv[++i];
            if (!isValidCliPathValue(labelValue)) {
                errOut << "Erro: o rotulo informado para --hardware e invalido ou vazio.\n";
                return false;
            }
            opts.hardwareLabel = labelValue;
            continue;
        }

        errOut << "Parametro desconhecido: " << arg << "\n";
        return false;
    }
    return true;
}

} // namespace mandelbrot

#endif // MANDELBROT_HPP
