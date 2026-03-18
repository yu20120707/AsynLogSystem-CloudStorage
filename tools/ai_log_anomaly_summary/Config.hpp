#pragma once

#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

namespace ai_log_anomaly_summary {

// 阶段三开始，工具的核心输入已经从“时间窗口”切换成“目标下载链接”。
// 这里保留 LLM 相关配置，为后续阶段继续复用。
struct RuntimeConfig {
    std::string db_path = "./src/server/analysis.db";
    std::string log_dir = "./src/server/logfile";
    std::string target_url;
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
    static bool ParseArgs(int argc, char **argv, RuntimeConfig *config, std::string *error) {
        if (config == nullptr || error == nullptr) {
            return false;
        }

        LoadConfFile("ai_summary.conf", config);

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

        for (int i = 1; i < argc; ++i) {
            const std::string arg = argv[i];
            if (arg == "--help" || arg == "-h") {
                config->show_help = true;
                continue;
            }

            if (arg == "--db") {
                if (!RequireValue(argc, argv, i, &config->db_path, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--log-dir") {
                if (!RequireValue(argc, argv, i, &config->log_dir, error)) {
                    return false;
                }
                continue;
            }

            if (arg == "--url") {
                if (!RequireValue(argc, argv, i, &config->target_url, error)) {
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

        // 阶段三开始按上传请求精确分析，所以目标 url 变成必填项。
        if (!config->show_help && config->target_url.empty()) {
            *error = "missing required argument: --url";
            return false;
        }

        return true;
    }

    static std::string HelpText(const std::string &program_name) {
        std::ostringstream oss;
        oss << "Usage: " << program_name << " [options]\n"
            << "Options:\n"
            << "  --db <path>             SQLite db path, default ./src/server/analysis.db\n"
            << "  --log-dir <path>        Log directory, default ./src/server/logfile\n"
            << "  --url <download_url>    Target download url, required\n"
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
            << "  ai_summary.conf         JSON-like config file, lower priority than env and CLI\n";
        return oss.str();
    }

private:
    // 保持简单文本解析，避免为了阶段三单独引入新的 JSON 依赖。
    static void LoadConfFile(const std::string &path, RuntimeConfig *config) {
        std::ifstream fin(path.c_str());
        if (!fin.is_open()) {
            return;
        }

        std::string line;
        while (std::getline(fin, line)) {
            const std::size_t start = line.find_first_not_of(" \t\r\n");
            if (start == std::string::npos || line[start] == '#' || line[start] == '/') {
                continue;
            }

            const std::size_t k1 = line.find('"');
            if (k1 == std::string::npos) {
                continue;
            }
            const std::size_t k2 = line.find('"', k1 + 1);
            if (k2 == std::string::npos) {
                continue;
            }
            const std::string key = line.substr(k1 + 1, k2 - k1 - 1);

            const std::size_t colon = line.find(':', k2 + 1);
            if (colon == std::string::npos) {
                continue;
            }

            std::string value_text = line.substr(colon + 1);
            const std::size_t last = value_text.find_last_not_of(" \t\r\n,");
            if (last != std::string::npos) {
                value_text = value_text.substr(0, last + 1);
            }
            const std::size_t value_start = value_text.find_first_not_of(" \t");
            if (value_start != std::string::npos) {
                value_text = value_text.substr(value_start);
            }

            if (!value_text.empty() && value_text.front() == '"') {
                const std::size_t v2 = value_text.find('"', 1);
                if (v2 == std::string::npos) {
                    continue;
                }
                const std::string value = value_text.substr(1, v2 - 1);
                if (key == "api_key") {
                    config->api_key = value;
                } else if (key == "base_url") {
                    config->base_url = value;
                } else if (key == "model") {
                    config->model = value;
                } else if (key == "db_path") {
                    config->db_path = value;
                } else if (key == "log_dir") {
                    config->log_dir = value;
                } else if (key == "target_url") {
                    config->target_url = value;
                } else if (key == "output_path") {
                    config->output_path = value;
                }
                continue;
            }

            char *end = nullptr;
            const unsigned long parsed = std::strtoul(value_text.c_str(), &end, 10);
            if (end == value_text.c_str()) {
                continue;
            }

            if (key == "timeout_seconds") {
                config->request_timeout_seconds = static_cast<int>(parsed);
            } else if (key == "max_items") {
                config->max_items = static_cast<std::size_t>(parsed);
            } else if (key == "sample_count") {
                config->sample_count = static_cast<std::size_t>(parsed);
            }
        }
    }

    static std::string ReadEnv(const char *name) {
        const char *value = std::getenv(name);
        return value == nullptr ? std::string() : std::string(value);
    }

    static bool RequireValue(int argc, char **argv, int &index, std::string *out, std::string *error) {
        if (index + 1 >= argc) {
            *error = "missing value for argument: " + std::string(argv[index]);
            return false;
        }
        *out = argv[++index];
        return true;
    }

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
