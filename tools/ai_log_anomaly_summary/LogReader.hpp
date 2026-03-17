#pragma once

#include <algorithm>
#include <filesystem>
#include <fstream>  
#include <string>
#include <vector>

namespace ai_log_anomaly_summary {

namespace fs = std::filesystem;

class LogReader {
public:
    // 扫描日志目录下的所有 .log 文件。
    // 第一版不做递归扫描，只处理当前目录，便于控制行为和调试范围。
    std::vector<std::string> ListLogFiles(const std::string &log_dir) const {
        std::vector<std::string> files;

        if (!fs::exists(log_dir) || !fs::is_directory(log_dir)) {
            return files;
        }

        for (const auto &entry : fs::directory_iterator(log_dir)) {
            if (!entry.is_regular_file()) {
                continue;
            }
            if (entry.path().extension() != ".log") {
                continue;
            }
            files.push_back(entry.path().string());
        }

        // 固定排序后，联调和演示时每次输出顺序更稳定。
        std::sort(files.begin(), files.end());
        return files;
    }

    // 把多个日志文件按行读取成一批原始文本。
    // 这里先把空行过滤掉，减少后续解析噪声。
    std::vector<std::string> ReadAllLines(const std::vector<std::string> &file_paths) const {
        std::vector<std::string> lines;

        for (const auto &file_path : file_paths) {
            std::ifstream ifs(file_path.c_str(), std::ios::binary);
            if (!ifs.is_open()) {
                continue;
            }

            std::string line;
            bool first_line = true;
            while (std::getline(ifs, line)) {
                // 兼容 CRLF 文件，避免行尾残留 '\r' 影响后续解析。
                if (!line.empty() && line.back() == '\r') {
                    line.pop_back();
                }
                // 某些编辑器写出的 UTF-8 日志首行会带 BOM。
                // 如果不去掉，后续 sample_logs 和原始行展示里会出现一个不可见字符。
                if (first_line && line.size() >= 3 &&
                    static_cast<unsigned char>(line[0]) == 0xEF &&
                    static_cast<unsigned char>(line[1]) == 0xBB &&
                    static_cast<unsigned char>(line[2]) == 0xBF) {
                    line.erase(0, 3);
                }
                first_line = false;
                if (line.empty()) {
                    continue;
                }
                lines.push_back(line);
            }
        }

        return lines;
    }
};

}  // namespace ai_log_anomaly_summary
