#pragma once

#include <cstdlib>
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
    // 这里不做复杂校验，只保证 happy path 下的参数能稳定落到 RuntimeConfig。
    static bool ParseArgs(int argc, char **argv, RuntimeConfig *config, std::string *error) {
        if (config == nullptr || error == nullptr) {
            return false;
        }

        // 环境变量优先作为默认配置来源，命令行参数再覆盖。
        config->api_key = ReadEnv("SILICONFLOW_API_KEY");
        const std::string env_base_url = ReadEnv("SILICONFLOW_BASE_URL");
        const std::string env_model = ReadEnv("SILICONFLOW_MODEL");
        if (!env_base_url.empty()) {
            config->base_url = env_base_url;
        }
        if (!env_model.empty()) {
            config->model = env_model;
        }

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
            << "  SILICONFLOW_MODEL\n";
        return oss.str();
    }

private:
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
