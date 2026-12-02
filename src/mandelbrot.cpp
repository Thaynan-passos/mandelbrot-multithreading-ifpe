#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "image_export.hpp"
#include "mandelbrot.hpp"

namespace {

std::string resolveDefaultHardwareLabel(unsigned maxThreads) {
    return "CPU-" + std::to_string(maxThreads) + "T";
}

struct ThreadResult {
    unsigned threads = 1;
    double avgTimeMs = 0.0;
    double stdDevMs = 0.0;
    double speedup = 0.0;
    double efficiency = 0.0;
    bool isValid = false;
};

std::string escapeCsvField(const std::string& field) {
    const bool needsQuotes =
        field.find(',') != std::string::npos ||
        field.find('"') != std::string::npos ||
        field.find('\n') != std::string::npos ||
        field.find('\r') != std::string::npos;

    if (!needsQuotes) {
        return field;
    }

    std::string escaped;
    escaped.reserve(field.size() + 2);
    escaped.push_back('"');
    for (char ch : field) {
        if (ch == '"') {
            escaped.push_back('"');
        }
        escaped.push_back(ch);
    }
    escaped.push_back('"');
    return escaped;
}

void exportResultsToCsv(const std::filesystem::path& csvPath,
                        const std::string& hardwareLabel,
                        const std::vector<ThreadResult>& results) {
    if (csvPath.has_parent_path()) {
        std::filesystem::create_directories(csvPath.parent_path());
    }

    std::ofstream out(csvPath, std::ios::trunc);
    if (!out.is_open()) {
        throw std::runtime_error("Nao foi possivel abrir o arquivo CSV '" +
                                 csvPath.filename().string() + "' para escrita.");
    }

    const std::string escapedHw = escapeCsvField(hardwareLabel);
    out << "Hardware,Threads,Tempo_ms,DesvioPadrao_ms,Speedup,Eficiencia,Valido\n";
    out << std::fixed << std::setprecision(2);
    for (const auto& res : results) {
        out << escapedHw << ','
            << res.threads << ','
            << res.avgTimeMs << ','
            << res.stdDevMs << ','
            << res.speedup << ','
            << res.efficiency << ','
            << (res.isValid ? "sim" : "nao") << '\n';
    }

    if (!out.good()) {
        throw std::runtime_error("Erro ao gravar os dados no arquivo CSV '" +
                                 csvPath.filename().string() + "'.");
    }
}

void printUsage(const char* programName) {
    std::cout << "Uso: " << programName
              << " [--hardware <modelo>] [--csv <caminho.csv>]"
              << " [--image <caminho.bmp>] [--help]\n"
              << "  --hardware <modelo>  Identifica a configuracao de hardware (padrao: CPU-<N>T)\n"
              << "  --csv <caminho>      Exporta a tabela consolidada em formato CSV\n"
              << "  --image <caminho>    Exporta a imagem colorida do fractal em BMP 24 bits\n"
              << "  --help, -h           Exibe esta ajuda\n";
}

} // namespace

int main(int argc, char* argv[]) {
    const mandelbrot::RenderConfig cfg = mandelbrot::RenderConfig::fromViewport(
        mandelbrot::DEFAULT_WIDTH,
        mandelbrot::DEFAULT_HEIGHT,
        mandelbrot::DEFAULT_MAX_ITER
    );

    mandelbrot::CliOptions opts;

    if (!mandelbrot::parseArgs(argc, argv, opts, std::cerr)) {
        std::cerr << "Uso: " << argv[0]
                  << " [--hardware <modelo>] [--csv <caminho.csv>]"
                  << " [--image <caminho.bmp>] [--help]\n";
        return 1;
    }
    if (opts.showHelp) {
        printUsage(argv[0]);
        return 0;
    }

    const size_t totalPixels =
        static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
    mandelbrot::Image imgSerial(totalPixels, 0);
    mandelbrot::Image imgParallel(totalPixels, 0);

    unsigned maxThreads = std::thread::hardware_concurrency();
    if (maxThreads == 0u) {
        maxThreads = mandelbrot::FALLBACK_HARDWARE_THREADS;
    }

    const std::string hardwareLabel =
        opts.hardwareLabel.empty() ? resolveDefaultHardwareLabel(maxThreads) : opts.hardwareLabel;

    std::cout << "===========================================================================\n";
    std::cout << "BENCHMARK CONJUNTO DE MANDELBROT (C++17)\n";
    std::cout << "Hardware: " << hardwareLabel << "\n";
    std::cout << "Resolucao: " << cfg.width << "x" << cfg.height
              << " | MAX_ITER: " << cfg.maxIter << "\n";
    std::cout << "Dominio complexo: Re [" << cfg.xMin << ", " << cfg.xMax
              << "] | Im [" << cfg.yMin << ", " << cfg.yMax << "]\n";
    std::cout << "Threads logicas detectadas (hardware_concurrency): " << maxThreads << "\n";
    std::cout << "Execucoes por configuracao: " << mandelbrot::DEFAULT_NUM_RUNS << "\n";
    std::cout << "===========================================================================\n\n";

    // 1. Aquecimento (Warmup) para estabilizar cache e clock da CPU
    std::cout << "Executando aquecimento (warmup)...\n";
    mandelbrot::mandelbrotSerial(imgSerial, cfg);
    const uint64_t expectedChecksum = mandelbrot::checksum(imgSerial);

    std::vector<ThreadResult> results;

    // 2. Medicao da Versao Sequencial
    std::vector<double> serialSamples;
    serialSamples.reserve(static_cast<size_t>(mandelbrot::DEFAULT_NUM_RUNS));

    for (int run = 0; run < mandelbrot::DEFAULT_NUM_RUNS; ++run) {
        std::fill(imgSerial.begin(), imgSerial.end(), 0);
        const double elapsed = mandelbrot::timeMs([&]() {
            mandelbrot::mandelbrotSerial(imgSerial, cfg);
        });
        serialSamples.push_back(elapsed);

    }

    const mandelbrot::TimingStats serialStats = mandelbrot::computeTimingStats(serialSamples);

    std::cout << std::fixed << std::setprecision(2);
    std::cout << "\nTempo medio da versao sequencial: " << serialStats.meanMs
              << " ms (desvio padrao: " << serialStats.stdDevMs << " ms)\n";
    std::cout << "Checksum de referencia (FNV-1a): " << expectedChecksum << "\n\n";

    // 3. Definicao da lista de threads a testar (1, 2, 4, 8... ate maxThreads)
    const std::vector<unsigned> threadCounts = mandelbrot::buildThreadCounts(maxThreads);

    // Cabecalho da Tabela 2
    std::cout << "---------------------------------------------------------------------------\n";
    std::cout << std::left
              << std::setw(10) << "Threads"
              << std::setw(18) << "Tempo medio (ms)"
              << std::setw(13) << "Desvio (ms)"
              << std::setw(14) << "Speedup (S)"
              << std::setw(15) << "Eficiencia (E)"
              << "Correto\n";
    std::cout << "---------------------------------------------------------------------------\n";

    // 4. Medicao da Versao Concorrente
    for (unsigned numThreads : threadCounts) {
        std::vector<double> parallelSamples;
        parallelSamples.reserve(static_cast<size_t>(mandelbrot::DEFAULT_NUM_RUNS));
        bool allCorrect = true;

        for (int run = 0; run < mandelbrot::DEFAULT_NUM_RUNS; ++run) {
            std::fill(imgParallel.begin(), imgParallel.end(), 0);
            const double elapsed = mandelbrot::timeMs([&]() {
                mandelbrot::mandelbrotParallel(imgParallel, numThreads, cfg);
            });
            parallelSamples.push_back(elapsed);

            // Verifica integridade a cada execucao
            const uint64_t runChecksum = mandelbrot::checksum(imgParallel);
            const bool valid = (runChecksum == expectedChecksum);
            if (!valid) {
                allCorrect = false;
            }

        }

        const mandelbrot::TimingStats parallelStats = mandelbrot::computeTimingStats(parallelSamples);
        const double speedup = mandelbrot::computeSpeedup(serialStats.meanMs, parallelStats.meanMs);
        const double efficiency = mandelbrot::computeEfficiency(speedup, numThreads);

        results.push_back({
            numThreads,
            parallelStats.meanMs,
            parallelStats.stdDevMs,
            speedup,
            efficiency,
            allCorrect
        });

        std::cout << std::left
                  << std::setw(10) << numThreads
                  << std::setw(18) << parallelStats.meanMs
                  << std::setw(13) << parallelStats.stdDevMs
                  << std::setw(14) << speedup
                  << std::setw(15) << efficiency
                  << (allCorrect ? "sim" : "NAO") << "\n";
    }
    std::cout << "---------------------------------------------------------------------------\n";

    if (opts.saveToCsv) {
        try {
            exportResultsToCsv(opts.csvPath, hardwareLabel, results);
            std::cout << "Dados exportados em CSV: " << opts.csvPath.string() << "\n";
        } catch (const std::exception& ex) {
            std::cerr << "\nErro ao exportar CSV: " << ex.what() << "\n";
            return 1;
        }
    }

    if (opts.saveImage) {
        try {
            mandelbrot_img::exportBmp24(opts.imagePath, imgParallel,
                                        cfg.width, cfg.height, cfg.maxIter);
            std::cout << "Imagem do fractal exportada em BMP: "
                      << opts.imagePath.string() << "\n";
        } catch (const std::exception& ex) {
            std::cerr << "\nErro ao exportar imagem BMP: " << ex.what() << "\n";
            return 1;
        }
    }

    return 0;
}
