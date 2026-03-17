#pragma once

#include <memory>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

#include "Config.hpp"
#include "Types.hpp"

#if defined(AI_LOG_ENABLE_LLM) && AI_LOG_ENABLE_LLM
#if __has_include(<curl/curl.h>) && __has_include("jsoncpp/json/json.h")
#include <curl/curl.h>
#include "jsoncpp/json/json.h"
#define AI_LOG_LLM_BACKEND_READY 1
#else
#define AI_LOG_LLM_BACKEND_READY 0
#endif
#else
#define AI_LOG_LLM_BACKEND_READY 0
#endif

namespace ai_log_anomaly_summary {

class SiliconFlowClient {
public:
    explicit SiliconFlowClient(RuntimeConfig config) : config_(std::move(config)) {}

    // 运行时是否具备最基本的调用条件。
    bool HasApiKey() const {
        return !config_.api_key.empty();
    }

    // 编译期是否启用了真实 LLM 后端。
    // 本地默认关闭，云服务器安装好 jsoncpp/libcurl 后再通过 make 开启。
    bool IsCompiledWithLlmBackend() const {
#if AI_LOG_LLM_BACKEND_READY
        return true;
#else
        return false;
#endif
    }

    // 阶段四统一从这里生成摘要。
    // 如果本地没开后端或没有 API Key，则退化成占位摘要，主路径仍然可运行。
    SummaryItem Summarize(const AnomalyCluster &cluster) const {
        SummaryItem item = BuildBaseItem(cluster);

        if (!HasApiKey()) {
            item.ai_title = "LLM skipped";
            item.ai_summary = "SILICONFLOW_API_KEY is not set, so the cluster was not sent to the model.";
            item.raw_response = "missing_api_key";
            return item;
        }

        if (!IsCompiledWithLlmBackend()) {
            item.ai_title = "LLM backend disabled";
            item.ai_summary =
                "The stage-four code path is ready, but this build was compiled without jsoncpp/libcurl support.";
            item.raw_response = "compiled_without_llm_backend";
            return item;
        }

#if AI_LOG_LLM_BACKEND_READY
        std::string response_body;
        std::string error;
        if (!SendRequest(cluster, &response_body, &error)) {
            item.ai_title = "LLM request failed";
            item.ai_summary = "The cluster could not be summarized because the remote request failed.";
            item.raw_response = error.empty() ? response_body : error;
            return item;
        }

        if (!ParseSummaryResponse(response_body, &item, &error)) {
            item.ai_title = "LLM parse failed";
            item.ai_summary = "The remote request succeeded, but the model response could not be parsed into the target schema.";
            item.raw_response = error.empty() ? response_body : error;
            return item;
        }

        return item;
#else
        return item;
#endif
    }

private:
    // 先把“无论是否真正调模型都应该保留”的基础字段填好。
    // 这样失败路径和成功路径都能复用同一份摘要对象骨架。
    SummaryItem BuildBaseItem(const AnomalyCluster &cluster) const {
        SummaryItem item;
        item.summary_id = cluster.summary_id;
        item.time_window_start = cluster.first_seen;
        item.time_window_end = cluster.last_seen;
        item.level = cluster.level;
        item.signature = cluster.signature;
        item.occurrences = cluster.occurrences;
        item.top_source = cluster.top_source;
        item.sample_logs = cluster.sample_logs;
        return item;
    }

#if AI_LOG_LLM_BACKEND_READY
    // 把 cluster 证据整理成 user prompt，避免把整份日志文件都喂给模型。
    std::string BuildUserPrompt(const AnomalyCluster &cluster) const {
        std::ostringstream oss;
        oss << "项目背景：C++ 异步日志系统，日志来自滚动文件，当前任务是对异常簇做结构化诊断摘要。\n";
        oss << "请只返回 JSON，不要输出额外解释。\n";
        oss << "异常信息如下：\n";
        oss << "- level: " << cluster.level << "\n";
        oss << "- summary_id: " << cluster.summary_id << "\n";
        oss << "- signature: " << cluster.signature << "\n";
        oss << "- occurrences: " << cluster.occurrences << "\n";
        oss << "- top_source: " << cluster.top_source << "\n";
        oss << "- first_seen: " << cluster.first_seen << "\n";
        oss << "- last_seen: " << cluster.last_seen << "\n";
        oss << "- sample_logs:\n";
        for (std::size_t i = 0; i < cluster.sample_logs.size(); ++i) {
            oss << "  " << (i + 1) << ". " << cluster.sample_logs[i] << "\n";
        }
        oss << "\n";
        oss << "目标字段：ai_title, ai_summary, likely_root_cause, impact, next_checks。\n";
        oss << "其中 next_checks 必须是字符串数组，其他字段必须是字符串。";
        return oss.str();
    }

    // System prompt 负责把输出格式和角色约束写死，降低自由发挥空间。
    std::string BuildSystemPrompt() const {
        return "你是 C++ 后端日志异常分析助手。"
               "你的任务是根据一个异常簇的证据生成结构化诊断摘要。"
               "只返回 JSON。"
               "不要输出 markdown、不要输出代码块、不要输出 schema 外字段。";
    }

    std::string BuildEndpointUrl() const {
        if (!config_.base_url.empty() && config_.base_url.back() == '/') {
            return config_.base_url + "chat/completions";
        }
        return config_.base_url + "/chat/completions";
    }

    Json::Value BuildJsonSchema() const {
        Json::Value schema;
        schema["type"] = "object";

        Json::Value properties(Json::objectValue);
        properties["ai_title"]["type"] = "string";
        properties["ai_summary"]["type"] = "string";
        properties["likely_root_cause"]["type"] = "string";
        properties["impact"]["type"] = "string";
        properties["next_checks"]["type"] = "array";
        properties["next_checks"]["items"]["type"] = "string";

        schema["properties"] = properties;

        Json::Value required(Json::arrayValue);
        required.append("ai_title");
        required.append("ai_summary");
        required.append("likely_root_cause");
        required.append("impact");
        required.append("next_checks");
        schema["required"] = required;
        schema["additionalProperties"] = false;
        return schema;
    }

    // 请求体采用 OpenAI 兼容 chat/completions 协议，模型名固定走当前配置。
    std::string BuildRequestBody(const AnomalyCluster &cluster) const {
        Json::Value root;
        root["model"] = config_.model;
        root["temperature"] = 0.2;
        root["max_tokens"] = 600;

        Json::Value messages(Json::arrayValue);
        Json::Value system_message;
        system_message["role"] = "system";
        system_message["content"] = BuildSystemPrompt();
        messages.append(system_message);

        Json::Value user_message;
        user_message["role"] = "user";
        user_message["content"] = BuildUserPrompt(cluster);
        messages.append(user_message);
        root["messages"] = messages;

        Json::Value response_format;
        response_format["type"] = "json_schema";

        Json::Value json_schema;
        json_schema["name"] = "anomaly_summary";
        json_schema["strict"] = true;
        json_schema["schema"] = BuildJsonSchema();
        response_format["json_schema"] = json_schema;
        root["response_format"] = response_format;

        Json::StreamWriterBuilder builder;
        builder["emitUTF8"] = true;
        return Json::writeString(builder, root);
    }

    static size_t WriteCallback(void *contents, size_t size, size_t nmemb, void *userp) {
        const size_t total_size = size * nmemb;
        std::string *buffer = static_cast<std::string *>(userp);
        if (buffer != nullptr && contents != nullptr) {
            buffer->append(static_cast<const char *>(contents), total_size);
        }
        return total_size;
    }

    bool SendRequest(const AnomalyCluster &cluster, std::string *response_body, std::string *error) const {
        if (response_body == nullptr || error == nullptr) {
            return false;
        }

        // libcurl 官方建议在真正发请求前做一次全局初始化。
        // 这里按最小实现放在请求入口，避免把初始化逻辑扩散到 main。
        if (curl_global_init(CURL_GLOBAL_DEFAULT) != CURLE_OK) {
            *error = "curl_global_init failed";
            return false;
        }

        CURL *curl = curl_easy_init();
        if (curl == nullptr) {
            *error = "curl_easy_init failed";
            return false;
        }

        struct curl_slist *headers = nullptr;
        const std::string authorization = "Authorization: Bearer " + config_.api_key;
        const std::string request_body = BuildRequestBody(cluster);

        headers = curl_slist_append(headers, "Content-Type: application/json");
        headers = curl_slist_append(headers, authorization.c_str());

        curl_easy_setopt(curl, CURLOPT_URL, BuildEndpointUrl().c_str());
        curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
        curl_easy_setopt(curl, CURLOPT_POST, 1L);
        curl_easy_setopt(curl, CURLOPT_POSTFIELDS, request_body.c_str());
        curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE, static_cast<long>(request_body.size()));
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, config_.request_timeout_seconds);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, WriteCallback);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, response_body);

        const CURLcode code = curl_easy_perform(curl);
        long http_code = 0;
        curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

        curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
        curl_global_cleanup();

        if (code != CURLE_OK) {
            *error = curl_easy_strerror(code);
            return false;
        }

        if (http_code < 200 || http_code >= 300) {
            std::ostringstream oss;
            oss << "http_status=" << http_code << " body=" << *response_body;
            *error = oss.str();
            return false;
        }

        return true;
    }

    static bool ParseJson(const std::string &text, Json::Value *root, std::string *error) {
        Json::CharReaderBuilder builder;
        std::unique_ptr<Json::CharReader> reader(builder.newCharReader());
        return reader->parse(text.c_str(), text.c_str() + text.size(), root, error);
    }

    // SiliconFlow 返回体仍然是 OpenAI 风格，真正的业务 JSON 在 choices[0].message.content 里。
    bool ParseSummaryResponse(const std::string &response_body, SummaryItem *item, std::string *error) const {
        if (item == nullptr || error == nullptr) {
            return false;
        }

        Json::Value response_root;
        if (!ParseJson(response_body, &response_root, error)) {
            return false;
        }

        const Json::Value choices = response_root["choices"];
        if (!choices.isArray() || choices.empty()) {
            *error = "response missing choices";
            return false;
        }

        const Json::Value content_node = choices[0]["message"]["content"];
        std::string content_text;
        if (content_node.isString()) {
            content_text = content_node.asString();
        } else {
            Json::StreamWriterBuilder builder;
            builder["emitUTF8"] = true;
            content_text = Json::writeString(builder, content_node);
        }

        Json::Value summary_root;
        if (!ParseJson(content_text, &summary_root, error)) {
            return false;
        }

        item->ai_title = summary_root.get("ai_title", "").asString();
        item->ai_summary = summary_root.get("ai_summary", "").asString();
        item->likely_root_cause = summary_root.get("likely_root_cause", "").asString();
        item->impact = summary_root.get("impact", "").asString();

        item->next_checks.clear();
        const Json::Value next_checks = summary_root["next_checks"];
        if (next_checks.isArray()) {
            for (const auto &entry : next_checks) {
                if (entry.isString()) {
                    item->next_checks.push_back(entry.asString());
                }
            }
        }

        item->raw_response.clear();
        return true;
    }
#endif

    RuntimeConfig config_;
};

}  // namespace ai_log_anomaly_summary
