#pragma once
#include "DataManager.hpp"

#include <sys/queue.h>
#include <event.h>
// for http
#include <evhttp.h>
#include <event2/http.h>

#include <fcntl.h>
#include <sys/stat.h>

#include <algorithm>
#include <cctype>
#include <ctime>
#include <regex>
#include "AnalysisDB.hpp"
#include "RequestTrace.hpp"

#include "base64.h" // 来自 cpp-base64 库

extern storage::DataManager *data_;
extern storage::AnalysisDB *analysis_db_;
namespace storage
{
    class Service
    {
    public:
        Service()
        {
#ifdef DEBUG_LOG
            mylog::GetLogger("asynclogger")->Debug("Service start(Construct)");
#endif
            server_port_ = Config::GetInstance()->GetServerPort();
            server_ip_ = Config::GetInstance()->GetServerIp();
            download_prefix_ = Config::GetInstance()->GetDownloadPrefix();
#ifdef DEBUG_LOG
            mylog::GetLogger("asynclogger")->Debug("Service end(Construct)");
#endif
        }
        bool RunModule()
        {
            // 1. 初始化环境
            event_base *base = event_base_new();
            if (base == NULL)
            {
                mylog::GetLogger("asynclogger")->Fatal("event_base_new err!");
                return false;
            }
            // 2. 设置监听的端口和地址
            sockaddr_in sin;
            memset(&sin, 0, sizeof(sin));
            sin.sin_family = AF_INET;
            sin.sin_port = htons(server_port_);
            // 3. http 服务器,创建evhttp上下文
            evhttp *httpd = evhttp_new(base);
            // 4. 绑定端口和ip
            if (evhttp_bind_socket(httpd, "0.0.0.0", server_port_) != 0)
            {
                mylog::GetLogger("asynclogger")->Fatal("evhttp_bind_socket failed!");
                return false;
            }
            // 5. 设定回调函数
            // 指定generic callback，也可以为特定的URI指定callback
            evhttp_set_gencb(httpd, GenHandler, NULL);

            if (base)
            {
#ifdef DEBUG_LOG
                mylog::GetLogger("asynclogger")->Debug("event_base_dispatch");
#endif
                // 开始事件循环
                if (-1 == event_base_dispatch(base))
                {
                    mylog::GetLogger("asynclogger")->Debug("event_base_dispatch err");
                }
            }
            if (base)
                // 释放事件基础 
                event_base_free(base);
            if (httpd)
                // 释放httpd
                evhttp_free(httpd);
            return true;
        }

    private:
        uint16_t server_port_;
        std::string server_ip_;
        std::string download_prefix_;

    private:
        static void GenHandler(struct evhttp_request *req, void *arg)
        {
            // 从请求中获取url然后获取path
            std::string path = evhttp_uri_get_path(evhttp_request_get_evhttp_uri(req));
            // 因为浏览器不能接受中文，所以会对url进行编码，所以这里需要解码一下才能得到正确的路径
            path = UrlDecode(path);
            mylog::GetLogger("asynclogger")->Info("get req, uri: %s", path.c_str());

            // 根据请求中的内容判断是什么请求
            // 这里是下载请求
            if (path.find("/download/") != std::string::npos)
            {
                Download(req, arg);
            }
            // 这里是上传
            else if (path == "/upload")
            {
                Upload(req, arg);
            }
            // 这里就是显示已存储文件列表，返回一个html页面给浏览器
            else if (path == "/")
            {
                ListShow(req, arg);
            }
            else
            {
                evhttp_send_reply(req, HTTP_NOTFOUND, "Not Found", NULL);
            }
        }

        static void Upload(struct evhttp_request *req, void *arg)
        {
            const std::string request_id = RequestTrace::GenerateUploadRequestId(); // 上传入口先绑定 request_id
            RequestTraceGuard trace_guard(request_id);
            mylog::GetLogger("asynclogger")->Info("Upload start");
            // 约定：请求中包含"low_storage"，说明请求中存在文件数据,并希望普通存储\
                包含"deep_storage"字段则压缩后存储
            // 获取请求体内容
            struct evbuffer *buf = evhttp_request_get_input_buffer(req);
            if (buf == nullptr)
            {
                mylog::GetLogger("asynclogger")->Info("evhttp_request_get_input_buffer is empty");
                return;
            }

            size_t len = evbuffer_get_length(buf); // 获取请求体的长度
            mylog::GetLogger("asynclogger")->Info("evbuffer_get_length is %u", len);
            if (0 == len)
            {
                evhttp_send_reply(req, HTTP_BADREQUEST, "file empty", NULL);
                mylog::GetLogger("asynclogger")->Info("request body is empty");
                return;
            }
            std::string content(len, 0);
            // 将请求体内容拷贝到content中
            if (-1 == evbuffer_copyout(buf, (void *)content.c_str(), len))
            {
                mylog::GetLogger("asynclogger")->Error("evbuffer_copyout error");
                // 复制出错，告知客户端服务器出错
                evhttp_send_reply(req, HTTP_INTERNAL, NULL, NULL);
                return;
            }

            // 获取文件名：从请求头中获取Filename字段
            std::string filename = evhttp_find_header(req->input_headers, "FileName");
            // 解码文件名
            filename = base64_decode(filename);

            // 获取存储类型，客户端自定义请求头 StorageType
            std::string storage_type = evhttp_find_header(req->input_headers, "StorageType");
            // 组织存储路径
            std::string storage_path;
            if (storage_type == "low")
            {
                storage_path = Config::GetInstance()->GetLowStorageDir();
            }
            else if (storage_type == "deep")
            {
                storage_path = Config::GetInstance()->GetDeepStorageDir();
            }
            else
            {
                // 告知客户端非法的存储类型
                mylog::GetLogger("asynclogger")->Info("evhttp_send_reply: HTTP_BADREQUEST");
                evhttp_send_reply(req, HTTP_BADREQUEST, "Illegal storage type", NULL);
                return;
            }

            // 如果不存在就创建low或deep目录
            FileUtil dirCreate(storage_path);
            dirCreate.CreateDirectory();

            // 目录创建后加可以加上文件名，这个就是最终要写入的文件路径
            storage_path += filename;
#ifdef DEBUG_LOG
            mylog::GetLogger("asynclogger")->Debug("storage_path:%s", storage_path.c_str());
#endif

            // 看路径里是low还是deep存储，是deep就压缩，是low就直接写入
            FileUtil fu(storage_path);
            if (storage_path.find("low_storage") != std::string::npos)
            {
                // 浅度存储分支：直接存磁盘里面
                if (fu.SetContent(content.c_str(), len) == false)
                {
                    // 写入错误
                    mylog::GetLogger("asynclogger")->Error("low_storage fail, evhttp_send_reply: HTTP_INTERNAL");
                    evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
                    return;
                }
                else
                {
                    // 写入成功
                    mylog::GetLogger("asynclogger")->Info("low_storage success");
                }
            }
            else
            {
                // 深度存储分支
                if (fu.Compress(content, Config::GetInstance()->GetBundleFormat()) == false)
                {
                    // 写入错误
                    mylog::GetLogger("asynclogger")->Error("deep_storage fail, evhttp_send_reply: HTTP_INTERNAL");
                    evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
                    return;
                }
                else
                {
                    mylog::GetLogger("asynclogger")->Info("deep_storage success");
                }
            }

            // 上传成功必须建立在元数据构造和元数据持久化都成功的前提上。
            // 这里不再做“事后查内存表”的弱校验，而是直接检查关键返回值。
            StorageInfo info;
            if (info.NewStorageInfo(storage_path) == false)
            {
                mylog::GetLogger("asynclogger")->Error("NewStorageInfo fail, evhttp_send_reply: HTTP_INTERNAL");
                evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
                return;
            }
            if (data_->Insert(info) == false)
            {
                mylog::GetLogger("asynclogger")->Error("data_->Insert fail, evhttp_send_reply: HTTP_INTERNAL");
                evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
                return;
            }
            if (analysis_db_ == nullptr || analysis_db_->Ready() == false)
            {
                mylog::GetLogger("asynclogger")->Error("analysis_db is not ready, evhttp_send_reply: HTTP_INTERNAL");
                evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
                return;
            }

            UploadEvent event;
            event.request_id = request_id;
            event.file_name = filename;
            event.storage_path = info.storage_path_;
            event.download_url = info.url_;
            event.storage_type = storage_type;
            event.upload_time = static_cast<std::int64_t>(std::time(nullptr));
            event.created_at = event.upload_time;
            if (analysis_db_->InsertUploadEvent(event) == false)
            {
                mylog::GetLogger("asynclogger")->Error("Insert upload_event fail: %s", analysis_db_->LastError().c_str());
                evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
                return;
            }

            evhttp_send_reply(req, HTTP_OK, "Success", NULL);
            mylog::GetLogger("asynclogger")->Info("upload finish:success");
        }

        static std::string TimetoStr(time_t t)
        {
            std::string tmp = std::ctime(&t);
            return tmp;
        }

        // 前端代码处理函数
        // 替换 Service.hpp 里的 generateModernFileList 函数
        // 只改这一个函数，其他代码不动

        static std::string
        generateModernFileList(const std::vector<StorageInfo> &files) {
          std::stringstream ss;

          // 工具栏（刷新按钮 + 文件数量）
          ss << "<div class='toolbar'>"
             << "<div class='toolbar-left'>"
             << "<button class='btn' onclick='location.reload()'>刷新</button>"
             << "</div>"
             << "<div class='toolbar-right'>"
             << "<span style='color:#aeaeb2;font-size:12px;'>共 "
             << files.size() << " 个文件</span>"
             << "</div>"
             << "</div>";

          if (files.empty()) {
            ss << "<div class='empty-state'>"
               << "<div class='empty-icon'>☁️</div>"
               << "<div class='empty-text'>暂无文件</div>"
               << "<div "
                  "class='empty-sub'>上传你的第一个文件，它将出现在这里</div>"
               << "</div>";
            return ss.str();
          }

          // 表头（仅 PC 端显示）
          ss << "<div class='file-header'>"
             << "<div class='file-header-name'>文件名</div>"
             << "<div class='file-header-type'>存储类型</div>"
             << "<div class='file-header-size'>大小</div>"
             << "<div class='file-header-date'>修改时间</div>"
             << "<div class='file-header-action'>操作</div>"
             << "</div>";

          for (const auto &file : files) {
            std::string filename = FileUtil(file.storage_path_).FileName();

            // 存储类型
            std::string storage_type = "low";
            if (file.storage_path_.find("deep") != std::string::npos)
              storage_type = "deep";

            // 文件图标颜色和文字
            std::string icon_bg = "#e8eaf0";
            std::string icon_color = "#555";
            std::string icon_char = "DOC";

            std::string ext = filename.substr(filename.find_last_of('.') + 1);
            std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);

            if (ext == "jpg" || ext == "jpeg" || ext == "png" || ext == "gif" ||
                ext == "bmp" || ext == "webp") {
              icon_bg = "#ffeef5";
              icon_color = "#c0406a";
              icon_char = "IMG";
            } else if (ext == "pdf") {
              icon_bg = "#ffeeee";
              icon_color = "#c04040";
              icon_char = "PDF";
            } else if (ext == "doc" || ext == "docx") {
              icon_bg = "#e8f1ff";
              icon_color = "#2a5cbf";
              icon_char = "DOC";
            } else if (ext == "xls" || ext == "xlsx") {
              icon_bg = "#eefff0";
              icon_color = "#2a8a40";
              icon_char = "XLS";
            } else if (ext == "zip" || ext == "rar" || ext == "7z") {
              icon_bg = "#fff8e8";
              icon_color = "#b06820";
              icon_char = "ZIP";
            } else if (ext == "mp4" || ext == "mov" || ext == "avi") {
              icon_bg = "#f0e8ff";
              icon_color = "#6a30c0";
              icon_char = "VID";
            } else if (ext == "mp3" || ext == "wav" || ext == "flac") {
              icon_bg = "#e8f8ff";
              icon_color = "#2090c0";
              icon_char = "AUD";
            }

            // 存储类型徽章样式
            std::string badge_class = (storage_type == "deep")
                                          ? "file-type-badge deep"
                                          : "file-type-badge";
            std::string badge_text =
                (storage_type == "deep") ? "深度存储" : "普通存储";

            // 格式化时间（去掉末尾换行）
            std::string time_str = TimetoStr(file.mtime_);
            if (!time_str.empty() && time_str.back() == '\n')
              time_str.pop_back();

            ss << "<div class='file-row' onclick=\"window.location='"
               << file.url_
               << "'\">"

               // ── 列1：图标 + 文件名
               << "<div class='file-name'>"
               << "<div class='file-icon' style='background:" << icon_bg
               << ";color:" << icon_color << ";'>" << icon_char << "</div>"
               << "<div class='file-name-text'>" << filename << "</div>"
               << "</div>"

               // ── 列2：存储类型
               << "<div class='file-type'>"
               << "<span class='" << badge_class << "'>" << badge_text
               << "</span>"
               << "</div>"

               // ── 列3：大小
               << "<div class='file-size'>" << formatSize(file.fsize_)
               << "</div>"

               // ── 列4：修改时间
               << "<div class='file-date'>" << time_str
               << "</div>"

               // ── 列5：下载按钮
               << "<div class='file-action'>"
               << "<button class='btn-dl' onclick='event.stopPropagation();"
                  "window.location=\""
               << file.url_ << "\"'>"
               << "下载</button>"
               << "</div>"

               // ── 手机端专用 meta 行（PC 端隐藏）
               << "<div class='file-meta'>"
               << "<span class='" << badge_class << "'>" << badge_text
               << "</span>"
               << "<span class='file-meta-size'>" << formatSize(file.fsize_)
               << "</span>"
               << "<span class='file-meta-date'>" << time_str << "</span>"
               << "</div>"

               << "</div>"; // end .file-row
          }

          return ss.str();
        }

        // 文件大小格式化函数
        static std::string formatSize(uint64_t bytes)
        {
            const char *units[] = {"B", "KB", "MB", "GB"};
            int unit_index = 0;
            double size = bytes;

            while (size >= 1024 && unit_index < 3)
            {
                size /= 1024;
                unit_index++;
            }

            std::stringstream ss;
            ss << std::fixed << std::setprecision(2) << size << " " << units[unit_index];
            return ss.str();
        }
        static void ListShow(struct evhttp_request *req, void *arg)
        {
            mylog::GetLogger("asynclogger")->Info("ListShow()");
            // 1. 获取所有的文件存储信息
            std::vector<StorageInfo> arry;
            data_->GetAll(&arry);

            // 读取模板文件
            std::ifstream templateFile("index.html");
            std::string templateContent(
                (std::istreambuf_iterator<char>(templateFile)),
                std::istreambuf_iterator<char>());

            // 替换html文件中的占位符
            //替换文件列表进html
            templateContent = std::regex_replace(templateContent,
                                                 std::regex("\\{\\{FILE_LIST\\}\\}"),
                                                 generateModernFileList(arry));
            //替换服务器地址进hrml
            templateContent = std::regex_replace(templateContent,
                                                 std::regex("\\{\\{BACKEND_URL\\}\\}"),
                                                "http://"+storage::Config::GetInstance()->GetServerIp()+":"+std::to_string(storage::Config::GetInstance()->GetServerPort()));
            // 获取请求的输出evbuffer
            struct evbuffer *buf = evhttp_request_get_output_buffer(req);
            auto response_body = templateContent;
            // 把前面的html数据给到evbuffer，然后设置响应头部字段，最后返回给浏览器
            evbuffer_add(buf, (const void *)response_body.c_str(), response_body.size());
            evhttp_add_header(req->output_headers, "Content-Type", "text/html;charset=utf-8");
            evhttp_send_reply(req, HTTP_OK, NULL, NULL);
            mylog::GetLogger("asynclogger")->Info("ListShow() finish");
        }
        static std::string GetETag(const StorageInfo &info)
        {
            // 自定义etag :  filename-fsize-mtime
            FileUtil fu(info.storage_path_);
            std::string etag = fu.FileName();
            etag += "-";
            etag += std::to_string(info.fsize_);
            etag += "-";
            etag += std::to_string(info.mtime_);
            return etag;
        }
        static void Download(struct evhttp_request *req, void *arg)
        {
            // 1. 获取客户端请求的资源路径path   req.path
            // 2. 根据资源路径，获取StorageInfo
            StorageInfo info;
            std::string resource_path = evhttp_uri_get_path(evhttp_request_get_evhttp_uri(req));
            resource_path = UrlDecode(resource_path);
            // 将path放到info中
            data_->GetOneByURL(resource_path, &info);
            mylog::GetLogger("asynclogger")->Info("request resource_path:%s", resource_path.c_str());
            // 默认下载路径为请求中的path
            std::string download_path = info.storage_path_;
            // 2.如果压缩过了就解压到新文件给用户下载
            if (info.storage_path_.find(Config::GetInstance()->GetLowStorageDir()) == std::string::npos)
            {
                // 从浅度存储路径中找请求中的文件，没找到进来当前分支，说明是深度存储
                // 深度存储的文件需要解压缩到浅度存储路径中才能被用户下载
                mylog::GetLogger("asynclogger")->Info("uncompressing:%s", info.storage_path_.c_str());
                FileUtil fu(info.storage_path_);
                // 重新拼接下载路径：默认浅度存储路径 + 请求中的文件名
                download_path = Config::GetInstance()->GetLowStorageDir() +
                                std::string(download_path.begin() + download_path.find_last_of('/') + 1, download_path.end());
                FileUtil dirCreate(Config::GetInstance()->GetLowStorageDir());
                // 创建目录
                dirCreate.CreateDirectory();
                fu.UnCompress(download_path); // 将文件解压到low_storage下去或者再创一个文件夹做中转
            }
            mylog::GetLogger("asynclogger")->Info("request download_path:%s", download_path.c_str());
            FileUtil fu(download_path);

            // 如果这个文件属于深度存储文件，但恢复到下载路径后仍然不存在，那说明服务端解压或恢复失败了
            if (fu.Exists() == false && info.storage_path_.find("deep_storage") != std::string::npos)
            {
                // 如果是压缩文件，且解压失败，是服务端的错误
                mylog::GetLogger("asynclogger")->Error("evhttp_send_reply: 500 - UnCompress failed");
                evhttp_send_reply(req, HTTP_INTERNAL, NULL, NULL);
            }
            else if (fu.Exists() == false && info.storage_path_.find("low_storage") == std::string::npos)
            {
                // 元数据存在但普通存储文件丢失，属于服务端状态异常
                mylog::GetLogger("asynclogger")->Error("evhttp_send_reply: 500 - low_storage file missing");
                evhttp_send_reply(req, HTTP_INTERNAL, "file not exists", NULL);
            }

            // 3.确认文件是否需要断点续传
            bool retrans = false;
            std::string old_etag;
            auto if_range = evhttp_find_header(req->input_headers, "If-Range");
            if (NULL != if_range)
            {
                old_etag = if_range;
                // 有If-Range字段且，这个字段的值与请求文件的最新etag一致则符合断点续传
                if (old_etag == GetETag(info))
                {
                    retrans = true;
                    mylog::GetLogger("asynclogger")->Info("%s need breakpoint continuous transmission", download_path.c_str());
                }
            }

            // 4. 读取文件数据，放入rsp.body中
            if (fu.Exists() == false)
            {
                mylog::GetLogger("asynclogger")->Info("%s not exists", download_path.c_str());
                download_path += "not exists";
                evhttp_send_reply(req, 404, download_path.c_str(), NULL);
                return;
            }
            evbuffer *outbuf = evhttp_request_get_output_buffer(req);
            int fd = open(download_path.c_str(), O_RDONLY);
            if (fd == -1)
            {
                mylog::GetLogger("asynclogger")->Error("open file error: %s -- %s", download_path.c_str(), strerror(errno));
                evhttp_send_reply(req, HTTP_INTERNAL, strerror(errno), NULL);
                return;
            }

            // 和前面用的evbuffer_add类似，但是效率更高，具体原因可以看函数声明
            // 这里和普通的open相比，evbuffer_add_file会在内核中直接把文件数据映射到内存中，避免了用户态和内核态之间的数据复制，所以效率更高
            /*       普通：磁盘 → 内核缓冲区 → 用户态内存 → 内核网络缓冲区 → 网卡
                sendfile：磁盘 → 内核缓冲区 → 内核网络缓冲区 → 网卡 */
            if (-1 == evbuffer_add_file(outbuf, fd, 0, fu.FileSize()))
            {
                mylog::GetLogger("asynclogger")->Error("evbuffer_add_file: %d -- %s -- %s", fd, download_path.c_str(), strerror(errno));
            }

            // 5. 设置响应头部字段： ETag， Accept-Ranges: bytes
            evhttp_add_header(req->output_headers, "Accept-Ranges", "bytes");
            evhttp_add_header(req->output_headers, "ETag", GetETag(info).c_str());
            evhttp_add_header(req->output_headers, "Content-Type", "application/octet-stream");
            if (retrans == false)
            {
                // 普通请求
                evhttp_send_reply(req, HTTP_OK, "Success", NULL);
                mylog::GetLogger("asynclogger")->Info("evhttp_send_reply: HTTP_OK");
            }
            else
            {
                // 断点续传请求
                evhttp_send_reply(req, 206, "breakpoint continuous transmission", NULL); // 区间请求响应的是206
                mylog::GetLogger("asynclogger")->Info("evhttp_send_reply: 206");
            }

            // 删除临时文件
            if (download_path != info.storage_path_)
            {
                remove(download_path.c_str()); // 删除文件
            }
        }
    };
}
