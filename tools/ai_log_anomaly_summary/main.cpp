#include <algorithm>
#include <cstdint>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "AnalysisDB.hpp"
#include "Config.hpp"
#include "Detector.hpp"
#include "LogReader.hpp"
#include "Parser.hpp"
#include "SiliconFlowClient.hpp"
#include "Store.hpp"

namespace ai_log_anomaly_summary {

std::string BuildConfigSummary(const RuntimeConfig &config) {
    std::string summary;
    summary += "Configuration\n";
    summary += "  db_path: " + config.db_path + "\n";
    summary += "  log_dir: " + config.log_dir + "\n";
    summary += "  target_url: " + config.target_url + "\n";
    summary += "  output_path: " + config.output_path + "\n";
    summary += "  max_items: " + std::to_string(config.max_items) + "\n";
    summary += "  sample_count: " + std::to_string(config.sample_count) + "\n";
    summary += "  base_url: " + config.base_url + "\n";
    summary += "  model: " + config.model + "\n";
    summary += "  timeout_seconds: " + std::to_string(config.request_timeout_seconds) + "\n";
    summary += "  api_key_present: " + std::string(config.api_key.empty() ? "false" : "true") + "\n";
    return summary;
}

// 这里把 upload_event 直接打印出来，联调时能快速确认：
// 当前 url 命中了哪次上传、最终拿到的 request_id 是什么。
void PrintUploadEvent(const storage::UploadEvent &event) {
    std::cout << "upload_event\n";
    std::cout << "  request_id: " << event.request_id << "\n";
    std::cout << "  file_name: " << event.file_name << "\n";
    std::cout << "  storage_path: " << event.storage_path << "\n";
    std::cout << "  download_url: " << event.download_url << "\n";
    std::cout << "  storage_type: " << event.storage_type << "\n";
    std::cout << "  upload_time: " << event.upload_time << "\n";
}

void PrintRecordSample(const LogRecord &record, std::size_t index) {
    std::cout << "record[" << index << "]\n";
    std::cout << "  request_id: " << record.request_id << "\n";
    std::cout << "  timestamp: " << record.timestamp << "\n";
    std::cout << "  level: " << record.level << "\n";
    std::cout << "  logger: " << record.logger << "\n";
    std::cout << "  source_file: " << record.source_file << "\n";
    std::cout << "  source_line: " << record.source_line << "\n";
    std::cout << "  payload: " << record.payload << "\n";
    std::cout << "  raw_line: " << record.raw_line << "\n";
}

void PrintClusterSample(const AnomalyCluster &cluster, std::size_t index) {
    std::cout << "cluster[" << index << "]\n";
    std::cout << "  summary_id: " << cluster.summary_id << "\n";
    std::cout << "  level: " << cluster.level << "\n";
    std::cout << "  signature: " << cluster.signature << "\n";
    std::cout << "  occurrences: " << cluster.occurrences << "\n";
    std::cout << "  top_source: " << cluster.top_source << "\n";
    std::cout << "  first_seen: " << cluster.first_seen << "\n";
    std::cout << "  last_seen: " << cluster.last_seen << "\n";

    const std::size_t sample_count = std::min<std::size_t>(cluster.sample_logs.size(), 3);
    for (std::size_t i = 0; i < sample_count; ++i) {
        std::cout << "  sample_log[" << i << "]: " << cluster.sample_logs[i] << "\n";
    }
}

void PrintSummarySample(const SummaryItem &item, std::size_t index) {
    std::cout << "summary[" << index << "]\n";
    std::cout << "  summary_id: " << item.summary_id << "\n";
    std::cout << "  level: " << item.level << "\n";
    std::cout << "  signature: " << item.signature << "\n";
    std::cout << "  occurrences: " << item.occurrences << "\n";
    std::cout << "  top_source: " << item.top_source << "\n";
    std::cout << "  ai_title: " << item.ai_title << "\n";
    std::cout << "  ai_summary: " << item.ai_summary << "\n";
    std::cout << "  likely_root_cause: " << item.likely_root_cause << "\n";
    std::cout << "  impact: " << item.impact << "\n";
    std::cout << "  raw_response: " << item.raw_response << "\n";

    const std::size_t next_check_count = std::min<std::size_t>(item.next_checks.size(), 3);
    for (std::size_t i = 0; i < next_check_count; ++i) {
        std::cout << "  next_check[" << i << "]: " << item.next_checks[i] << "\n";
    }
}

std::string BuildGeneratedAt(std::time_t now) {
    std::tm tm_value {};
#if defined(_WIN32)
    localtime_s(&tm_value, &now);
#else
    localtime_r(&now, &tm_value);
#endif

    std::ostringstream oss;
    oss << std::put_time(&tm_value, "%Y-%m-%d %H:%M:%S");
    return oss.str();
}

std::string EscapeJsonString(const std::string &value) {
    std::string escaped;
    escaped.reserve(value.size() + 8);
    for (const char ch : value) {
        switch (ch) {
        case '\\':
            escaped += "\\\\";
            break;
        case '"':
            escaped += "\\\"";
            break;
        case '\n':
            escaped += "\\n";
            break;
        case '\r':
            escaped += "\\r";
            break;
        case '\t':
            escaped += "\\t";
            break;
        default:
            escaped.push_back(ch);
            break;
        }
    }
    return escaped;
}

// sample_logs 和 next_checks 在 MVP 阶段直接存成 JSON 字符串，
// 不额外拆子表，避免把数据库设计做重。
std::string SerializeStringArray(const std::vector<std::string> &values) {
    std::ostringstream oss;
    oss << "[";
    for (std::size_t i = 0; i < values.size(); ++i) {
        if (i != 0) {
            oss << ",";
        }
        oss << "\"" << EscapeJsonString(values[i]) << "\"";
    }
    oss << "]";
    return oss.str();
}

// 阶段三固定先按 request_id 过滤全部日志，再做异常筛选。
// 这样可以保证点 A 文件分析时不会混入 B 文件的异常。
std::vector<LogRecord> FilterByRequestId(const std::vector<LogRecord> &records,
                                         const std::string &request_id) {
    std::vector<LogRecord> matched;
    for (const auto &record : records) {
        if (record.request_id == request_id) {
            matched.push_back(record);
        }
    }
    return matched;
}

// no_anomaly 不是失败，而是“已经精确命中这次请求的日志，但没有 ERROR/FATAL”。
// 这里仍然输出一条稳定结果，便于后续阶段把这类结果继续持久化到数据库。
SummaryItem BuildNoAnomalyItem(const std::vector<LogRecord> &matched_records) {
    SummaryItem item;
    item.summary_id = "no-anomaly";
    item.ai_title = "No anomaly found";
    item.ai_summary = "No ERROR/FATAL logs were found for this request.";
    item.raw_response = "no_anomaly";

    if (!matched_records.empty()) {
        item.time_window_start = matched_records.front().timestamp;
        item.time_window_end = matched_records.front().timestamp;

        for (const auto &record : matched_records) {
            if (item.time_window_start.empty() ||
                (!record.timestamp.empty() && record.timestamp < item.time_window_start)) {
                item.time_window_start = record.timestamp;
            }
            if (item.time_window_end.empty() ||
                (!record.timestamp.empty() && record.timestamp > item.time_window_end)) {
                item.time_window_end = record.timestamp;
            }
            if (item.sample_logs.size() < 3) {
                item.sample_logs.push_back(record.raw_line.empty() ? record.payload : record.raw_line);
            }
        }
    }

    return item;
}

// 阶段四开始把摘要结果真正落到数据库。
// result_kind 只有两种：anomaly / no_anomaly。
std::vector<storage::AnomalySummaryRecord> BuildSummaryRecords(
    const std::string &request_id,
    std::int64_t generated_at,
    const std::vector<SummaryItem> &summaries) {
    std::vector<storage::AnomalySummaryRecord> records;
    records.reserve(summaries.size());

    for (const auto &item : summaries) {
        storage::AnomalySummaryRecord record;
        record.request_id = request_id;
        record.summary_id = item.summary_id;
        record.result_kind = item.summary_id == "no-anomaly" ? "no_anomaly" : "anomaly";
        record.generated_at = generated_at;
        record.time_window_start = item.time_window_start;
        record.time_window_end = item.time_window_end;
        record.level = item.level;
        record.signature = item.signature;
        record.occurrences = static_cast<std::int64_t>(item.occurrences);
        record.top_source = item.top_source;
        record.ai_title = item.ai_title;
        record.ai_summary = item.ai_summary;
        record.likely_root_cause = item.likely_root_cause;
        record.impact = item.impact;
        record.sample_logs_json = SerializeStringArray(item.sample_logs);
        record.next_checks_json = SerializeStringArray(item.next_checks);
        record.status = item.status;
        record.raw_response = item.raw_response;
        records.push_back(record);
    }

    return records;
}

}  // namespace ai_log_anomaly_summary

int main(int argc, char **argv) {
    using namespace ai_log_anomaly_summary;

    RuntimeConfig config;
    std::string error;
    if (!ConfigParser::ParseArgs(argc, argv, &config, &error)) {
        const std::string program_name = argc > 0 ? argv[0] : "ai_log_anomaly_summary";
        std::cerr << error << "\n\n" << ConfigParser::HelpText(program_name);
        return 1;
    }

    const std::string program_name = argc > 0 ? argv[0] : "ai_log_anomaly_summary";
    if (config.show_help) {
        std::cout << ConfigParser::HelpText(program_name);
        return 0;
    }

    storage::AnalysisDB analysis_db(config.db_path);
    if (!analysis_db.Ready()) {
        std::cerr << "failed to open analysis db: " << analysis_db.LastError() << "\n";
        return 1;
    }

    storage::UploadEvent target_event;
    // 阶段三先从 upload_event 反查 request_id。
    // 如果这一步拿不到结果，就说明当前 url 还没有建立上传事件映射。
    if (!analysis_db.GetLatestUploadEventByUrl(config.target_url, &target_event)) {
        if (!analysis_db.LastError().empty()) {
            std::cerr << "failed to query upload_event: " << analysis_db.LastError() << "\n";
        } else {
            std::cerr << "no upload_event found for url: " << config.target_url << "\n";
        }
        return 1;
    }

    if (target_event.request_id.empty()) {
        std::cerr << "upload_event is invalid: empty request_id\n";
        return 1;
    }

    LogReader reader;
    Parser parser;
    Detector detector;
    SiliconFlowClient client(config);
    SummaryStore store;

    const std::vector<std::string> files = reader.ListLogFiles(config.log_dir);
    const std::vector<std::string> raw_lines = reader.ReadAllLines(files);
    const std::vector<LogRecord> records = parser.ParseLines(raw_lines);

    // 先按 request_id 过滤，再按 ERROR/FATAL 聚类。
    // 这是阶段三最关键的边界，目的是保证文件级分析不会混入别的请求。
    const std::vector<LogRecord> matched_records = FilterByRequestId(records, target_event.request_id);

    // 命中 0 条请求日志说明 request_id 埋点或运行目录有问题。
    // 这里必须直接失败，不能伪造成“无异常”。
    if (matched_records.empty()) {
        std::cerr << "no log lines matched request_id: " << target_event.request_id << "\n";
        return 1;
    }

    const std::vector<AnomalyCluster> clusters = detector.Cluster(matched_records, config.sample_count);

    std::vector<SummaryItem> summaries;
    if (clusters.empty()) {
        summaries.push_back(BuildNoAnomalyItem(matched_records));
    } else {
        // 修正方案第一步开始，只要已经命中异常簇，就必须真实完成摘要。
        // 任一簇摘要失败都直接退出，不再生成占位结果。
        summaries.reserve(std::min<std::size_t>(clusters.size(), config.max_items));
        for (std::size_t i = 0; i < clusters.size() && i < config.max_items; ++i) {
            SummaryItem item;
            std::string llm_error;
            if (!client.Summarize(clusters[i], &item, &llm_error)) {
                std::cerr << "failed to summarize cluster " << clusters[i].summary_id
                          << ": " << llm_error << "\n";
                if (!item.raw_response.empty()) {
                    std::cerr << "raw_response: " << item.raw_response << "\n";
                }
                return 1;
            }
            summaries.push_back(std::move(item));
        }
    }

    const std::time_t generated_at_time = std::time(nullptr);
    const std::int64_t generated_at_unix = static_cast<std::int64_t>(generated_at_time);
    SummaryOutput output;
    output.generated_at = BuildGeneratedAt(generated_at_time);
    output.window_minutes = 0;
    output.total_clusters = clusters.size();
    output.items = summaries;

    const std::vector<storage::AnomalySummaryRecord> summary_records =
        BuildSummaryRecords(target_event.request_id, generated_at_unix, summaries);

    // 修正方案第四步开始，数据库提交成功必须成为最终 JSON 的前置条件。
    // 只要数据库覆盖写失败，这次分析就整体失败，不再产出新的最终结果文件。
    const bool db_write_ok =
        analysis_db.ReplaceSummariesForRequest(target_event.request_id, summary_records);
    if (!db_write_ok) {
        std::cerr << "Failed to replace anomaly_summary rows: " << analysis_db.LastError() << "\n";
        return 1;
    }

    const bool write_ok = store.Write(output, config.output_path);

    std::cout << "ai_log_anomaly_summary request-scoped stage-four persistence flow is ready.\n";
    std::cout << BuildConfigSummary(config);
    PrintUploadEvent(target_event);
    std::cout << "log_files: " << files.size() << "\n";
    std::cout << "raw_lines: " << raw_lines.size() << "\n";
    std::cout << "parsed_records: " << records.size() << "\n";
    std::cout << "matched_request_logs: " << matched_records.size() << "\n";

    std::size_t candidate_records = 0;
    for (const auto &cluster : clusters) {
        candidate_records += cluster.occurrences;
    }
    std::cout << "candidate_records: " << candidate_records << "\n";
    std::cout << "total_clusters: " << clusters.size() << "\n";
    std::cout << "summary_items: " << summaries.size() << "\n";
    std::cout << "llm_backend_compiled: " << (client.IsCompiledWithLlmBackend() ? "true" : "false") << "\n";
    std::cout << "db_written: " << (db_write_ok ? "true" : "false") << "\n";
    std::cout << "output_written: " << (write_ok ? "true" : "false") << "\n";
    std::cout << "output_path: " << config.output_path << "\n";

    const std::size_t record_preview_count = std::min<std::size_t>(matched_records.size(), 3);
    for (std::size_t i = 0; i < record_preview_count; ++i) {
        PrintRecordSample(matched_records[i], i);
    }

    const std::size_t cluster_preview_count = std::min<std::size_t>(clusters.size(), config.max_items);
    for (std::size_t i = 0; i < cluster_preview_count; ++i) {
        PrintClusterSample(clusters[i], i);
    }

    const std::size_t summary_preview_count = std::min<std::size_t>(summaries.size(), 3);
    for (std::size_t i = 0; i < summary_preview_count; ++i) {
        PrintSummarySample(summaries[i], i);
    }

    if (!write_ok) {
        std::cout << "Failed to write the summary JSON file. Check the output path and current working directory.\n";
        return 1;
    }

    return 0;
}
