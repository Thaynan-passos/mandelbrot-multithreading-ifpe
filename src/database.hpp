#ifndef MANDELBROT_DATABASE_HPP
#define MANDELBROT_DATABASE_HPP

#include <sqlite3.h>

#include <cstdint>
#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

namespace mandelbrot_db {

struct RunRecord {
    std::string mode; // "serial" ou "parallel"
    unsigned threads = 1;
    int runIndex = 0;
    double elapsedMs = 0.0;
    uint64_t checksum = 0;
    bool isValid = false;
};

struct ThreadResultRecord {
    unsigned threads = 1;
    double avgTimeMs = 0.0;
    double stdDevMs = 0.0;
    double speedup = 0.0;
    double efficiency = 0.0;
    bool isValid = false;
};

struct SessionRecord {
    std::string executedAt;
    std::string hardwareLabel = "Nao informado";
    int width = 0;
    int height = 0;
    int maxIter = 0;
    int numRuns = 0;
    unsigned hardwareThreads = 0;
    double serialAvgMs = 0.0;
    uint64_t expectedChecksum = 0;
    std::vector<ThreadResultRecord> results;
    std::vector<RunRecord> runs;
};

class Statement {
public:
    Statement(sqlite3* db, const char* sql) : db_(db), stmt_(nullptr) {
        if (sqlite3_prepare_v2(db_, sql, -1, &stmt_, nullptr) != SQLITE_OK) {
            throw std::runtime_error(std::string("Erro ao preparar SQL: ") + sqlite3_errmsg(db_));
        }
    }

    ~Statement() {
        if (stmt_ != nullptr) {
            sqlite3_finalize(stmt_);
        }
    }

    Statement(const Statement&) = delete;
    Statement& operator=(const Statement&) = delete;

    void bindText(int index, const std::string& value) {
        checkRc(sqlite3_bind_text(stmt_, index, value.c_str(),
                                  static_cast<int>(value.size()), SQLITE_TRANSIENT));
    }

    void bindInt(int index, int value) {
        checkRc(sqlite3_bind_int(stmt_, index, value));
    }

    void bindInt64(int index, int64_t value) {
        checkRc(sqlite3_bind_int64(stmt_, index, value));
    }

    void bindDouble(int index, double value) {
        checkRc(sqlite3_bind_double(stmt_, index, value));
    }

    void stepDone() {
        int rc = sqlite3_step(stmt_);
        if (rc != SQLITE_DONE) {
            throw std::runtime_error(std::string("Erro ao executar SQL: ") + sqlite3_errmsg(db_));
        }
    }

    bool stepRow() {
        int rc = sqlite3_step(stmt_);
        if (rc == SQLITE_ROW) {
            return true;
        }
        if (rc == SQLITE_DONE) {
            return false;
        }
        throw std::runtime_error(std::string("Erro ao consultar SQL: ") + sqlite3_errmsg(db_));
    }

    std::string columnText(int index) const {
        const unsigned char* text = sqlite3_column_text(stmt_, index);
        return text ? reinterpret_cast<const char*>(text) : std::string();
    }

    void reset() {
        checkRc(sqlite3_reset(stmt_));
        checkRc(sqlite3_clear_bindings(stmt_));
    }

private:
    void checkRc(int rc) const {
        if (rc != SQLITE_OK) {
            throw std::runtime_error(std::string("Erro ao vincular parametro SQL: ") + sqlite3_errmsg(db_));
        }
    }

    sqlite3* db_;
    sqlite3_stmt* stmt_;
};

/**
 * Converte um caminho std::filesystem::path para string UTF-8 compativel com o SQLite.
 */
inline std::string pathToUtf8(const std::filesystem::path& path) {
    const auto u8 = path.u8string();
    return std::string(u8.begin(), u8.end());
}

/**
 * Gerencia a conexao SQLite e a persistencia atomica das sessoes de benchmark.
 */
class BenchmarkDatabase {
public:
    explicit BenchmarkDatabase(const std::filesystem::path& dbPath) : db_(nullptr) {
        if (dbPath.has_parent_path()) {
            std::filesystem::create_directories(dbPath.parent_path());
        }

        const std::string pathUtf8 = pathToUtf8(dbPath);
        if (sqlite3_open(pathUtf8.c_str(), &db_) != SQLITE_OK) {
            std::string err = db_ ? sqlite3_errmsg(db_) : "memoria insuficiente";
            if (db_ != nullptr) {
                sqlite3_close(db_);
                db_ = nullptr;
            }
            const std::string displayName = dbPath.filename().string();
            throw std::runtime_error("Nao foi possivel abrir o banco SQLite '" + displayName + "': " + err);
        }

        try {
            exec("PRAGMA foreign_keys = ON;");
            initSchema();
        } catch (...) {
            sqlite3_close(db_);
            db_ = nullptr;
            throw;
        }
    }

    ~BenchmarkDatabase() {
        if (db_ != nullptr) {
            sqlite3_close(db_);
        }
    }

    BenchmarkDatabase(const BenchmarkDatabase&) = delete;
    BenchmarkDatabase& operator=(const BenchmarkDatabase&) = delete;

    int64_t saveSession(const SessionRecord& session) {
        exec("BEGIN IMMEDIATE;");
        try {
            const int64_t sessionId = insertSession(session);
            insertResults(sessionId, session.results);
            insertRuns(sessionId, session.runs);
            exec("COMMIT;");
            return sessionId;
        } catch (...) {
            sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, nullptr);
            throw;
        }
    }

private:
    void exec(const char* sql) {
        char* errMsg = nullptr;
        int rc = sqlite3_exec(db_, sql, nullptr, nullptr, &errMsg);
        if (rc != SQLITE_OK) {
            std::string msg = errMsg ? errMsg : sqlite3_errmsg(db_);
            sqlite3_free(errMsg);
            throw std::runtime_error("Erro SQLite: " + msg);
        }
    }

    bool hasColumn(const std::string& tableName, const std::string& columnName) {
        const std::string pragmaSql = "PRAGMA table_info(" + tableName + ");";
        Statement stmt(db_, pragmaSql.c_str());
        while (stmt.stepRow()) {
            // Na saida de PRAGMA table_info, a coluna 1 contem o nome da coluna
            if (stmt.columnText(1) == columnName) {
                return true;
            }
        }
        return false;
    }

    void ensureSchemaMigrations() {
        if (!hasColumn("benchmark_sessions", "hardware_label")) {
            exec("ALTER TABLE benchmark_sessions ADD COLUMN hardware_label TEXT NOT NULL DEFAULT 'Nao informado';");
        }
        if (!hasColumn("benchmark_results", "std_dev_ms")) {
            exec("ALTER TABLE benchmark_results ADD COLUMN std_dev_ms REAL NOT NULL DEFAULT 0.0;");
        }
    }

    void initSchema() {
        exec(R"sql(
            CREATE TABLE IF NOT EXISTS benchmark_sessions (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                executed_at TEXT NOT NULL,
                hardware_label TEXT NOT NULL DEFAULT 'Nao informado',
                width INTEGER NOT NULL,
                height INTEGER NOT NULL,
                max_iter INTEGER NOT NULL,
                num_runs INTEGER NOT NULL,
                hardware_threads INTEGER NOT NULL,
                serial_avg_ms REAL NOT NULL,
                expected_checksum TEXT NOT NULL
            );

            CREATE TABLE IF NOT EXISTS benchmark_results (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                session_id INTEGER NOT NULL,
                threads INTEGER NOT NULL,
                avg_time_ms REAL NOT NULL,
                std_dev_ms REAL NOT NULL DEFAULT 0.0,
                speedup REAL NOT NULL,
                efficiency REAL NOT NULL,
                is_valid INTEGER NOT NULL,
                FOREIGN KEY (session_id) REFERENCES benchmark_sessions(id) ON DELETE CASCADE
            );

            CREATE TABLE IF NOT EXISTS benchmark_runs (
                id INTEGER PRIMARY KEY AUTOINCREMENT,
                session_id INTEGER NOT NULL,
                mode TEXT NOT NULL,
                threads INTEGER NOT NULL,
                run_index INTEGER NOT NULL,
                elapsed_ms REAL NOT NULL,
                checksum TEXT NOT NULL,
                is_valid INTEGER NOT NULL,
                FOREIGN KEY (session_id) REFERENCES benchmark_sessions(id) ON DELETE CASCADE
            );
        )sql");
        ensureSchemaMigrations();
    }

    int64_t insertSession(const SessionRecord& session) {
        Statement stmt(db_, R"sql(
            INSERT INTO benchmark_sessions (
                executed_at, hardware_label, width, height, max_iter, num_runs,
                hardware_threads, serial_avg_ms, expected_checksum
            ) VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?);
        )sql");

        const std::string hwLabel =
            session.hardwareLabel.empty() ? std::string("Nao informado") : session.hardwareLabel;

        stmt.bindText(1, session.executedAt);
        stmt.bindText(2, hwLabel);
        stmt.bindInt(3, session.width);
        stmt.bindInt(4, session.height);
        stmt.bindInt(5, session.maxIter);
        stmt.bindInt(6, session.numRuns);
        stmt.bindInt64(7, static_cast<int64_t>(session.hardwareThreads));
        stmt.bindDouble(8, session.serialAvgMs);
        stmt.bindText(9, std::to_string(session.expectedChecksum));
        stmt.stepDone();

        return sqlite3_last_insert_rowid(db_);
    }

    void insertResults(int64_t sessionId, const std::vector<ThreadResultRecord>& results) {
        Statement stmt(db_, R"sql(
            INSERT INTO benchmark_results (
                session_id, threads, avg_time_ms, std_dev_ms, speedup, efficiency, is_valid
            ) VALUES (?, ?, ?, ?, ?, ?, ?);
        )sql");

        for (const auto& res : results) {
            stmt.reset();
            stmt.bindInt64(1, sessionId);
            stmt.bindInt64(2, static_cast<int64_t>(res.threads));
            stmt.bindDouble(3, res.avgTimeMs);
            stmt.bindDouble(4, res.stdDevMs);
            stmt.bindDouble(5, res.speedup);
            stmt.bindDouble(6, res.efficiency);
            stmt.bindInt(7, res.isValid ? 1 : 0);
            stmt.stepDone();
        }
    }

    void insertRuns(int64_t sessionId, const std::vector<RunRecord>& runs) {
        Statement stmt(db_, R"sql(
            INSERT INTO benchmark_runs (
                session_id, mode, threads, run_index, elapsed_ms, checksum, is_valid
            ) VALUES (?, ?, ?, ?, ?, ?, ?);
        )sql");

        for (const auto& run : runs) {
            stmt.reset();
            stmt.bindInt64(1, sessionId);
            stmt.bindText(2, run.mode);
            stmt.bindInt64(3, static_cast<int64_t>(run.threads));
            stmt.bindInt(4, run.runIndex);
            stmt.bindDouble(5, run.elapsedMs);
            stmt.bindText(6, std::to_string(run.checksum));
            stmt.bindInt(7, run.isValid ? 1 : 0);
            stmt.stepDone();
        }
    }

    sqlite3* db_;
};

} // namespace mandelbrot_db

#endif // MANDELBROT_DATABASE_HPP
