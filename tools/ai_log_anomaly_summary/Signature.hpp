#pragma once

#include <cctype>
#include <regex>
#include <string>

#include "Types.hpp"

namespace ai_log_anomaly_summary {

class SignatureBuilder {
public:
    // 阶段三开始把 payload 归一化成更稳定的异常签名。
    // 目标不是做百分之百通用的日志清洗，而是先覆盖当前项目里最常见的波动项：
    // 大小写差异、连续空白、十六进制地址、路径、fd/pid 以及纯数字。
    std::string NormalizePayload(const std::string &payload) const {
        std::string normalized = ToLowerAndCompactSpaces(payload);
        normalized = ReplaceHexAddresses(normalized);
        normalized = ReplacePathLikeTokens(normalized);
        normalized = ReplaceKeyedIds(normalized);
        normalized = ReplaceStandaloneNumbers(normalized);
        return normalized;
    }

    // 签名结构已经按技术文档固定为 level + source_file + normalized_payload。
    std::string Build(const LogRecord &record) const {
        return record.level + "|" + record.source_file + "|" + NormalizePayload(record.payload);
    }

private:
    static std::string ToLowerAndCompactSpaces(const std::string &payload) {
        std::string normalized;
        normalized.reserve(payload.size());

        bool last_was_space = false;
        for (const unsigned char ch : payload) {
            if (std::isspace(ch) != 0) {
                if (!last_was_space) {
                    normalized.push_back(' ');
                }
                last_was_space = true;
                continue;
            }

            normalized.push_back(static_cast<char>(std::tolower(ch)));
            last_was_space = false;
        }

        if (!normalized.empty() && normalized.front() == ' ') {
            normalized.erase(normalized.begin());
        }
        if (!normalized.empty() && normalized.back() == ' ') {
            normalized.pop_back();
        }
        return normalized;
    }

    // 形如 0x7ffde12ab0 这类地址每次运行都可能变化，聚类时应去掉。
    static std::string ReplaceHexAddresses(const std::string &text) {
        return std::regex_replace(text, std::regex("0x[0-9a-f]+"), "<id>");
    }

    // 这里优先替换项目里常见的相对路径和绝对路径，避免文件名波动把同类异常切碎。
    static std::string ReplacePathLikeTokens(const std::string &text) {
        std::string replaced = text;

        // 先处理 Unix 风格或相对路径，例如 ./tmp/a.txt、../logfile/x.log、/home/user/a。
        replaced = std::regex_replace(
            replaced,
            std::regex("((\\./|\\.\\./|/)[^\\s]+)"),
            "<path>");

        // 再处理 Windows 风格路径，例如 c:\temp\a.txt。
        replaced = std::regex_replace(
            replaced,
            std::regex("([a-z]:\\\\[^\\s]+)"),
            "<path>");

        return replaced;
    }

    // fd=12、pid=1234 这类键值对中的数字通常只是运行时上下文，不适合作为聚类键。
    static std::string ReplaceKeyedIds(const std::string &text) {
        std::string replaced = text;
        replaced = std::regex_replace(replaced, std::regex("\\b(fd|pid|tid)=\\d+\\b"), "$1=<id>");
        replaced = std::regex_replace(replaced, std::regex("\\b(fd|pid|tid):\\d+\\b"), "$1:<id>");
        return replaced;
    }

    // 最后再替换独立数字，避免把路径中的数字先打断。
    // 当前故意保留 errno 语义文本，例如 "permission denied"、"no such file or directory"。
    static std::string ReplaceStandaloneNumbers(const std::string &text) {
        return std::regex_replace(text, std::regex("\\b\\d+\\b"), "<num>");
    }
};

}  // namespace ai_log_anomaly_summary
