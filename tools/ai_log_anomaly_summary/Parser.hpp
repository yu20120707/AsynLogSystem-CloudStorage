#pragma once

#include <cctype>
#include <cstdlib>
#include <string>
#include <vector>

#include "Types.hpp"

namespace ai_log_anomaly_summary {

class Parser {
public:
    // 单行解析按“先切 payload，再取 level，再提取 logger/source”的顺序做。
    // 这样即使日志格式不完全规整，也能优先保住主路径字段。
    LogRecord ParseLine(const std::string &raw_line) const {
        LogRecord record;
        record.raw_line = raw_line;
        if (raw_line.empty()) {
            return record;
        }

        // 当前项目日志前缀和正文之间实际使用 '\t' 分隔。
        const std::size_t tab_pos = raw_line.find('\t');
        const std::string prefix =
            (tab_pos == std::string::npos) ? raw_line : raw_line.substr(0, tab_pos);

        record.payload =
            (tab_pos == std::string::npos) ? raw_line : raw_line.substr(tab_pos + 1);
        record.payload = Trim(record.payload);
        ExtractRequestIdPrefix(&record.payload, &record.request_id);

        record.level = DetectLevel(prefix);

        std::string timestamp_token;
        std::size_t cursor = 0;

        // 第一对 [] 基本就是时间字段，例如 [21:33:49]。
        if (ExtractBracketTokenAfter(prefix, 0, &timestamp_token, &cursor)) {
            record.timestamp = timestamp_token;
        }

        // 当前日志线程 id 那段括号不规整，所以不尝试解析线程 id，
        // 直接从 level 后面继续找 logger 和 source。
        if (!record.level.empty()) {
            const std::size_t level_pos = FindLevelTokenPos(prefix, record.level);
            if (level_pos != std::string::npos) {
                std::size_t token_cursor = level_pos + record.level.size() + 2;

                std::string logger_token;
                if (ExtractBracketTokenAfter(prefix, token_cursor, &logger_token, &token_cursor)) {
                    record.logger = logger_token;
                }

                std::string source_token;
                if (ExtractBracketTokenAfter(prefix, token_cursor, &source_token, &token_cursor)) {
                    ParseSourceLocation(source_token, &record.source_file, &record.source_line);
                }
            }
        }

        // 如果这一行没有 '\t'，至少保留裁剪后的整行，避免 payload 为空。
        if (record.payload.empty()) {
            record.payload = Trim(raw_line);
        }

        return record;
    }

    // 批量解析只负责逐行调用单行解析函数。
    std::vector<LogRecord> ParseLines(const std::vector<std::string> &raw_lines) const {
        std::vector<LogRecord> records;
        records.reserve(raw_lines.size());
        for (const auto &raw_line : raw_lines) {
            records.push_back(ParseLine(raw_line));
        }
        return records;
    }

private:
    // 当前先通过 `[LEVEL]` 片段做轻量识别。
    static std::string DetectLevel(const std::string &raw_line) {
        static const char *kLevels[] = {"TRACE", "DEBUG", "INFO", "WARN", "ERROR", "FATAL"};
        for (const char *level : kLevels) {
            const std::string pattern = "[" + std::string(level) + "]";
            if (raw_line.find(pattern) != std::string::npos) {
                return level;
            }
        }
        return "";
    }

    static std::string Trim(const std::string &text) {
        std::size_t start = 0;
        while (start < text.size() &&
               std::isspace(static_cast<unsigned char>(text[start])) != 0) {
            ++start;
        }

        std::size_t end = text.size();
        while (end > start &&
               std::isspace(static_cast<unsigned char>(text[end - 1])) != 0) {
            --end;
        }

        return text.substr(start, end - start);
    }

    // 上传链路日志会在 payload 前面统一追加 [req:xxx]。
    // 这里把 request_id 抽出来单独存储，并把 payload 还原成干净正文，
    // 避免后面的聚类把同一类异常按不同 request_id 切碎。
    static void ExtractRequestIdPrefix(std::string *payload, std::string *request_id) {
        if (payload == nullptr || request_id == nullptr) {
            return;
        }

        const std::string prefix = "[req:";
        if (payload->compare(0, prefix.size(), prefix) != 0) {
            return;
        }

        const std::size_t end = payload->find(']', prefix.size());
        if (end == std::string::npos) {
            return;
        }

        *request_id = payload->substr(prefix.size(), end - prefix.size());
        *payload = Trim(payload->substr(end + 1));
    }

    // 从指定位置开始提取下一对 [] 中的内容。
    // 注意这里要求本次 token 自己是规整的，所以不会去碰线程 id 那段异常格式。
    static bool ExtractBracketTokenAfter(const std::string &text,
                                         std::size_t from,
                                         std::string *token,
                                         std::size_t *next_pos) {
        if (token == nullptr) {
            return false;
        }

        const std::size_t left = text.find('[', from);
        if (left == std::string::npos) {
            return false;
        }

        const std::size_t right = text.find(']', left + 1);
        if (right == std::string::npos) {
            return false;
        }

        *token = text.substr(left + 1, right - left - 1);
        if (next_pos != nullptr) {
            *next_pos = right + 1;
        }
        return true;
    }

    static bool ParseSourceLocation(const std::string &token,
                                    std::string *source_file,
                                    int *source_line) {
        if (source_file == nullptr || source_line == nullptr) {
            return false;
        }

        const std::size_t colon_pos = token.rfind(':');
        if (colon_pos == std::string::npos) {
            *source_file = token;
            *source_line = 0;
            return false;
        }

        const std::string line_text = token.substr(colon_pos + 1);
        if (line_text.empty()) {
            *source_file = token;
            *source_line = 0;
            return false;
        }

        for (char ch : line_text) {
            if (std::isdigit(static_cast<unsigned char>(ch)) == 0) {
                *source_file = token;
                *source_line = 0;
                return false;
            }
        }

        *source_file = token.substr(0, colon_pos);
        *source_line = std::stoi(line_text);
        return true;
    }

    static std::size_t FindLevelTokenPos(const std::string &text, const std::string &level) {
        return text.find("[" + level + "]");
    }
};

}  // namespace ai_log_anomaly_summary
