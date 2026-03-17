#pragma once

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace ai_log_anomaly_summary {

// 运行时配置统一收口到这里。
// 当前阶段保持字段克制，只保留实现计划里已经拍板的核心参数。
struct RuntimeConfig {
    std::string log_dir = "./src/server/logfile";
    int window_minutes = 60;
    // 需求和技术文档当前都约定把运行结果放到 ./logfile/ 目录下，
    // 避免把生成文件混进源码目录。
    std::string output_path = "./logfile/anomaly_summary.json";
    std::size_t max_items = 10;
    std::size_t sample_count = 3;
    std::string api_key;
    std::string base_url = "https://api.siliconflow.cn/v1";
    std::string model = "Qwen/Qwen2.5-7B-Instruct";
    int request_timeout_seconds = 30;
    bool show_help = false;
};

class ConfigParser {
public:
    // 解析命令行参数，并在进入主流程前把环境变量默认值合并进配置。
    // 优先级：ai_summary.conf < 环境变量 < 命令行参数。
    static bool ParseArgs(int argc, char **argv, RuntimeConfig *config, std::string *error) {
        if (config == nullptr || error == nullptr) {
            return false;
        }

        // 第一优先级：从 ai_summary.conf 读取基础配置。
        // 文件不存在时静默跳过，不影响其他来源正常工作。
        LoadConfFile("ai_summary.conf", config);

        // 第二优先级：环境变量覆盖配置文件中的值。
        const std::string env_api_key = ReadEnv("SILICONFLOW_API_KEY");
        if (!env_api_key.empty()) {
            config->api_key = env_api_key;
        }
        const std::string env_base_url = ReadEnv("SILICONFLOW_BASE_URL");
        if (!env_base_url.empty()) {
            config->base_url = env_base_url;
        }
        const std::string env_model = ReadEnv("SILICONFLOW_MODEL");
        if (!env_model.empty()) {
            config->model = env_model;
        }

        // 第三优先级：命令行参数优先级最高，直接覆盖。
        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help" || arg == "-h") {
                config->show_help = true;
                continue;
            }

            if (arg == "--log-dir") {
                if (!RequireValue(argc, argv, i, &config->log_dir, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--window") {
                if (!RequireInt(argc, argv, i, &config->window_minutes, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--output") {
                if (!RequireValue(argc, argv, i, &config->output_path, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--max-items") {
                if (!RequireSize(argc, argv, i, &config->max_items, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--sample-count") {
                if (!RequireSize(argc, argv, i, &config->sample_count, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--base-url") {
                if (!RequireValue(argc, argv, i, &config->base_url, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--model") {
                if (!RequireValue(argc, argv, i, &config->model, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--timeout") {
                if (!RequireInt(argc, argv, i, &config->request_timeout_seconds, error)) {
                    return false;
                }
                continue;
            }

            *error = "unknown argument: " + arg;
            return false;
        }

        return true;
    }

    // 帮助信息尽量与技术文档的参数口径一致，方便后续演示时直接展示。
    static std::string HelpText(const std::string &program_name) {
        std::ostringstream oss;
        oss << "Usage: " << program_name << " [options]\n"
            << "Options:\n"
            << "  --log-dir <path>        Log directory, default ./src/server/logfile\n"
            << "  --window <minutes>      Time window in minutes, default 60\n"
            << "  --output <path>         Output file path, default ./logfile/anomaly_summary.json\n"
            << "  --max-items <count>     Max clusters to keep, default 10\n"
            << "  --sample-count <count>  Sample logs kept per cluster, default 3\n"
            << "  --base-url <url>        SiliconFlow base URL, default from env or https://api.siliconflow.cn/v1\n"
            << "  --model <name>          Model name, default from env or Qwen/Qwen2.5-7B-Instruct\n"
            << "  --timeout <seconds>     Request timeout, default 30\n"
            << "  -h, --help              Show this help text\n"
            << "\n"
            << "Environment:\n"
            << "  SILICONFLOW_API_KEY\n"
            << "  SILICONFLOW_BASE_URL\n"
            << "  SILICONFLOW_MODEL\n"
            << "\n"
            << "Config file:\n"
            << "  ai_summary.conf         JSON 配置文件，与可执行文件同目录，优先级低于环境变量\n";
        return oss.str();
    }

private:
    // 从 ai_summary.conf 读取配置，使用简单的逐行文本解析，
    // 不引入 jsoncpp 依赖，保证非 ENABLE_STAGE4_LLM 构建也能正常读取配置文件。
    // 支持格式："key" : "value" 或 "key" : number，忽略注释行和空行。
    static void LoadConfFile(const std::string &path, RuntimeConfig *config) {
        std::ifstream fin(path);
        if (!fin.is_open()) {
            return;
        }
        std::string line;
        while (std::getline(fin, line)) {
            // 去掉首尾空白
            const std::size_t start = line.find_first_not_of(" \t\r\n");
            if (start == std::string::npos || line[start] == '#' || line[start] == '/') {
                continue;
            }
            // 找到第一个 " 包裹的 key
            const std::size_t k1 = line.find('"');
            if (k1 == std::string::npos) continue;
            const std::size_t k2 = line.find('"', k1 + 1);
            if (k2 == std::string::npos) continue;
            const std::string key = line.substr(k1 + 1, k2 - k1 - 1);

            // 找冒号后面的值
            const std::size_t colon = line.find(':', k2 + 1);
            if (colon == std::string::npos) continue;
            const std::string val_part = line.substr(colon + 1);

            // 去掉末尾逗号
            std::string val_trim = val_part;
            const std::size_t last = val_trim.find_last_not_of(" \t\r\n,");
            if (last != std::string::npos) val_trim = val_trim.substr(0, last + 1);
            const std::size_t vstart = val_trim.find_first_not_of(" \t");
            if (vstart != std::string::npos) val_trim = val_trim.substr(vstart);

            // 字符串值（带引号）
            if (!val_trim.empty() && val_trim.front() == '"') {
                const std::size_t v1 = val_trim.find('"');
                const std::size_t v2 = val_trim.find('"', v1 + 1);
                if (v2 == std::string::npos) continue;
                const std::string val = val_trim.substr(v1 + 1, v2 - v1 - 1);
                if (key == "api_key")   config->api_key   = val;
                if (key == "base_url")  config->base_url  = val;
                if (key == "model")     config->model     = val;
                if (key == "log_dir")   config->log_dir   = val;
                if (key == "output_path") config->output_path = val;
            } else {
                // 数值
                char *end = nullptr;
                const long lv = std::strtol(val_trim.c_str(), &end, 10);
                if (end != val_trim.c_str()) {
                    if (key == "timeout_seconds")  config->request_timeout_seconds = static_cast<int>(lv);
                    if (key == "window_minutes")   config->window_minutes          = static_cast<int>(lv);
                    if (key == "max_items")        config->max_items               = static_cast<std::size_t>(lv);
                    if (key == "sample_count")     config->sample_count            = static_cast<std::size_t>(lv);
                }
            }
        }
    }

    // 读取环境变量时返回空字符串而不是抛异常，主流程再决定是否必须依赖该值。
    static std::string ReadEnv(const char *name) {
        const char *value = std::getenv(name);
        return value == nullptr ? std::string() : std::string(value);
    }

    // 带值参数共用这一层读取逻辑，避免每个选项都重复写边界判断。
    static bool RequireValue(int argc, char **argv, int &index, std::string *out, std::string *error) {
        if (index + 1 >= argc) {
            *error = "missing value for argument: " + std::string(argv[index]);
            return false;
        }
        *out = argv[++index];
        return true;
    }

    // 数值参数统一在这里做最小转换校验。
    static bool RequireInt(int argc, char **argv, int &index, int *out, std::string *error) {
        std::string value;
        if (!RequireValue(argc, argv, index, &value, error)) {
            return false;
        }

        char *end = nullptr;
        const long parsed = std::strtol(value.c_str(), &end, 10);
        if (end == value.c_str() || *end != '\0') {
            *error = "invalid integer value: " + value;
            return false;
        }
        *out = static_cast<int>(parsed);
        return true;
    }

    // `max-items` 和 `sample-count` 本质上是无符号计数，这里单独做一层解析。
    static bool RequireSize(int argc, char **argv, int &index, std::size_t *out, std::string *error) {
        std::string value;
        if (!RequireValue(argc, argv, index, &value, error)) {
            return false;
        }

        char *end = nullptr;
        const unsigned long parsed = std::strtoul(value.c_str(), &end, 10);
        if (end == value.c_str() || *end != '\0') {
            *error = "invalid size value: " + value;
            return false;
        }
        *out = static_cast<std::size_t>(parsed);
        return true;
    }
};

}  // namespace ai_log_anomaly_summary
