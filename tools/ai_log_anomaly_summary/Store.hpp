#pragma once

#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "Types.hpp"

namespace ai_log_anomaly_summary {

namespace fs = std::filesystem;

class SummaryStore {
public:
    // 阶段五开始输出真实的摘要文件。
    // 这里仍然保持最小依赖，不强制要求 jsoncpp，直接手写稳定 JSON。
    bool Write(const SummaryOutput &output, const std::string &output_path) const {
        const fs::path path(output_path);
        if (path.has_parent_path()) {
            std::error_code ec;
            fs::create_directories(path.parent_path(), ec);
        }

        std::ofstream ofs(output_path.c_str(), std::ios::binary);
        if (!ofs.is_open()) {
            return false;
        }

        ofs << "{\n";
        WriteStringField(ofs, 1, "generated_at", output.generated_at, true);
        WriteNumberField(ofs, 1, "window_minutes", output.window_minutes, true);
        // total_clusters 反映“本轮实际检测到多少簇”，而 items 是落盘时保留下来的前 N 个。
        WriteNumberField(ofs, 1, "total_clusters", output.total_clusters, true);
        WriteItems(ofs, output.items);
        ofs << "}\n";
        return ofs.good();
    }

private:
    // 手写 JSON 时把缩进封装起来，后面调整输出格式时不需要逐处改空格。
    static void Indent(std::ofstream &ofs, int level) {
        for (int i = 0; i < level; ++i) {
            ofs << "  ";
        }
    }

    static void WriteStringField(std::ofstream &ofs,
                                 int indent_level,
                                 const std::string &key,
                                 const std::string &value,
                                 bool trailing_comma) {
        Indent(ofs, indent_level);
        ofs << "\"" << Escape(key) << "\": \"" << Escape(value) << "\"";
        if (trailing_comma) {
            ofs << ",";
        }
        ofs << "\n";
    }

    template <typename T>
    static void WriteNumberField(std::ofstream &ofs,
                                 int indent_level,
                                 const std::string &key,
                                 T value,
                                 bool trailing_comma) {
        Indent(ofs, indent_level);
        ofs << "\"" << Escape(key) << "\": " << value;
        if (trailing_comma) {
            ofs << ",";
        }
        ofs << "\n";
    }

    static void WriteStringArray(std::ofstream &ofs,
                                 int indent_level,
                                 const std::string &key,
                                 const std::vector<std::string> &values,
                                 bool trailing_comma) {
        Indent(ofs, indent_level);
        ofs << "\"" << Escape(key) << "\": [";
        if (!values.empty()) {
            ofs << "\n";
        }

        for (std::size_t i = 0; i < values.size(); ++i) {
            Indent(ofs, indent_level + 1);
            ofs << "\"" << Escape(values[i]) << "\"";
            if (i + 1 != values.size()) {
                ofs << ",";
            }
            ofs << "\n";
        }

        if (!values.empty()) {
            Indent(ofs, indent_level);
        }
        ofs << "]";
        if (trailing_comma) {
            ofs << ",";
        }
        ofs << "\n";
    }

    static void WriteItem(std::ofstream &ofs, const SummaryItem &item, bool trailing_comma) {
        ofs << "    {\n";
        WriteStringField(ofs, 3, "summary_id", item.summary_id, true);
        WriteStringField(ofs, 3, "time_window_start", item.time_window_start, true);
        WriteStringField(ofs, 3, "time_window_end", item.time_window_end, true);
        WriteStringField(ofs, 3, "level", item.level, true);
        WriteStringField(ofs, 3, "signature", item.signature, true);
        WriteNumberField(ofs, 3, "occurrences", item.occurrences, true);
        WriteStringField(ofs, 3, "top_source", item.top_source, true);
        WriteStringArray(ofs, 3, "sample_logs", item.sample_logs, true);
        WriteStringField(ofs, 3, "ai_title", item.ai_title, true);
        WriteStringField(ofs, 3, "ai_summary", item.ai_summary, true);
        WriteStringField(ofs, 3, "likely_root_cause", item.likely_root_cause, true);
        WriteStringField(ofs, 3, "impact", item.impact, true);
        WriteStringArray(ofs, 3, "next_checks", item.next_checks, true);
        WriteStringField(ofs, 3, "status", item.status, true);
        WriteStringField(ofs, 3, "raw_response", item.raw_response, false);
        ofs << "    }";
        if (trailing_comma) {
            ofs << ",";
        }
        ofs << "\n";
    }

    // items 数组保持稳定顺序输出，便于本地 diff 和后续接口直接复用。
    static void WriteItems(std::ofstream &ofs, const std::vector<SummaryItem> &items) {
        Indent(ofs, 1);
        ofs << "\"items\": [";
        if (!items.empty()) {
            ofs << "\n";
        }

        for (std::size_t i = 0; i < items.size(); ++i) {
            WriteItem(ofs, items[i], i + 1 != items.size());
        }

        if (!items.empty()) {
            Indent(ofs, 1);
        }
        ofs << "]\n";
    }

    // 转义最常见的 JSON 控制字符，保证输出文件能被后续接口或页面直接消费。
    static std::string Escape(const std::string &value) {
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
};

}  // namespace ai_log_anomaly_summary
