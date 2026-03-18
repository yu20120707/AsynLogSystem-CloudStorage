#pragma once

#include <cstddef>
#include <string>
#include <vector>

namespace ai_log_anomaly_summary {

// 单条日志的结构化表示。
// 阶段三开始额外保存 request_id，便于先按上传请求过滤，再做异常聚类。
struct LogRecord {
    std::string request_id;
    std::string timestamp;
    std::string level;
    std::string logger;
    std::string source_file;
    int source_line = 0;
    std::string payload;
    std::string raw_line;
};

// 一个异常簇对应一组“签名相同”的日志记录。
// records 保存完整证据，sample_logs 则是后续喂给 LLM 的精简样例。
struct AnomalyCluster {
    std::string summary_id;
    std::string level;
    std::string signature;
    std::string top_source;
    std::string first_seen;
    std::string last_seen;
    std::size_t occurrences = 0;
    std::vector<LogRecord> records;
    std::vector<std::string> sample_logs;
};

// 面向最终输出文件的单条摘要结果。
// 这里把 AI 字段和聚类元数据放在一起，后续写 JSON 时不需要二次拼装复杂对象。
struct SummaryItem {
    std::string summary_id;
    std::string time_window_start;
    std::string time_window_end;
    std::string level;
    std::string signature;
    std::size_t occurrences = 0;
    std::string top_source;
    std::vector<std::string> sample_logs;
    std::string ai_title;
    std::string ai_summary;
    std::string likely_root_cause;
    std::string impact;
    std::vector<std::string> next_checks;
    std::string status = "open";
    std::string raw_response;
};

// 输出文件的顶层结构。
// generated_at 和 window_minutes 用于说明这份摘要对应的生成时间和分析窗口。
// total_clusters 表示本轮检测到的全部异常簇数量，不受 max_items 截断影响。
struct SummaryOutput {
    std::string generated_at;
    int window_minutes = 0;
    std::size_t total_clusters = 0;
    std::vector<SummaryItem> items;
};

}  // namespace ai_log_anomaly_summary
