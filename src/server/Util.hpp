#pragma once
#include "jsoncpp/json/json.h"
#include <cassert>
#include <sstream>
#include <memory>
#include "bundle.h"
#include "Config.hpp"
#include <iostream>
#include <experimental/filesystem>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <fstream>
#include "../../log_system/logs_code/MyLog.hpp"

namespace storage
{
    // 使用 C++17 filesystem 作为文件和目录操作的基础能力。
    namespace fs = std::experimental::filesystem;

    // 将一个 0~15 的数值转换成对应的十六进制字符。
    static unsigned char ToHex(unsigned char x)
    {
        return x > 9 ? x + 55 : x + 48;
    }

    // 将一个十六进制字符还原成对应的数值。
    static unsigned char FromHex(unsigned char x)
    {
        unsigned char y;
        if (x >= 'A' && x <= 'Z')
            y = x - 'A' + 10;
        else if (x >= 'a' && x <= 'z')
            y = x - 'a' + 10;
        else if (x >= '0' && x <= '9')
            y = x - '0';
        else
            assert(0);
        return y;
    }

    // 对 URL 编码后的字符串做解码，主要用于还原请求路径中的特殊字符。
    static std::string UrlDecode(const std::string &str)
    {
        std::string strTemp = "";
        size_t length = str.length();
        for (size_t i = 0; i < length; i++)
        {
            // if (str[i] == '+')
            //     strTemp += ' ';
            if (str[i] == '%')
            {
                // 确保后面还有两个字符
                assert(i + 2 < length);
                // fromHex 将十六进制字符转换成数值，乘以16得到高位，再加上低位，得到原始字符。
                unsigned char high = FromHex((unsigned char)str[++i]);
                unsigned char low = FromHex((unsigned char)str[++i]);
                strTemp += high * 16 + low;
            }
            else
                strTemp += str[i]; // 不是%直接追加
        }
        return strTemp;
    }

    // 文件工具类，统一封装文件读写、压缩解压和目录操作。
    class FileUtil
    {
    private:
        std::string filename_;

    public:
        // 使用目标文件路径初始化工具对象。
        FileUtil(const std::string &filename) : filename_(filename) {}

        ////////////////////////////////////////////
        // 文件基础操作
        /* 总体思路：弄一个stat结构体来保存文件状态信息 ，然后通过stat系统调用填充这个结构体 ，最后从结构体中提取所需信息 */

        // 获取文件大小，失败时返回 -1。
        int64_t FileSize()
        {
            // stat是获取文件状态信息的系统调用
            struct stat s;
            auto ret = stat(filename_.c_str(), &s); // 失败返回-1
            if (ret == -1)
            {
                mylog::GetLogger("asynclogger")->Info("%s, Get file size failed: %s", filename_.c_str(),strerror(errno));
                return -1;
            }
            return s.st_size;
        }

        // 获取文件最近访问时间，失败时返回 -1。
        time_t LastAccessTime()
        {
            struct stat s;
            auto ret = stat(filename_.c_str(), &s);
            if (ret == -1)
            {
                mylog::GetLogger("asynclogger")->Info("%s, Get file access time failed: %s", filename_.c_str(),strerror(errno));
                return -1;
            }
            return s.st_atime;
        }

        // 获取文件最近修改时间，失败时返回 -1。
        time_t LastModifyTime()
        {
            struct stat s;
            auto ret = stat(filename_.c_str(), &s);
            if (ret == -1)
            {
                mylog::GetLogger("asynclogger")->Info("%s, Get file modify time failed: %s",filename_.c_str(), strerror(errno));
                return -1;
            }
            return s.st_mtime;
        }

        // 从完整路径中提取文件名部分。
        std::string FileName()
        {
            auto pos = filename_.find_last_of("/");
            if (pos == std::string::npos)
                return filename_;
            return filename_.substr(pos + 1, std::string::npos);
        }

        // 从指定偏移量开始，读取指定长度的文件内容。
        bool GetPosLen(std::string *content, size_t pos, size_t len)
        {
            // 读取范围不能超过文件大小。
            if (pos + len > FileSize())
            {
                mylog::GetLogger("asynclogger")->Info("needed data larger than file size");
                return false;
            }

            // 以二进制方式打开文件。读取用户上传的文件需要以二进制的形式操作
            std::ifstream ifs;
            ifs.open(filename_.c_str(), std::ios::binary);
            if (ifs.is_open() == false)
            {
                mylog::GetLogger("asynclogger")->Info("%s,file open error",filename_.c_str());
                return false;
            }

            // 将文件读指针移动到指定位置，并读取对应长度的数据。
            ifs.seekg(pos, std::ios::beg); // 可以满足断点续传的需求（）
            content->resize(len); // 提前扩容
            ifs.read(&(*content)[0], len);
            if (!ifs.good())
            {
                mylog::GetLogger("asynclogger")->Info("%s,read file content error",filename_.c_str());
                ifs.close();
                return false;
            }
            ifs.close();

            return true;
        }

        // 读取整个文件内容。
        bool GetContent(std::string *content)
        {
            return GetPosLen(content, 0, FileSize());
        }

        // 将指定内容覆盖写入当前文件。
        bool SetContent(const char *content, size_t len)
        {
            std::ofstream ofs;
            ofs.open(filename_.c_str(), std::ios::binary);
            if (!ofs.is_open())
            {
                mylog::GetLogger("asynclogger")->Info("%s open error: %s", filename_.c_str(), strerror(errno));
                return false;
            }
            ofs.write(content, len);
            if (!ofs.good())
            {
                mylog::GetLogger("asynclogger")->Info("%s, file set content error",filename_.c_str());
                ofs.close();
                return false;
            }
            ofs.close(); // 记得关闭文件
            return true;
        }

        //////////////////////////////////////////////
        // 压缩与解压操作

        // 使用 bundle 库按指定格式压缩内容，并写入当前文件。深度存储分支
        bool Compress(const std::string &content, int format)
        {

            std::string packed = bundle::pack(format, content);
            if (packed.size() == 0)
            {
                mylog::GetLogger("asynclogger")->Info("Compress packed size error:%d", packed.size());
                return false;
            }
            // 将压缩后的数据写入目标文件。
            FileUtil f(filename_);
            if (f.SetContent(packed.c_str(), packed.size()) == false)
            {
                mylog::GetLogger("asynclogger")->Info("filename:%s, Compress SetContent error",filename_.c_str());
                return false;
            }
            return true;
        }

        // 读取当前压缩文件内容，解压后写入指定下载路径。
        bool UnCompress(std::string &download_path)
        {
            // 先读取压缩包原始数据。
            std::string body;
            if (this->GetContent(&body) == false)
            {
                mylog::GetLogger("asynclogger")->Info("filename:%s, uncompress get file content failed!",filename_.c_str());
                return false;
            }
            // 对压缩数据执行解压。
            std::string unpacked = bundle::unpack(body);
            // 将解压后的原始内容写入目标文件。
            FileUtil fu(download_path);
            if (fu.SetContent(unpacked.c_str(), unpacked.size()) == false)
            {
                mylog::GetLogger("asynclogger")->Info("filename:%s, uncompress write packed data failed!",filename_.c_str());
                return false;
            }
            return true;
        }

        ///////////////////////////////////////////
        // 目录相关操作

        // 判断当前路径对应的文件或目录是否存在。
        bool Exists()
        {
            return fs::exists(filename_);
        }

        // 创建当前路径对应的目录，已存在则直接返回成功。
        bool CreateDirectory()
        {
            if (Exists())
                return true;
            return fs::create_directories(filename_);
        }

        // 扫描目录中的普通文件，并将相对路径加入输出数组。
        bool ScanDirectory(std::vector<std::string> *arry)
        {
            for (auto &p : fs::directory_iterator(filename_))
            {
                if (fs::is_directory(p) == true)
                    continue;
                // relative_path 会保留当前扫描目录下的相对文件路径。
                arry->push_back(fs::path(p).relative_path().string());
            }
            return true;
        }
    };

    // JSON 工具类，负责 Json::Value 与字符串之间的双向转换。
    class JsonUtil
    {
    public:
        // 将 Json::Value 序列化为 UTF-8 字符串。
        static bool Serialize(const Json::Value &val, std::string *str)
        {
            Json::StreamWriterBuilder swb;
            swb["emitUTF8"] = true;
            std::unique_ptr<Json::StreamWriter> usw(swb.newStreamWriter());
            std::stringstream ss;
            if (usw->write(val, &ss) != 0)
            {
                mylog::GetLogger("asynclogger")->Info("serialize error");
                return false;
            }
            *str = ss.str();
            return true;
        }

        // 将 JSON 字符串反序列化为 Json::Value 对象。
        static bool UnSerialize(const std::string &str, Json::Value *val)
        {
            Json::CharReaderBuilder crb;
            std::unique_ptr<Json::CharReader> ucr(crb.newCharReader());
            std::string err;
            if (ucr->parse(str.c_str(), str.c_str() + str.size(), val, &err) == false)
            {
                mylog::GetLogger("asynclogger")->Info("parse error");
                return false;
            }
            return false;
        }
    };
}
