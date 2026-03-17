#include <algorithm>
#include <ctime>
#include <iomanip>
#include <iostream>
#include <sstream>
#include <string>
#include <vector>

#include "Config.hpp"
#include "Detector.hpp"
#include "LogReader.hpp"
#include "Parser.hpp"
#include "SiliconFlowClient.hpp"
#include "Store.hpp"

namespace ai_log_anomaly_summary {

// 把当前生效配置打印出来，便于本地和云服务器联调时核对参数来源。
std::string BuildConfigSummary(const RuntimeConfig &config) {
    std::string summary;
    summary += "Configuration\n";
    summary += "  log_dir: " + config.log_dir + "\n";
    summary += "  window_minutes: " + std::to_string(config.window_minutes) + "\n";
    summary += "  output_path: " + config.output_path + "\n";
    summary += "  max_items: " + std::to_string(config.max_items) + "\n";
    summary += "  sample_count: " + std::to_string(config.sample_count) + "\n";
    summary += "  base_url: " + config.base_url + "\n";
    summary += "  model: " + config.model + "\n";
    summary += "  timeout_seconds: " + std::to_string(config.request_timeout_seconds) + "\n";
    summary += "  api_key_present: " + std::string(config.api_key.empty() ? "false" : "true") + "\n";
    return summary;
}

// 打印单条解析结果，便于阶段二肉眼确认字段是否取对了。
void PrintRecordSample(const LogRecord &record, std::size_t index) {
    std::cout << "record[" << index << "]\n";
    std::cout << "  timestamp: " << record.timestamp << "\n";
    std::cout << "  level: " << record.level << "\n";
    std::cout << "  logger: " << record.logger << "\n";
    std::cout << "  source_file: " << record.source_file << "\n";
    std::cout << "  source_line: " << record.source_line << "\n";
    std::cout << "  payload: " << record.payload << "\n";
    std::cout << "  raw_line: " << record.raw_line << "\n";
}

// 打印聚类后的异常簇，方便阶段三验证签名和聚合结果是否符合预期。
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

// 阶段四打印摘要结果，方便验证模型调用是否已经把固定字段补齐。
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

// 生成输出文件顶层的 generated_at 字段。
// 这里使用本地时间，格式固定为 YYYY-MM-DD HH:MM:SS，便于后续页面或接口直接展示。
std::string BuildGeneratedAt() {
    const std::time_t now = std::time(nullptr);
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

    LogReader reader;
    Parser parser;
    Detector detector;
    SiliconFlowClient client(config);
    SummaryStore store;

    // 主流程从这里开始真正串起来：
    // 读取日志文件 -> 解析 -> 聚类 -> 生成摘要对象 -> 写 JSON。
    const std::vector<std::string> files = reader.ListLogFiles(config.log_dir);
    const std::vector<std::string> lines = reader.ReadAllLines(files);
    const std::vector<LogRecord> records = parser.ParseLines(lines);
    const std::vector<AnomalyCluster> clusters = detector.Cluster(records, config.sample_count);

    // max_items 只限制“本次输出多少条摘要”，不影响 total_clusters 的统计。
    std::vector<SummaryItem> summaries;
    summaries.reserve(std::min<std::size_t>(clusters.size(), config.max_items));
    for (std::size_t i = 0; i < clusters.size() && i < config.max_items; ++i) {
        summaries.push_back(client.Summarize(clusters[i]));
    }

    // 顶层输出对象在这里统一组装，后续如果切换到 jsoncpp 写文件，也仍然保留这个聚合边界。
    SummaryOutput output;
    output.generated_at = BuildGeneratedAt();
    output.window_minutes = config.window_minutes;
    output.total_clusters = clusters.size();
    output.items = summaries;

    const bool write_ok = store.Write(output, config.output_path);

    std::cout << "ai_log_anomaly_summary stage-five persistence demo is ready.\n";
    std::cout << BuildConfigSummary(config);

    std::cout << "log_files: " << files.size() << "\n";
    std::cout << "raw_lines: " << lines.size() << "\n";
    std::cout << "parsed_records: " << records.size() << "\n";
    std::size_t candidate_records = 0;
    for (const auto &cluster : clusters) {
        candidate_records += cluster.occurrences;
    }
    std::cout << "candidate_records: " << candidate_records << "\n";
    std::cout << "total_clusters: " << clusters.size() << "\n";
    std::cout << "summary_items: " << summaries.size() << "\n";
    std::cout << "llm_backend_compiled: " << (client.IsCompiledWithLlmBackend() ? "true" : "false") << "\n";
    std::cout << "output_written: " << (write_ok ? "true" : "false") << "\n";
    std::cout << "output_path: " << config.output_path << "\n";

    const std::size_t file_preview_count = std::min<std::size_t>(files.size(), 3);
    for (std::size_t i = 0; i < file_preview_count; ++i) {
        std::cout << "file[" << i << "]: " << files[i] << "\n";
    }

    const std::size_t record_preview_count = std::min<std::size_t>(records.size(), 2);
    for (std::size_t i = 0; i < record_preview_count; ++i) {
        PrintRecordSample(records[i], i);
    }

    const std::size_t cluster_preview_count =
        std::min<std::size_t>(clusters.size(), config.max_items);
    for (std::size_t i = 0; i < cluster_preview_count; ++i) {
        PrintClusterSample(clusters[i], i);
    }

    const std::size_t summary_preview_count = std::min<std::size_t>(summaries.size(), 3);
    for (std::size_t i = 0; i < summary_preview_count; ++i) {
        PrintSummarySample(summaries[i], i);
    }

    if (files.empty()) {
        std::cout << "No .log files found under the current log_dir.\n";
    }
    if (candidate_records == 0) {
        std::cout << "No ERROR/FATAL records were found in the current time window or sample log set.\n";
        std::cout << "Stage-five summary and persistence logic is still wired and ready for later logs that contain anomalies.\n";
    }
    if (!client.HasApiKey()) {
        std::cout << "SILICONFLOW_API_KEY is not set, so summary items fall back to placeholder content.\n";
    }
    if (!client.IsCompiledWithLlmBackend()) {
        std::cout << "This build was compiled without jsoncpp/libcurl. Use `make ENABLE_STAGE4_LLM=1` on the server to enable real model calls.\n";
    }
    if (!write_ok) {
        std::cout << "Failed to write the summary JSON file. Check the output path and current working directory.\n";
        return 1;
    }

    return 0;
}
