#include "database.hpp"
#include "image_export.hpp"
#include "mandelbrot.hpp"

#include <sqlite3.h>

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

class SqliteHandle {
public:
    explicit SqliteHandle(const std::filesystem::path& dbPath) : db_(nullptr) {
        const std::string utf8 = mandelbrot_db::pathToUtf8(dbPath);
        if (sqlite3_open(utf8.c_str(), &db_) != SQLITE_OK) {
            const std::string err = db_ ? sqlite3_errmsg(db_) : "erro desconhecido";
            if (db_ != nullptr) {
                sqlite3_close(db_);
                db_ = nullptr;
            }
            throw std::runtime_error("Falha ao abrir SQLite no teste: " + err);
        }
    }

    ~SqliteHandle() {
        if (db_ != nullptr) {
            sqlite3_close(db_);
        }
    }

    SqliteHandle(const SqliteHandle&) = delete;
    SqliteHandle& operator=(const SqliteHandle&) = delete;

    sqlite3* get() const {
        return db_;
    }

    int queryInt(const char* sql) const {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("Erro ao preparar consulta: ") +
                                     sqlite3_errmsg(db_));
        }

        int value = 0;
        const int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            value = sqlite3_column_int(stmt, 0);
        } else {
            sqlite3_finalize(stmt);
            throw std::runtime_error("Consulta nao retornou linha esperada.");
        }
        sqlite3_finalize(stmt);
        return value;
    }

    double queryDouble(const char* sql) const {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("Erro ao preparar consulta: ") +
                                     sqlite3_errmsg(db_));
        }

        double value = 0.0;
        const int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            value = sqlite3_column_double(stmt, 0);
        } else {
            sqlite3_finalize(stmt);
            throw std::runtime_error("Consulta nao retornou linha esperada.");
        }
        sqlite3_finalize(stmt);
        return value;
    }

    std::string queryText(const char* sql) const {
        sqlite3_stmt* stmt = nullptr;
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("Erro ao preparar consulta: ") +
                                     sqlite3_errmsg(db_));
        }

        std::string value;
        const int rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            const unsigned char* text = sqlite3_column_text(stmt, 0);
            if (text != nullptr) {
                value = reinterpret_cast<const char*>(text);
            }
        } else {
            sqlite3_finalize(stmt);
            throw std::runtime_error("Consulta nao retornou linha esperada.");
        }
        sqlite3_finalize(stmt);
        return value;
    }

    void exec(const char* sql) const {
        char* errMsg = nullptr;
        const int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errMsg);
        if (rc != SQLITE_OK) {
            const std::string msg = errMsg ? errMsg : sqlite3_errmsg(db_);
            sqlite3_free(errMsg);
            throw std::runtime_error("Erro ao executar SQL no teste: " + msg);
        }
    }

private:
    sqlite3* db_;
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
        expectTrue(opts.saveToDb && !opts.saveToCsv && !opts.showHelp,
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
        const char* argv[] = {
            "mandelbrot", "--no-db", "--db", "foo.db", "--csv", "out.csv"
        };
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(mandelbrot::parseArgs(6, argv, opts, err),
                   "Combinacao valida de flags deve ter sucesso");
        expectTrue(!opts.saveToDb && opts.saveToCsv,
                   "Flags --no-db e --csv nao aplicadas");
        expectTrue(opts.dbPath == std::filesystem::path("foo.db") &&
                       opts.csvPath == std::filesystem::path("out.csv"),
                   "Caminhos de --db e --csv incorretos");
    }

    {
        const char* argv[] = {"mandelbrot", "--db"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(2, argv, opts, err) && !err.str().empty(),
                   "--db sem valor deve falhar");
    }

    {
        const char* argv[] = {"mandelbrot", "--csv"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(2, argv, opts, err) && !err.str().empty(),
                   "--csv sem valor deve falhar");
    }

    {
        const char* argv[] = {"mandelbrot", "--db", ""};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(3, argv, opts, err) && !err.str().empty(),
                   "--db com string vazia deve falhar");
    }

    {
        const char* argv[] = {"mandelbrot", "--desconhecido"};
        mandelbrot::CliOptions opts;
        std::ostringstream err;
        expectTrue(!mandelbrot::parseArgs(2, argv, opts, err) && !err.str().empty(),
                   "Flag desconhecida deve falhar");
    }
}

void testDatabasePersistenceAndUtf8() {
    const std::filesystem::path baseTemp =
        std::filesystem::temp_directory_path() /
        std::filesystem::u8path("mandelbrot_teste_sess\xC3\xA3o");
    TempDirGuard guard(baseTemp);
    const std::filesystem::path dbPath = baseTemp / "resultados.db";

    mandelbrot_db::SessionRecord session;
    session.executedAt = "2026-11-30T18:00:00Z";
    session.hardwareLabel = "CPU-Teste-4T";
    session.width = 64;
    session.height = 48;
    session.maxIter = 200;
    session.numRuns = 2;
    session.hardwareThreads = 4u;
    session.serialAvgMs = 12.5;
    session.expectedChecksum = 123456789ULL;

    session.results.push_back({1u, 12.5, 0.45, 1.0, 1.0, true});
    session.results.push_back({2u, 6.25, 0.25, 2.0, 1.0, true});

    session.runs.push_back({"serial", 1u, 1, 12.3, 123456789ULL, true});
    session.runs.push_back({"serial", 1u, 2, 12.7, 123456789ULL, true});
    session.runs.push_back({"parallel", 2u, 1, 6.1, 123456789ULL, true});
    session.runs.push_back({"parallel", 2u, 2, 6.4, 123456789ULL, true});

    {
        mandelbrot_db::BenchmarkDatabase db(dbPath);
        const int64_t sessionId = db.saveSession(session);
        expectTrue(sessionId > 0, "ID da sessao inserida deve ser positivo");
    }

    SqliteHandle conn(dbPath);
    expectTrue(conn.queryInt("SELECT COUNT(*) FROM benchmark_sessions;") == 1,
               "Deve existir 1 sessao gravada");
    expectTrue(conn.queryText("SELECT hardware_label FROM benchmark_sessions;") == "CPU-Teste-4T",
               "hardware_label gravado nao confere");
    expectTrue(conn.queryInt("SELECT COUNT(*) FROM benchmark_results;") == 2,
               "Devem existir 2 resultados consolidados gravados");
    expectTrue(conn.queryInt("SELECT COUNT(*) FROM benchmark_runs;") == 4,
               "Devem existir 4 execucoes individuais gravadas");
    expectTrue(nearlyEqual(conn.queryDouble(
                               "SELECT std_dev_ms FROM benchmark_results WHERE threads = 2;"),
                           0.25),
               "Valor de std_dev_ms persistido nao confere");

    // Verifica integridade referencial ON DELETE CASCADE
    conn.exec("PRAGMA foreign_keys = ON;");
    conn.exec("DELETE FROM benchmark_sessions;");
    expectTrue(conn.queryInt("SELECT COUNT(*) FROM benchmark_results;") == 0,
               "ON DELETE CASCADE deve limpar benchmark_results");
    expectTrue(conn.queryInt("SELECT COUNT(*) FROM benchmark_runs;") == 0,
               "ON DELETE CASCADE deve limpar benchmark_runs");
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

void testDatabaseLegacyMigration() {
    const std::filesystem::path baseTemp =
        std::filesystem::temp_directory_path() / "mandelbrot_legacy_migration";
    TempDirGuard guard(baseTemp);
    const std::filesystem::path dbPath = baseTemp / "legacy.db";

    // Cria schema legado sem hardware_label e sem std_dev_ms
    {
        SqliteHandle legacyConn(dbPath);
        legacyConn.exec(R"sql(
            CREATE TABLE benchmark_sessions (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                executed_at TEXT NOT NULL,
                width INTEGER NOT NULL,
                height INTEGER NOT NULL,
                max_iter INTEGER NOT NULL,
                num_runs INTEGER NOT NULL,
                hardware_threads INTEGER NOT NULL,
                serial_avg_ms REAL NOT NULL,
                expected_checksum TEXT NOT NULL
            );
            CREATE TABLE benchmark_results (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                session_id INTEGER NOT NULL,
                threads INTEGER NOT NULL,
                avg_time_ms REAL NOT NULL,
                speedup REAL NOT NULL,
                efficiency REAL NOT NULL,
                is_valid INTEGER NOT NULL
            );
            CREATE TABLE benchmark_runs (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                session_id INTEGER NOT NULL,
                mode TEXT NOT NULL,
                threads INTEGER NOT NULL,
                run_index INTEGER NOT NULL,
                elapsed_ms REAL NOT NULL,
                checksum TEXT NOT NULL,
                is_valid INTEGER NOT NULL
            );
            INSERT INTO benchmark_sessions (
                executed_at, width, height, max_iter, num_runs,
                hardware_threads, serial_avg_ms, expected_checksum
            ) VALUES ('2026-11-30T19:00:00Z', 1920, 1080, 2000, 5, 8, 3430.42, '12345');
            INSERT INTO benchmark_results (
                session_id, threads, avg_time_ms, speedup, efficiency, is_valid
            ) VALUES (1, 8, 581.79, 5.90, 0.74, 1);
        )sql");
    }

    // Abre via BenchmarkDatabase (deve migrar sem perder dados) e grava nova sessao
    mandelbrot_db::SessionRecord newSession;
    newSession.executedAt = "2026-12-01T19:00:00Z";
    newSession.hardwareLabel = "AMD Ryzen 7 5800H";
    newSession.width = 1920;
    newSession.height = 1080;
    newSession.maxIter = 2000;
    newSession.numRuns = 5;
    newSession.hardwareThreads = 16u;
    newSession.serialAvgMs = 2500.0;
    newSession.expectedChecksum = 99999ULL;
    newSession.results.push_back({16u, 250.0, 1.25, 10.0, 0.625, true});

    {
        mandelbrot_db::BenchmarkDatabase db(dbPath);
        const int64_t newId = db.saveSession(newSession);
        expectTrue(newId == 2, "Nova sessao apos migracao deve receber id = 2");
    }

    SqliteHandle checkConn(dbPath);
    expectTrue(checkConn.queryInt("SELECT COUNT(*) FROM benchmark_sessions;") == 2,
               "Sessao legada deve ser preservada junto com a nova sessao");
    expectTrue(checkConn.queryText("SELECT hardware_label FROM benchmark_sessions WHERE id = 1;") ==
                   "Nao informado",
               "Sessao legada deve receber hardware_label padrao 'Nao informado'");
    expectTrue(checkConn.queryText("SELECT hardware_label FROM benchmark_sessions WHERE id = 2;") ==
                   "AMD Ryzen 7 5800H",
               "Nova sessao deve manter hardware_label gravado");
    expectTrue(nearlyEqual(checkConn.queryDouble(
                               "SELECT std_dev_ms FROM benchmark_results WHERE session_id = 1;"),
                           0.0),
               "Resultado legado deve receber std_dev_ms = 0.0");
    expectTrue(nearlyEqual(checkConn.queryDouble(
                               "SELECT std_dev_ms FROM benchmark_results WHERE session_id = 2;"),
                           1.25),
               "Novo resultado deve preservar std_dev_ms = 1.25");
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
        {"testDatabasePersistenceAndUtf8", testDatabasePersistenceAndUtf8},
        {"testViewportAspectRatio", testViewportAspectRatio},
        {"testBmpExportFormatAndDeterminism", testBmpExportFormatAndDeterminism},
        {"testParseArgsImageAndHardware", testParseArgsImageAndHardware},
        {"testDatabaseLegacyMigration", testDatabaseLegacyMigration}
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
