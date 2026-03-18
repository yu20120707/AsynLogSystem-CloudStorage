#pragma once
#include "Config.hpp"
#include <unordered_map>
#include <pthread.h>

namespace storage
{
    // 描述一个已存储文件的完整元数据。
    typedef struct StorageInfo
    {
        time_t mtime_; // 最后修改时间
        time_t atime_; // 最后访问时间
        size_t fsize_; // 文件大小
        std::string storage_path_; // 文件真实存储路径
        std::string url_;          // 对外暴露的下载 URL

        // 根据真实存储路径构造一条完整的文件元数据记录。
        bool NewStorageInfo(const std::string &storage_path)
        {
            mylog::GetLogger("asynclogger")->Info("NewStorageInfo start");
            FileUtil f(storage_path);
            if (!f.Exists())
            {
                mylog::GetLogger("asynclogger")->Info("file not exists");
                return false;
            }
            mtime_ = f.LastAccessTime();
            atime_ = f.LastModifyTime();
            fsize_ = f.FileSize();
            storage_path_ = storage_path;

            // 下载地址由下载前缀和文件名拼接而成。
            storage::Config *config = storage::Config::GetInstance();
            url_ = config->GetDownloadPrefix() + f.FileName();

            mylog::GetLogger("asynclogger")->Info(
                "download_url:%s,mtime_:%s,atime_:%s,fsize_:%d",
                url_.c_str(), ctime(&mtime_), ctime(&atime_), fsize_);
            mylog::GetLogger("asynclogger")->Info("NewStorageInfo end");
            return true;
        }
    } StorageInfo;

    class DataManager
    {
    private:
        std::string storage_file_;
        pthread_rwlock_t rwlock_;
        std::unordered_map<std::string, StorageInfo> table_;
        bool need_persist_;

    public:
        // 初始化元数据管理器，加载配置中的持久化文件并恢复内存索引。
        DataManager()
        {
            mylog::GetLogger("asynclogger")->Info("DataManager construct start");
            storage_file_ = storage::Config::GetInstance()->GetStorageInfoFile();
            pthread_rwlock_init(&rwlock_, NULL);
            need_persist_ = false;
            InitLoad();
            need_persist_ = true;
            mylog::GetLogger("asynclogger")->Info("DataManager construct end");
        }

        // 析构时释放读写锁资源。
        ~DataManager()
        {
            pthread_rwlock_destroy(&rwlock_);
        }

        // 程序启动时从持久化文件中恢复所有文件元数据。
        bool InitLoad()
        {
            mylog::GetLogger("asynclogger")->Info("init datamanager");
            storage::FileUtil f(storage_file_);
            if (!f.Exists())
            {
                mylog::GetLogger("asynclogger")->Info("there is no storage file info need to load");
                return true;
            }

            std::string body;
            if (!f.GetContent(&body))
                return false;

            // 将 JSON 反序列化后重新灌回内存表。
            Json::Value root;
            storage::JsonUtil::UnSerialize(body, &root);
            for (int i = 0; i < (int)root.size(); i++) {
              StorageInfo info;
              info.fsize_ = root[i]["fsize_"].asInt();
              info.atime_ = root[i]["atime_"].asInt();
              info.mtime_ = root[i]["mtime_"].asInt();
              info.storage_path_ = root[i]["storage_path_"].asString();
              info.url_ = root[i]["url_"].asString();
              Insert(info);
            }
            return true;
        }

        // 获取所有文件元数据，用于列表展示和持久化序列化。
        bool GetAll(std::vector<StorageInfo> *array) {
          pthread_rwlock_rdlock(&rwlock_);
          for (auto &e : table_) {
            array->push_back(e.second);
          }
          pthread_rwlock_unlock(&rwlock_);
          return true;
        }

        // 将当前内存中的元数据表序列化为 JSON 并写回磁盘。
        bool Storage()
        {
            mylog::GetLogger("asynclogger")->Info("message storage start");
            std::vector<StorageInfo> arr;
            if (!GetAll(&arr))
            {
                mylog::GetLogger("asynclogger")->Warn("GetAll fail,can't get StorageInfo");
                return false;
            }

            Json::Value root;
            for (auto e : arr)
            {
                Json::Value item;
                item["mtime_"] = (Json::Int64)e.mtime_;
                item["atime_"] = (Json::Int64)e.atime_;
                item["fsize_"] = (Json::Int64)e.fsize_;
                item["url_"] = e.url_.c_str();
                item["storage_path_"] = e.storage_path_.c_str();
                root.append(item);
            }

            // 将序列化后的字符串整体写入持久化文件。
            std::string body;
            JsonUtil::Serialize(root, &body);
            mylog::GetLogger("asynclogger")->Info("new message for StorageInfo:%s", body.c_str());

            FileUtil f(storage_file_);
            if (f.SetContent(body.c_str(), body.size()) == false)
                mylog::GetLogger("asynclogger")->Error("SetContent for StorageInfo Error");

            mylog::GetLogger("asynclogger")->Info("message storage end");
            return true;
        }

        // 插入一条新的文件元数据，并在需要时同步持久化。
        bool Insert(const StorageInfo &info)
        {
            mylog::GetLogger("asynclogger")->Info("data_message Insert start");
            pthread_rwlock_wrlock(&rwlock_);
            table_[info.url_] = info;
            pthread_rwlock_unlock(&rwlock_);
            if (need_persist_ == true && Storage() == false)
            {
                mylog::GetLogger("asynclogger")->Error("data_message Insert:Storage Error");
                return false;
            }
            mylog::GetLogger("asynclogger")->Info("data_message Insert end");
            return true;
        }

        // 更新已有的文件元数据，并立即写回持久化文件。
        bool Update(const StorageInfo &info)
        {
            mylog::GetLogger("asynclogger")->Info("data_message Update start");
            pthread_rwlock_wrlock(&rwlock_);
            table_[info.url_] = info;
            pthread_rwlock_unlock(&rwlock_);
            if (Storage() == false)
            {
                mylog::GetLogger("asynclogger")->Error("data_message Update:Storage Error");
                return false;
            }
            mylog::GetLogger("asynclogger")->Info("data_message Update end");
            return true;
        }

        // 根据下载 URL 查询对应的文件元数据。
        bool GetOneByURL(const std::string &key, StorageInfo *info)
        {
            pthread_rwlock_rdlock(&rwlock_);
            if (table_.find(key) == table_.end())
            {
                pthread_rwlock_unlock(&rwlock_);
                return false;
            }
            *info = table_[key];
            pthread_rwlock_unlock(&rwlock_);
            return true;
        }

        // 根据真实存储路径反查对应的文件元数据。
        bool GetOneByStoragePath(const std::string &storage_path, StorageInfo *info)
        {
            pthread_rwlock_rdlock(&rwlock_);
            for (auto e : table_)
            {
                if (e.second.storage_path_ == storage_path)
                {
                    *info = e.second;
                    pthread_rwlock_unlock(&rwlock_);
                    return true;
                }
            }
            pthread_rwlock_unlock(&rwlock_);
            return false;
        }

    }; // class DataManager
}
