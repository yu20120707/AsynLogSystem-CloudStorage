#pragma once

#include <cstdint>
#include <string_view>
#include <string>
#include <vector>

#include <sqlite3.h>

namespace storage
{
    struct UploadEvent
    {
        std::string request_id;
        std::string file_name;
        std::string storage_path;
        std::string download_url;
        std::string storage_type;
        std::int64_t upload_time = 0;
        std::int64_t created_at = 0;
    };

    // 分析结果入库时不直接依赖工具侧的 SummaryItem，
    // 这样公共数据库层不会反向 include tools 目录下的头文件。
    struct AnomalySummaryRecord
    {
        std::string request_id;
        std::string summary_id;
        std::string result_kind;
        std::int64_t generated_at = 0;
        std::string time_window_start;
        std::string time_window_end;
        std::string level;
        std::string signature;
        std::int64_t occurrences = 0;
        std::string top_source;
        std::string ai_title;
        std::string ai_summary;
        std::string likely_root_cause;
        std::string impact;
        std::string sample_logs_json;
        std::string next_checks_json;
        std::string status;
        std::string raw_response;
    };

    // MVP 阶段公共数据库层只提供两类能力：
    // 1. 服务端写 upload_event
    // 2. 分析工具查 upload_event 并覆盖写 anomaly_summary
    class AnalysisDB
    {
    public:
        explicit AnalysisDB(const std::string &db_path)
            : db_path_(db_path)
        {
            ready_ = Open() && EnsureSchema();
        }

        ~AnalysisDB()
        {
            if (db_ != nullptr)
            {
                sqlite3_close(db_);
                db_ = nullptr;
            }
        }

        bool Ready() const
        {
            return ready_;
        }

        const std::string &LastError() const
        {
            return last_error_;
        }

        bool InsertUploadEvent(const UploadEvent &event)
        {
            if (!ready_)
            {
                SetError("analysis db is not ready");
                return false;
            }

            static const char *kSql =
                "INSERT INTO upload_event "
                "(request_id, file_name, storage_path, download_url, storage_type, upload_time, created_at) "
                "VALUES (?, ?, ?, ?, ?, ?, ?);";

            sqlite3_stmt *stmt = nullptr;
            if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_prepare_v2 insert upload_event failed");
                return false;
            }

            const bool bind_ok =
                BindText(stmt, 1, event.request_id) &&
                BindText(stmt, 2, event.file_name) &&
                BindText(stmt, 3, event.storage_path) &&
                BindText(stmt, 4, event.download_url) &&
                BindText(stmt, 5, event.storage_type) &&
                BindInt64(stmt, 6, event.upload_time) &&
                BindInt64(stmt, 7, event.created_at);

            if (!bind_ok)
            {
                sqlite3_finalize(stmt);
                return false;
            }

            const int step_ret = sqlite3_step(stmt);
            if (step_ret != SQLITE_DONE)
            {
                sqlite3_finalize(stmt);
                SetSqliteError("sqlite3_step insert upload_event failed");
                return false;
            }

            sqlite3_finalize(stmt);
            last_error_.clear();
            return true;
        }

        // 阶段三先根据 download_url 精确定位最近一次上传请求，
        // 然后再用 request_id 去过滤滚动日志。
        bool GetLatestUploadEventByUrl(const std::string &download_url, UploadEvent *event)
        {
            if (!ready_)
            {
                SetError("analysis db is not ready");
                return false;
            }
            if (event == nullptr)
            {
                SetError("output upload event is null");
                return false;
            }

            static const char *kSql =
                "SELECT request_id, file_name, storage_path, download_url, storage_type, upload_time, created_at "
                "FROM upload_event "
                "WHERE download_url = ? "
                "ORDER BY upload_time DESC, id DESC "
                "LIMIT 1;";

            sqlite3_stmt *stmt = nullptr;
            if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_prepare_v2 select upload_event failed");
                return false;
            }

            if (!BindText(stmt, 1, download_url))
            {
                sqlite3_finalize(stmt);
                return false;
            }

            const int step_ret = sqlite3_step(stmt);
            if (step_ret == SQLITE_ROW)
            {
                event->request_id = ColumnText(stmt, 0);
                event->file_name = ColumnText(stmt, 1);
                event->storage_path = ColumnText(stmt, 2);
                event->download_url = ColumnText(stmt, 3);
                event->storage_type = ColumnText(stmt, 4);
                event->upload_time = static_cast<std::int64_t>(sqlite3_column_int64(stmt, 5));
                event->created_at = static_cast<std::int64_t>(sqlite3_column_int64(stmt, 6));
                sqlite3_finalize(stmt);
                last_error_.clear();
                return true;
            }

            sqlite3_finalize(stmt);
            if (step_ret == SQLITE_DONE)
            {
                last_error_.clear();
                return false;
            }

            SetSqliteError("sqlite3_step select upload_event failed");
            return false;
        }

        // 阶段四按 request_id 覆盖写摘要结果。
        // 这里采用单事务“先删后插”，保证数据库里不会留下半写入状态。
        bool ReplaceSummariesForRequest(const std::string &request_id,
                                        const std::vector<AnomalySummaryRecord> &records)
        {
            if (!ready_)
            {
                SetError("analysis db is not ready");
                return false;
            }
            if (request_id.empty())
            {
                SetError("request_id is empty");
                return false;
            }
            if (records.empty())
            {
                SetError("summary records are empty");
                return false;
            }

            if (!ExecSql("BEGIN;", "sqlite3_exec begin transaction failed"))
            {
                return false;
            }

            if (!DeleteSummariesForRequest(request_id))
            {
                RollbackQuietly();
                return false;
            }

            for (const auto &record : records)
            {
                if (record.request_id != request_id)
                {
                    SetError("summary record request_id mismatch");
                    RollbackQuietly();
                    return false;
                }
                if (!InsertSummaryRecord(record))
                {
                    RollbackQuietly();
                    return false;
                }
            }

            if (!ExecSql("COMMIT;", "sqlite3_exec commit transaction failed"))
            {
                RollbackQuietly();
                return false;
            }

            last_error_.clear();
            return true;
        }

    private:
        bool Open()
        {
            if (db_path_.empty())
            {
                SetError("analysis db path is empty");
                return false;
            }

            if (sqlite3_open(db_path_.c_str(), &db_) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_open failed");
                if (db_ != nullptr)
                {
                    sqlite3_close(db_);
                    db_ = nullptr;
                }
                return false;
            }

            if (!ExecSql("PRAGMA foreign_keys = ON;", "sqlite3_exec enable foreign_keys failed"))
            {
                return false;
            }
            return true;
        }

        bool EnsureSchema()
        {
            static const char *kSchema =
                "CREATE TABLE IF NOT EXISTS upload_event ("
                "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "request_id TEXT NOT NULL UNIQUE,"
                "file_name TEXT NOT NULL,"
                "storage_path TEXT NOT NULL,"
                "download_url TEXT NOT NULL,"
                "storage_type TEXT NOT NULL,"
                "upload_time INTEGER NOT NULL,"
                "created_at INTEGER NOT NULL"
                ");"
                "CREATE INDEX IF NOT EXISTS idx_upload_event_url_time "
                "ON upload_event(download_url, upload_time DESC);"
                "CREATE INDEX IF NOT EXISTS idx_upload_event_path_time "
                "ON upload_event(storage_path, upload_time DESC);"
                "CREATE INDEX IF NOT EXISTS idx_upload_event_name_time "
                "ON upload_event(file_name, upload_time DESC);"
                "CREATE TABLE IF NOT EXISTS anomaly_summary ("
                "id INTEGER PRIMARY KEY AUTOINCREMENT,"
                "request_id TEXT NOT NULL,"
                "summary_id TEXT NOT NULL,"
                "result_kind TEXT NOT NULL,"
                "generated_at INTEGER NOT NULL,"
                "time_window_start TEXT NOT NULL,"
                "time_window_end TEXT NOT NULL,"
                "level TEXT NOT NULL,"
                "signature TEXT NOT NULL,"
                "occurrences INTEGER NOT NULL,"
                "top_source TEXT NOT NULL,"
                "ai_title TEXT NOT NULL,"
                "ai_summary TEXT NOT NULL,"
                "likely_root_cause TEXT NOT NULL,"
                "impact TEXT NOT NULL,"
                "sample_logs TEXT NOT NULL,"
                "next_checks TEXT NOT NULL,"
                "status TEXT NOT NULL,"
                "raw_response TEXT NOT NULL,"
                "FOREIGN KEY(request_id) REFERENCES upload_event(request_id)"
                ");"
                "CREATE INDEX IF NOT EXISTS idx_anomaly_summary_req_time "
                "ON anomaly_summary(request_id, generated_at DESC);";

            char *errmsg = nullptr;
            if (sqlite3_exec(db_, kSchema, nullptr, nullptr, &errmsg) != SQLITE_OK)
            {
                last_error_ = "sqlite3_exec ensure schema failed";
                if (errmsg != nullptr)
                {
                    last_error_ += ": ";
                    last_error_ += errmsg;
                    sqlite3_free(errmsg);
                }
                return false;
            }
            return EnsureAnomalySummaryColumns();
        }

        bool DeleteSummariesForRequest(const std::string &request_id)
        {
            static const char *kSql = "DELETE FROM anomaly_summary WHERE request_id = ?;";

            sqlite3_stmt *stmt = nullptr;
            if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_prepare_v2 delete anomaly_summary failed");
                return false;
            }

            if (!BindText(stmt, 1, request_id))
            {
                sqlite3_finalize(stmt);
                return false;
            }

            const int step_ret = sqlite3_step(stmt);
            sqlite3_finalize(stmt);
            if (step_ret != SQLITE_DONE)
            {
                SetSqliteError("sqlite3_step delete anomaly_summary failed");
                return false;
            }

            return true;
        }

        bool InsertSummaryRecord(const AnomalySummaryRecord &record)
        {
            static const char *kSql =
                "INSERT INTO anomaly_summary "
                "(request_id, summary_id, result_kind, generated_at, time_window_start, time_window_end, "
                "level, signature, occurrences, top_source, ai_title, ai_summary, likely_root_cause, impact, "
                "sample_logs, next_checks, status, raw_response) "
                "VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?, ?);";

            sqlite3_stmt *stmt = nullptr;
            if (sqlite3_prepare_v2(db_, kSql, -1, &stmt, nullptr) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_prepare_v2 insert anomaly_summary failed");
                return false;
            }

            const bool bind_ok =
                BindText(stmt, 1, record.request_id) &&
                BindText(stmt, 2, record.summary_id) &&
                BindText(stmt, 3, record.result_kind) &&
                BindInt64(stmt, 4, record.generated_at) &&
                BindText(stmt, 5, record.time_window_start) &&
                BindText(stmt, 6, record.time_window_end) &&
                BindText(stmt, 7, record.level) &&
                BindText(stmt, 8, record.signature) &&
                BindInt64(stmt, 9, record.occurrences) &&
                BindText(stmt, 10, record.top_source) &&
                BindText(stmt, 11, record.ai_title) &&
                BindText(stmt, 12, record.ai_summary) &&
                BindText(stmt, 13, record.likely_root_cause) &&
                BindText(stmt, 14, record.impact) &&
                BindText(stmt, 15, record.sample_logs_json) &&
                BindText(stmt, 16, record.next_checks_json) &&
                BindText(stmt, 17, record.status) &&
                BindText(stmt, 18, record.raw_response);

            if (!bind_ok)
            {
                sqlite3_finalize(stmt);
                return false;
            }

            const int step_ret = sqlite3_step(stmt);
            sqlite3_finalize(stmt);
            if (step_ret != SQLITE_DONE)
            {
                SetSqliteError("sqlite3_step insert anomaly_summary failed");
                return false;
            }

            return true;
        }

        // 旧库上 CREATE TABLE IF NOT EXISTS 不会补新列。
        // 这里按最小迁移策略逐列检查，缺什么就补什么，不重建表。
        bool EnsureAnomalySummaryColumns()
        {
            struct ColumnMigration
            {
                std::string_view name;
                std::string_view alter_sql;
            };

            // 旧表可能已经有历史数据，所以新增 NOT NULL 列时必须带 DEFAULT，
            // 否则 SQLite 会因为无法为旧行补值而拒绝 ALTER TABLE。
            static const ColumnMigration kMigrations[] = {
                {"time_window_start", "ALTER TABLE anomaly_summary ADD COLUMN time_window_start TEXT NOT NULL DEFAULT '';"},
                {"time_window_end", "ALTER TABLE anomaly_summary ADD COLUMN time_window_end TEXT NOT NULL DEFAULT '';"},
                {"status", "ALTER TABLE anomaly_summary ADD COLUMN status TEXT NOT NULL DEFAULT 'open';"},
                {"raw_response", "ALTER TABLE anomaly_summary ADD COLUMN raw_response TEXT NOT NULL DEFAULT '';"},
            };

            for (const auto &migration : kMigrations)
            {
                bool exists = false;
                if (!TableHasColumn("anomaly_summary", migration.name, &exists))
                {
                    return false;
                }
                if (exists)
                {
                    continue;
                }
                if (!ExecSql(migration.alter_sql.data(), "sqlite3_exec alter anomaly_summary failed"))
                {
                    return false;
                }
            }

            return true;
        }

        bool TableHasColumn(const std::string &table_name, std::string_view column_name, bool *exists)
        {
            if (exists == nullptr)
            {
                SetError("column exists output is null");
                return false;
            }

            *exists = false;
            const std::string sql = "PRAGMA table_info(" + table_name + ");";
            sqlite3_stmt *stmt = nullptr;
            if (sqlite3_prepare_v2(db_, sql.c_str(), -1, &stmt, nullptr) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_prepare_v2 pragma table_info failed");
                return false;
            }

            while (true)
            {
                const int step_ret = sqlite3_step(stmt);
                if (step_ret == SQLITE_ROW)
                {
                    if (ColumnText(stmt, 1) == column_name)
                    {
                        *exists = true;
                        sqlite3_finalize(stmt);
                        return true;
                    }
                    continue;
                }

                sqlite3_finalize(stmt);
                if (step_ret == SQLITE_DONE)
                {
                    return true;
                }

                SetSqliteError("sqlite3_step pragma table_info failed");
                return false;
            }
        }

        bool ExecSql(const char *sql, const std::string &prefix)
        {
            char *errmsg = nullptr;
            if (sqlite3_exec(db_, sql, nullptr, nullptr, &errmsg) != SQLITE_OK)
            {
                last_error_ = prefix;
                if (errmsg != nullptr)
                {
                    last_error_ += ": ";
                    last_error_ += errmsg;
                    sqlite3_free(errmsg);
                }
                return false;
            }
            return true;
        }

        void RollbackQuietly()
        {
            char *errmsg = nullptr;
            sqlite3_exec(db_, "ROLLBACK;", nullptr, nullptr, &errmsg);
            if (errmsg != nullptr)
            {
                sqlite3_free(errmsg);
            }
        }

        bool BindText(sqlite3_stmt *stmt, int index, const std::string &value)
        {
            if (sqlite3_bind_text(stmt, index, value.c_str(),
                                  static_cast<int>(value.size()),
                                  SQLITE_TRANSIENT) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_bind_text failed");
                return false;
            }
            return true;
        }

        bool BindInt64(sqlite3_stmt *stmt, int index, std::int64_t value)
        {
            if (sqlite3_bind_int64(stmt, index, static_cast<sqlite3_int64>(value)) != SQLITE_OK)
            {
                SetSqliteError("sqlite3_bind_int64 failed");
                return false;
            }
            return true;
        }

        static std::string ColumnText(sqlite3_stmt *stmt, int index)
        {
            const unsigned char *text = sqlite3_column_text(stmt, index);
            if (text == nullptr)
            {
                return std::string();
            }
            return std::string(reinterpret_cast<const char *>(text));
        }

        void SetSqliteError(const std::string &prefix)
        {
            last_error_ = prefix;
            if (db_ != nullptr)
            {
                const char *msg = sqlite3_errmsg(db_);
                if (msg != nullptr)
                {
                    last_error_ += ": ";
                    last_error_ += msg;
                }
            }
        }

        void SetError(const std::string &message)
        {
            last_error_ = message;
        }

    private:
        std::string db_path_;
        std::string last_error_;
        sqlite3 *db_ = nullptr;
        bool ready_ = false;
    };
} // namespace storage
