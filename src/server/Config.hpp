#pragma once

#include "Util.hpp"

#include <string>

namespace storage
{
    const char *Config_File = "Storage.conf";

    // 继续沿用单例读取服务端配置。
    // 这一版只补 analysis_db，不改原有配置口径。
    class Config
    {
    private:
        Config()
        {
            if (ReadConfig() == false)
            {
                mylog::GetLogger("asynclogger")->Fatal("ReadConfig failed");
                return;
            }
            mylog::GetLogger("asynclogger")->Info("ReadConfig complicate");
        }

    public:
        bool ReadConfig()
        {
            mylog::GetLogger("asynclogger")->Info("ReadConfig start");

            storage::FileUtil fu(Config_File);
            std::string content;
            if (!fu.GetContent(&content))
            {
                return false;
            }

            Json::Value root;
            storage::JsonUtil::UnSerialize(content, &root);

            server_port_ = root["server_port"].asInt();
            server_ip_ = root["server_ip"].asString();
            download_prefix_ = root["download_prefix"].asString();
            storage_info_ = root["storage_info"].asString();
            deep_storage_dir_ = root["deep_storage_dir"].asString();
            low_storage_dir_ = root["low_storage_dir"].asString();
            bundle_format_ = root["bundle_format"].asInt();

            // analysis_db 是新增配置项。
            // 缺失时默认使用 ./analysis.db，避免影响旧配置文件启动。
            if (root.isMember("analysis_db") && root["analysis_db"].isString())
            {
                analysis_db_ = root["analysis_db"].asString();
            }

            return true;
        }

        int GetServerPort()
        {
            return server_port_;
        }

        std::string GetServerIp()
        {
            return server_ip_;
        }

        std::string GetDownloadPrefix()
        {
            return download_prefix_;
        }

        int GetBundleFormat()
        {
            return bundle_format_;
        }

        std::string GetDeepStorageDir()
        {
            return deep_storage_dir_;
        }

        std::string GetLowStorageDir()
        {
            return low_storage_dir_;
        }

        std::string GetStorageInfoFile()
        {
            return storage_info_;
        }

        std::string GetAnalysisDbFile()
        {
            return analysis_db_;
        }

        static Config *GetInstance()
        {
            static Config instance;
            return &instance;
        }

    private:
        int server_port_ = 0;
        std::string server_ip_;
        std::string download_prefix_;
        std::string deep_storage_dir_;
        std::string low_storage_dir_;
        std::string storage_info_;
        std::string analysis_db_ = "./analysis.db";
        int bundle_format_ = 0;
    };
} // namespace storage
