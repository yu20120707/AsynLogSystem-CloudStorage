#pragma once

#include <algorithm>
#include <map>
#include <sstream>
#include <vector>

#include "Signature.hpp"

namespace ai_log_anomaly_summary {

class Detector {
public:
    explicit Detector(SignatureBuilder signature_builder = SignatureBuilder())
        : signature_builder_(signature_builder) {}

    // MVP 第一版只把 ERROR / FATAL 当作异常候选。
    bool IsCandidate(const LogRecord &record) const {
        return record.level == "ERROR" || record.level == "FATAL";
    }

    // 聚类逻辑保持简单直接：
    // 先按签名分组，再在每个组里累计次数、时间范围和样例，便于后续接 LLM。
    std::vector<AnomalyCluster> Cluster(const std::vector<LogRecord> &records, std::size_t sample_count) const {
        std::map<std::string, AnomalyCluster> grouped;
        for (const auto &record : records) {
            if (!IsCandidate(record)) {
                continue;
            }

            const std::string signature = signature_builder_.Build(record);
            auto &cluster = grouped[signature];
            if (cluster.signature.empty()) {
                cluster.signature = signature;
                cluster.level = record.level;
                cluster.first_seen = record.timestamp;
                cluster.last_seen = record.timestamp;
            }

            cluster.occurrences += 1;
            cluster.records.push_back(record);
            UpdateTimeRange(record, &cluster);
            if (cluster.sample_logs.size() < sample_count) {
                cluster.sample_logs.push_back(record.raw_line.empty() ? record.payload : record.raw_line);
            }
        }

        std::vector<AnomalyCluster> clusters;
        clusters.reserve(grouped.size());
        for (auto &entry : grouped) {
            entry.second.top_source = FindTopSource(entry.second.records);
            clusters.push_back(entry.second);
        }

        // 先按出现次数降序，再按签名升序，保证输出既有重点也有稳定顺序。
        std::sort(
            clusters.begin(),
            clusters.end(),
            [](const AnomalyCluster &lhs, const AnomalyCluster &rhs) {
                if (lhs.occurrences != rhs.occurrences) {
                    return lhs.occurrences > rhs.occurrences;
                }
                return lhs.signature < rhs.signature;
            });

        for (std::size_t i = 0; i < clusters.size(); ++i) {
            clusters[i].summary_id = BuildSummaryId(i + 1);
        }

        return clusters;
    }

private:
    // 时间字段目前只有 HH:MM:SS，直接按字符串比较即可满足当前样例日志的先后顺序。
    static void UpdateTimeRange(const LogRecord &record, AnomalyCluster *cluster) {
        if (cluster == nullptr || record.timestamp.empty()) {
            return;
        }

        if (cluster->first_seen.empty() || record.timestamp < cluster->first_seen) {
            cluster->first_seen = record.timestamp;
        }
        if (cluster->last_seen.empty() || record.timestamp > cluster->last_seen) {
            cluster->last_seen = record.timestamp;
        }
    }

    // 展示用来源位置优先保留 file:line，拿不到行号时退化成 file。
    static std::string BuildSource(const LogRecord &record) {
        if (record.source_file.empty()) {
            return "";
        }
        if (record.source_line <= 0) {
            return record.source_file;
        }

        std::ostringstream oss;
        oss << record.source_file << ":" << record.source_line;
        return oss.str();
    }

    // top_source 取簇内出现次数最多的 file:line，便于后面直接展示“高频来源位置”。
    static std::string FindTopSource(const std::vector<LogRecord> &records) {
        std::map<std::string, std::size_t> source_counts;
        for (const auto &record : records) {
            const std::string source = BuildSource(record);
            if (source.empty()) {
                continue;
            }
            source_counts[source] += 1;
        }

        std::string top_source;
        std::size_t top_count = 0;
        for (const auto &entry : source_counts) {
            if (entry.second > top_count) {
                top_source = entry.first;
                top_count = entry.second;
            }
        }

        return top_source;
    }

    // 当前摘要 ID 先按顺序生成，后续如需稳定 ID 再改成基于签名生成。
    static std::string BuildSummaryId(std::size_t index) {
        std::ostringstream oss;
        oss << "err-" << index;
        return oss.str();
    }

    SignatureBuilder signature_builder_;
};

}  // namespace ai_log_anomaly_summary
