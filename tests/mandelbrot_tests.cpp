#include "image_export.hpp"
#include "mandelbrot.hpp"

#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>
#include <vector>

namespace {

constexpr double EPSILON = 1e-6;

void expectTrue(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error("Falha na assercao: " + message);
    }
}

bool nearlyEqual(double a, double b, double tol = EPSILON) {
    return std::fabs(a - b) <= tol;
}

class TempDirGuard {
public:
    explicit TempDirGuard(std::filesystem::path dir) : dir_(std::move(dir)) {
        std::filesystem::create_directories(dir_);
    }

    ~TempDirGuard() {
        std::error_code ec;
        std::filesystem::remove_all(dir_, ec);
    }

    TempDirGuard(const TempDirGuard&) = delete;
    TempDirGuard& operator=(const TempDirGuard&) = delete;

    const std::filesystem::path& path() const {
        return dir_;
    }

private:
    std::filesystem::path dir_;
};

void testMandelbrotPoint() {
    expectTrue(mandelbrot::mandelbrotPoint(0.0, 0.0, 100) == 100,
               "Origem (0,0) deve atingir maxIter");
    expectTrue(mandelbrot::mandelbrotPoint(2.5, 0.0, 100) == 1,
               "Ponto fora do raio de escape (2.5,0) deve divergir na 1a iteracao");
    expectTrue(mandelbrot::mandelbrotPoint(0.0, 0.0, 0) == 0,
               "maxIter igual a 0 deve retornar 0");
    expectTrue(mandelbrot::mandelbrotPoint(-2.0, 0.0, 100) == 100,
               "Ponto (-2,0) pertence ao conjunto e deve atingir maxIter");
    expectTrue(mandelbrot::mandelbrotPoint(1.0, 1.0, 100) == 2,
               "Ponto (1,1) deve divergir exatamente em 2 iteracoes");
}

void testSerialVsParallelEquivalence() {
    mandelbrot::RenderConfig cfg;
    cfg.width = 64;
    cfg.height = 48;
    cfg.maxIter = 200;

    const size_t totalPixels =
        static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);
    mandelbrot::Image serialImg(totalPixels, 0);
    mandelbrot::mandelbrotSerial(serialImg, cfg);
    const uint64_t expectedHash = mandelbrot::checksum(serialImg);

    const std::vector<unsigned> threadConfigs = {0u, 1u, 2u, 4u, 8u};
    for (unsigned threads : threadConfigs) {
        mandelbrot::Image parallelImg(totalPixels, 0);
        mandelbrot::mandelbrotParallel(parallelImg, threads, cfg);

        expectTrue(parallelImg == serialImg,
                   "Imagem paralela divergiu da sequencial para " +
                       std::to_string(threads) + " thread(s)");
        expectTrue(mandelbrot::checksum(parallelImg) == expectedHash,
                   "Checksum paralelo divergiu para " +
                       std::to_string(threads) + " thread(s)");
    }
}

void testChecksumProperties() {
    mandelbrot::Image imgA = {0, 1, 255, 256, 2000};
    const uint64_t hashA1 = mandelbrot::checksum(imgA);
    const uint64_t hashA2 = mandelbrot::checksum(imgA);
    expectTrue(hashA1 == hashA2, "Checksum deve ser deterministico");

    mandelbrot::Image imgLowByteChanged = imgA;
    imgLowByteChanged[0] = 1;
    expectTrue(mandelbrot::checksum(imgLowByteChanged) != hashA1,
               "Alteracao no byte baixo deve alterar o checksum");

    mandelbrot::Image imgHighByteChanged = imgA;
    imgHighByteChanged[3] = 512; // Altera byte alto mantendo byte baixo 0
    expectTrue(mandelbrot::checksum(imgHighByteChanged) != hashA1,
               "Alteracao no byte alto deve alterar o checksum");
}

void testStatsAndZeroDivisionGuard() {
    const mandelbrot::TimingStats emptyStats = mandelbrot::computeTimingStats({});
    expectTrue(nearlyEqual(emptyStats.meanMs, 0.0) &&
                   nearlyEqual(emptyStats.stdDevMs, 0.0) &&
                   nearlyEqual(emptyStats.minMs, 0.0) &&
                   nearlyEqual(emptyStats.maxMs, 0.0),
               "Estatisticas de vetor vazio devem ser zero");

    const mandelbrot::TimingStats stats =
        mandelbrot::computeTimingStats({10.0, 20.0, 30.0});
    expectTrue(nearlyEqual(stats.meanMs, 20.0), "Media deve ser 20.0");
    expectTrue(nearlyEqual(stats.minMs, 10.0), "Minimo deve ser 10.0");
    expectTrue(nearlyEqual(stats.maxMs, 30.0), "Maximo deve ser 30.0");
    expectTrue(nearlyEqual(stats.stdDevMs, std::sqrt(200.0 / 3.0)),
               "Desvio padrao populacional deve corresponder a sqrt(200/3)");

    expectTrue(nearlyEqual(mandelbrot::computeSpeedup(100.0, 25.0), 4.0),
               "Speedup normal deve ser 4.0");
    expectTrue(nearlyEqual(mandelbrot::computeSpeedup(100.0, 0.0), 0.0),
               "Speedup com tempo paralelo zero deve retornar 0.0");
    expectTrue(nearlyEqual(mandelbrot::computeSpeedup(-5.0, 10.0), 0.0),
               "Speedup com tempo serial negativo deve retornar 0.0");

    expectTrue(nearlyEqual(mandelbrot::computeEfficiency(4.0, 8u), 0.5),
               "Eficiencia normal deve ser 0.5");
    expectTrue(nearlyEqual(mandelbrot::computeEfficiency(4.0, 0u), 0.0),
               "Eficiencia com 0 threads deve retornar 0.0");
}

void testBuildThreadCounts() {
    expectTrue(mandelbrot::buildThreadCounts(0u) == std::vector<unsigned>({1u}),
               "maxThreads=0 deve gerar {1}");
    expectTrue(mandelbrot::buildThreadCounts(1u) == std::vector<unsigned>({1u}),
               "maxThreads=1 deve gerar {1}");
    expectTrue(mandelbrot::buildThreadCounts(4u) == std::vector<unsigned>({1u, 2u, 4u}),
               "maxThreads=4 deve gerar {1, 2, 4}");
    expectTrue(mandelbrot::buildThreadCounts(8u) == std::vector<unsigned>({1u, 2u, 4u, 8u}),
               "maxThreads=8 deve gerar {1, 2, 4, 8}");
    expectTrue(mandelbrot::buildThreadCounts(20u) ==
                   std::vector<unsigned>({1u, 2u, 4u, 8u, 16u, 20u}),
               "maxThreads=20 deve gerar {1, 2, 4, 8, 16, 20}");
}

void testParseArgs() {
    {
        const char* argv[] = {"mandelbrot"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(mandelbrot::parseArgs(1, argv, opts, err),
                   "Sem argumentos deve ter sucesso");
        expectTrue(!opts.saveToCsv && !opts.showHelp,
                   "Opcoes padrao incorretas");
    }

    {
        const char* argv[] = {"mandelbrot", "--help"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(mandelbrot::parseArgs(2, argv, opts, err) && opts.showHelp,
                   "--help deve ativar showHelp");
    }

    {
        const char* argv[] = {"mandelbrot", "-h"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(mandelbrot::parseArgs(2, argv, opts, err) && opts.showHelp,
                   "-h deve ativar showHelp");
    }

    {
        const char* argv[] = {"mandelbrot", "--csv", "out.csv"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(mandelbrot::parseArgs(3, argv, opts, err),
                   "A exportacao CSV deve ter sucesso");
        expectTrue(opts.saveToCsv &&
                       opts.csvPath == std::filesystem::path("out.csv"),
                   "Caminho de --csv incorreto");
    }

    {
        const char* argv[] = {"mandelbrot", "--csv"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(2, argv, opts, err) && !err.str().empty(),
                   "--csv sem valor deve falhar");
    }

    {
        const char* argv[] = {"mandelbrot", "--db"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(2, argv, opts, err) && !err.str().empty(),
                   "A flag removida --db deve ser rejeitada");
    }
}

std::vector<uint8_t> readBinaryFile(const std::filesystem::path& filePath) {
    std::ifstream in(filePath, std::ios::binary);
    expectTrue(in.is_open(), "Nao foi possivel abrir arquivo binario para leitura no teste");
    return std::vector<uint8_t>(std::istreambuf_iterator<char>(in),
                                std::istreambuf_iterator<char>());
}

void testViewportAspectRatio() {
    const mandelbrot::RenderConfig fullHd =
        mandelbrot::RenderConfig::fromViewport(1920, 1080, 2000);
    const double ratioFullHd =
        (fullHd.xMax - fullHd.xMin) / (fullHd.yMax - fullHd.yMin);
    expectTrue(nearlyEqual(ratioFullHd, 1920.0 / 1080.0),
               "Proporcao 1920x1080 deve corresponder a 16:9");

    const mandelbrot::RenderConfig zoomed =
        mandelbrot::RenderConfig::fromViewport(1280, 720, 500, -0.75, 0.1, 0.5);
    expectTrue(nearlyEqual(zoomed.yMin, -0.4) && nearlyEqual(zoomed.yMax, 0.6),
               "Limites verticais do zoom nao conferem");
    const double ratioHd =
        (zoomed.xMax - zoomed.xMin) / (zoomed.yMax - zoomed.yMin);
    expectTrue(nearlyEqual(ratioHd, 1280.0 / 720.0),
               "Proporcao 1280x720 deve corresponder a 16:9");

    const mandelbrot::RenderConfig clamped =
        mandelbrot::RenderConfig::fromViewport(0, -10, 0, 0.0, 0.0, -2.0);
    expectTrue(clamped.width == 1 && clamped.height == 1 && clamped.maxIter == 1,
               "Dimensoes e iteracoes nao positivas devem ser ajustadas para 1");
    expectTrue(nearlyEqual(clamped.yMax - clamped.yMin, 2.0 * mandelbrot::DEFAULT_SCALE),
               "Escala nao positiva deve recorrer a DEFAULT_SCALE");
}

void testBmpExportFormatAndDeterminism() {
    const std::filesystem::path baseTemp =
        std::filesystem::temp_directory_path() / "mandelbrot_bmp_tests";
    TempDirGuard guard(baseTemp);

    // 1. Verifica cabecalho, padding (5x3 -> row=15 bytes, padded=16 bytes) e pixel interior preto
    const std::filesystem::path smallBmp = baseTemp / "small.bmp";
    mandelbrot::Image smallImg(5 * 3, 10);
    smallImg[0] = 50; // (x=0, y=0) = interior -> ultima linha no BMP bottom-up
    mandelbrot_img::exportBmp24(smallBmp, smallImg, 5, 3, 50);

    const std::vector<uint8_t> smallBytes = readBinaryFile(smallBmp);
    expectTrue(smallBytes.size() == 54 + 16 * 3,
               "Tamanho do BMP 5x3 com padding de 4 bytes deve ser 102 bytes");
    expectTrue(smallBytes[0] == static_cast<uint8_t>('B') &&
                   smallBytes[1] == static_cast<uint8_t>('M'),
               "Assinatura BM invalida no cabecalho BMP");

    const size_t topRowOffset = 54 + 2 * 16; // Linha y=0 fica no topo (ultima gravada)
    expectTrue(smallBytes[topRowOffset] == 0 &&
                   smallBytes[topRowOffset + 1] == 0 &&
                   smallBytes[topRowOffset + 2] == 0,
               "Pixel no interior do conjunto deve ser preto (0,0,0)");
    expectTrue(smallBytes[topRowOffset + 3] != 0 ||
                   smallBytes[topRowOffset + 4] != 0 ||
                   smallBytes[topRowOffset + 5] != 0,
               "Pixel fora do conjunto deve receber cor da paleta LUT");

    // 2. Verifica determinismo bit-a-bit entre execucao com 1 e 4 threads
    const mandelbrot::RenderConfig cfg =
        mandelbrot::RenderConfig::fromViewport(32, 24, 200);
    const size_t totalPixels = static_cast<size_t>(cfg.width) * static_cast<size_t>(cfg.height);

    mandelbrot::Image img1(totalPixels, 0);
    mandelbrot::Image img4(totalPixels, 0);
    mandelbrot::mandelbrotParallel(img1, 1u, cfg);
    mandelbrot::mandelbrotParallel(img4, 4u, cfg);

    const std::filesystem::path bmp1Path = baseTemp / "fractal_1t.bmp";
    const std::filesystem::path bmp4Path = baseTemp / "fractal_4t.bmp";
    mandelbrot_img::exportBmp24(bmp1Path, img1, cfg.width, cfg.height, cfg.maxIter);
    mandelbrot_img::exportBmp24(bmp4Path, img4, cfg.width, cfg.height, cfg.maxIter);

    expectTrue(readBinaryFile(bmp1Path) == readBinaryFile(bmp4Path),
               "BMP exportado deve ser identico byte a byte independente do numero de threads");
}

void testParseArgsImageAndHardware() {
    {
        const char* argv[] = {
            "mandelbrot", "--image", "fractal.bmp", "--hardware", "Intel Core i7-12700H"
        };
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(mandelbrot::parseArgs(5, argv, opts, err),
                   "Flags --image e --hardware validas devem ter sucesso");
        expectTrue(opts.saveImage &&
                       opts.imagePath == std::filesystem::path("fractal.bmp") &&
                       opts.hardwareLabel == "Intel Core i7-12700H",
                   "Valores de --image e --hardware nao foram armazenados corretamente");
    }

    {
        const char* argv[] = {"mandelbrot", "--image"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(2, argv, opts, err) && !err.str().empty(),
                   "--image sem valor deve falhar");
    }

    {
        const char* argv[] = {"mandelbrot", "--image", ""};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(3, argv, opts, err) && !err.str().empty(),
                   "--image vazio deve falhar");
    }

    {
        const char* argv[] = {"mandelbrot", "--hardware"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(2, argv, opts, err) && !err.str().empty(),
                   "--hardware sem valor deve falhar");
    }

    {
        const char* argv[] = {"mandelbrot", "--hardware", ""};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(3, argv, opts, err) && !err.str().empty(),
                   "--hardware vazio deve falhar");
    }
}

} // namespace

int main() {
    struct TestCase {
        const char* name;
        void (*fn)();
    };

    const std::vector<TestCase> tests = {
        {"testMandelbrotPoint", testMandelbrotPoint},
        {"testSerialVsParallelEquivalence", testSerialVsParallelEquivalence},
        {"testChecksumProperties", testChecksumProperties},
        {"testStatsAndZeroDivisionGuard", testStatsAndZeroDivisionGuard},
        {"testBuildThreadCounts", testBuildThreadCounts},
        {"testParseArgs", testParseArgs},
        {"testViewportAspectRatio", testViewportAspectRatio},
        {"testBmpExportFormatAndDeterminism", testBmpExportFormatAndDeterminism},
        {"testParseArgsImageAndHardware", testParseArgsImageAndHardware}
    };

    int passed = 0;
    int failed = 0;

    for (const auto& test : tests) {
        try {
            test.fn();
            std::cout << "[PASSOU] " << test.name << "\n";
            ++passed;
        } catch (const std::exception& ex) {
            std::cerr << "[FALHOU] " << test.name << ": " << ex.what() << "\n";
            ++failed;
        }
    }

    std::cout << "\nResumo: " << passed << " passaram, " << failed << " falharam.\n";
    return failed == 0 ? 0 : 1;
}
