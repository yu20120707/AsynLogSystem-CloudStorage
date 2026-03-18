#pragma once

#include <cstdio>
#include <ctime>
#include <random>
#include <string>

namespace storage
{
    class RequestTrace /* 线程级 request_id 追踪，MVP 使用 thread_local */
    {
    public:
        static std::string GenerateUploadRequestId() /* 生成 upload_<时间戳>_<6位随机后缀> */
        {
            char time_buf[32];
            std::snprintf(time_buf, sizeof(time_buf), "%lld",
                          static_cast<long long>(std::time(nullptr)));
            return "upload_" + std::string(time_buf) + "_" + RandomHexSuffix(6);
        }

        static void SetCurrentRequestId(const std::string &request_id)
        {
            CurrentRequestIdStorage() = request_id;
        }

        static void ClearCurrentRequestId()
        {
            CurrentRequestIdStorage().clear();
        }

        static const std::string &CurrentRequestId()
        {
            return CurrentRequestIdStorage();
        }

        static std::string CurrentReqTag() /* 空 request_id 时返回空串，旧日志格式不变 */
        {
            const std::string &request_id = CurrentRequestId();
            if (request_id.empty())
            {
                return "";
            }
            return "[req:" + request_id + "] ";
        }

    private:
        static std::string &CurrentRequestIdStorage()
        {
            static thread_local std::string request_id;
            return request_id;
        }

        static std::string RandomHexSuffix(std::size_t len) /* 线程内复用随机引擎，避免额外锁 */
        {
            static const char kHexChars[] = "0123456789abcdef";
            static thread_local std::mt19937 generator(BuildSeed());

            std::uniform_int_distribution<int> dist(0, 15);
            std::string suffix;
            suffix.reserve(len);
            for (std::size_t i = 0; i < len; ++i)
            {
                suffix.push_back(kHexChars[dist(generator)]);
            }
            return suffix;
        }

        static std::mt19937::result_type BuildSeed()
        {
            std::random_device rd;
            return rd();
        }
    };

    class RequestTraceGuard /* RAII 绑定一次上传请求的 request_id */
    {
    public:
        explicit RequestTraceGuard(const std::string &request_id)
        {
            RequestTrace::SetCurrentRequestId(request_id);
        }

        ~RequestTraceGuard()
        {
            RequestTrace::ClearCurrentRequestId();
        }

        RequestTraceGuard(const RequestTraceGuard &) = delete;
        RequestTraceGuard &operator=(const RequestTraceGuard &) = delete;
    };
} // namespace storage
