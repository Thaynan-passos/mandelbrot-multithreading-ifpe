#include <algorithm>
#include <chrono>
#include <cstdint>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#include "database.hpp"
#include "image_export.hpp"
#include "mandelbrot.hpp"

namespace {

std::string currentIsoTimestamp() {
    const auto now = std::chrono::system_clock::now();
    const std::time_t nowTime = std::chrono::system_clock::to_time_t(now);
    std::tm utcTm{};
#ifdef _WIN32
    gmtime_s(&utcTm, &nowTime);
#else
    gmtime_r(&nowTime, &utcTm);
#endif
    std::ostringstream oss;
    oss << std::put_time(&utcTm, "%Y-%m-%dT%H:%M:%SZ");
    return oss.str();
}

std::string resolveDefaultHardwareLabel(unsigned maxThreads) {
    return "CPU-" + std::to_string(maxThreads) + "T";
}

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
                        const mandelbrot_db::SessionRecord& session) {
    if (csvPath.has_parent_path()) {
        std::filesystem::create_directories(csvPath.parent_path());
    }

    std::ofstream out(csvPath, std::ios::trunc);
    if (!out.is_open()) {
        throw std::runtime_error("Nao foi possivel abrir o arquivo CSV '" +
                                 csvPath.filename().string() + "' para escrita.");
    }

    const std::string escapedHw = escapeCsvField(session.hardwareLabel);
    out << "Hardware,Threads,Tempo_ms,DesvioPadrao_ms,Speedup,Eficiencia,Valido\n";
    out << std::fixed << std::setprecision(2);
    for (const auto& res : session.results) {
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
              << " [--hardware <modelo>] [--db <caminho.db>] [--csv <caminho.csv>]"
              << " [--image <caminho.bmp>] [--no-db] [--help]\n"
              << "  --hardware <modelo>  Identifica a configuracao de hardware (padrao: CPU-<N>T)\n"
              << "  --db <caminho>       Define o arquivo SQLite de saida (padrao: results/mandelbrot_results.db)\n"
              << "  --csv <caminho>      Exporta a tabela consolidada em formato CSV\n"
              << "  --image <caminho>    Exporta a imagem colorida do fractal em BMP 24 bits\n"
              << "  --no-db              Executa o benchmark sem gravar no SQLite\n"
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
    opts.dbPath = mandelbrot::resolveDefaultDbPath();

    if (!mandelbrot::parseArgs(argc, argv, opts, std::cerr)) {
        std::cerr << "Uso: " << argv[0]
                  << " [--hardware <modelo>] [--db <caminho.db>] [--csv <caminho.csv>]"
                  << " [--image <caminho.bmp>] [--no-db] [--help]\n";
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

    mandelbrot_db::SessionRecord session;
    session.executedAt = currentIsoTimestamp();
    session.hardwareLabel = hardwareLabel;
    session.width = cfg.width;
    session.height = cfg.height;
    session.maxIter = cfg.maxIter;
    session.numRuns = mandelbrot::DEFAULT_NUM_RUNS;
    session.hardwareThreads = maxThreads;
    session.expectedChecksum = expectedChecksum;

    // 2. Medicao da Versao Sequencial
    std::vector<double> serialSamples;
    serialSamples.reserve(static_cast<size_t>(mandelbrot::DEFAULT_NUM_RUNS));

    for (int run = 0; run < mandelbrot::DEFAULT_NUM_RUNS; ++run) {
        std::fill(imgSerial.begin(), imgSerial.end(), 0);
        const double elapsed = mandelbrot::timeMs([&]() {
            mandelbrot::mandelbrotSerial(imgSerial, cfg);
        });
        serialSamples.push_back(elapsed);

        const uint64_t runChecksum = mandelbrot::checksum(imgSerial);
        session.runs.push_back({
            "serial",
            1u,
            run + 1,
            elapsed,
            runChecksum,
            runChecksum == expectedChecksum
        });
    }

    const mandelbrot::TimingStats serialStats = mandelbrot::computeTimingStats(serialSamples);
    session.serialAvgMs = serialStats.meanMs;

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

            session.runs.push_back({
                "parallel",
                numThreads,
                run + 1,
                elapsed,
                runChecksum,
                valid
            });
        }

        const mandelbrot::TimingStats parallelStats = mandelbrot::computeTimingStats(parallelSamples);
        const double speedup = mandelbrot::computeSpeedup(serialStats.meanMs, parallelStats.meanMs);
        const double efficiency = mandelbrot::computeEfficiency(speedup, numThreads);

        session.results.push_back({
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

    if (opts.saveToDb) {
        try {
            mandelbrot_db::BenchmarkDatabase db(opts.dbPath);
            const int64_t sessionId = db.saveSession(session);
            std::cout << "\nDados salvos em SQLite: " << opts.dbPath.string()
                      << " (sessao #" << sessionId << ")\n";
        } catch (const std::exception& ex) {
            std::cerr << "\nErro ao salvar dados no SQLite: " << ex.what() << "\n";
            return 1;
        }
    }

    if (opts.saveToCsv) {
        try {
            exportResultsToCsv(opts.csvPath, session);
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
