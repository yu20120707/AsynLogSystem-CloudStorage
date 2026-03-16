# 文件下载 workflow

## 1. 这篇文档讲什么

这篇文档只讲下载链路：

**浏览器或客户端访问一个下载 URL 后，服务端是怎么根据 URL 找到文件、决定是否解压、是否断点续传，并最终把文件作为 HTTP 响应发回去的。**

下载链路是这个项目里最复杂的一条主线，因为它同时涉及：

- URL 到元数据的映射
- low / deep 两种存储分支
- 临时解压
- ETag 与断点续传
- `evbuffer_add_file` 回包

## 2. 下载总流程图

先记住总流程：

```text
客户端访问 GET /download/xxx
-> Service::GenHandler
-> Service::Download
-> 对 URL 做解码
-> DataManager::GetOneByURL 查元数据
-> 得到 storage_path
-> 如果是 deep 文件，先解压到 low_storage
-> 检查文件是否存在
-> 根据 If-Range 和 ETag 判断是否断点续传
-> open 文件
-> evbuffer_add_file 挂到响应缓冲区
-> 设置 Accept-Ranges / ETag / Content-Type
-> 返回 HTTP 200 或 206
-> 如有临时文件则删除
```

一句话概括：

**下载链路不是“拿 URL 直接去读文件”，而是先查元数据，再决定怎么把真实文件送回去。**

## 3. 请求是怎么进入 `Download()` 的

统一入口还是 `src/server/Service.hpp:89-117` 的 `GenHandler()`。

下载分支是：

```cpp
if (path.find("/download/") != std::string::npos)
{
    Download(req, arg);
}
```

所以这条链路是：

```text
GET /download/xxx
-> GenHandler()
-> Download()
```

## 4. 第一步：根据请求路径找到元数据

对应代码：`src/server/Service.hpp:396-405`

```cpp
StorageInfo info;
std::string resource_path = evhttp_uri_get_path(evhttp_request_get_evhttp_uri(req));
resource_path = UrlDecode(resource_path);
data_->GetOneByURL(resource_path, &info);
```

### 这一段在做什么

- 先从请求里取出路径，例如 `/download/test.txt`
- 再用 `UrlDecode()` 做解码
- 然后拿这个路径去 `DataManager` 中查对应的 `StorageInfo`

### `GetOneByURL()` 定义在哪里

在 `src/server/DataManager.hpp:178-189`

```cpp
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
```

这说明下载链路依赖的是：

```text
url_ -> StorageInfo
```

## 5. 第二步：判断这是普通文件还是深度存储文件

对应代码：`src/server/Service.hpp:406-421`

```cpp
std::string download_path = info.storage_path_;
if (info.storage_path_.find(Config::GetInstance()->GetLowStorageDir()) == std::string::npos)
{
    FileUtil fu(info.storage_path_);
    download_path = Config::GetInstance()->GetLowStorageDir() +
                    std::string(download_path.begin() + download_path.find_last_of('/') + 1, download_path.end());
    FileUtil dirCreate(Config::GetInstance()->GetLowStorageDir());
    dirCreate.CreateDirectory();
    fu.UnCompress(download_path);
}
```

### 这一段的意思

默认情况下：

```text
download_path = info.storage_path_
```

也就是“文件真实存在哪里，就从哪里下”。

但如果 `storage_path_` 不在 `low_storage` 下，就说明它是深度存储文件。  
这时服务端不会直接把压缩文件发给用户，而是：

1. 重新拼一个 `low_storage` 下的临时路径
2. 确保该目录存在
3. 先把深度存储文件解压到这个临时路径

### 解压逻辑在哪

底层函数在 `src/server/Util.hpp:214-232`

```cpp
bool UnCompress(std::string &download_path)
{
    std::string body;
    if (this->GetContent(&body) == false)
    {
        return false;
    }
    std::string unpacked = bundle::unpack(body);
    FileUtil fu(download_path);
    if (fu.SetContent(unpacked.c_str(), unpacked.size()) == false)
    {
        return false;
    }
    return true;
}
```

这条线的本质是：

```text
deep_storage 中的压缩文件
-> UnCompress()
-> low_storage 下的临时原文件
```

## 6. 第三步：检查下载文件是否存在

对应代码：`src/server/Service.hpp:423-438`

```cpp
FileUtil fu(download_path);
if (fu.Exists() == false && info.storage_path_.find("deep_storage") != std::string::npos)
{
    evhttp_send_reply(req, HTTP_INTERNAL, NULL, NULL);
}
else if (fu.Exists() == false && info.storage_path_.find("low_storage") == std::string::npos)
{
    evhttp_send_reply(req, HTTP_INTERNAL, "file not exists", NULL);
}
```

作者想表达的业务含义是：

- 如果 deep 文件解压后仍然没有恢复出来，属于服务端错误。
- 如果普通文件的元数据存在，但磁盘文件不见了，也是服务端状态异常。

## 7. 第四步：判断是否断点续传

对应代码：`src/server/Service.hpp:440-452`

```cpp
bool retrans = false;
auto if_range = evhttp_find_header(req->input_headers, "If-Range");
if (NULL != if_range)
{
    old_etag = if_range;
    if (old_etag == GetETag(info))
    {
        retrans = true;
    }
}
```

### `GetETag()` 怎么生成

定义在 `src/server/Service.hpp:385-394`

```cpp
std::string etag = fu.FileName();
etag += "-";
etag += std::to_string(info.fsize_);
etag += "-";
etag += std::to_string(info.mtime_);
```

也就是：

```text
ETag = 文件名-文件大小-修改时间
```

这一段的设计意图是：

- 客户端带 `If-Range`
- 服务端拿当前文件的 ETag 去比
- 一致则认为可以续传

## 8. 第五步：把文件挂到 HTTP 响应缓冲区

对应代码：`src/server/Service.hpp:455-479`

```cpp
evbuffer *outbuf = evhttp_request_get_output_buffer(req);
int fd = open(download_path.c_str(), O_RDONLY);
...
if (-1 == evbuffer_add_file(outbuf, fd, 0, fu.FileSize()))
{
    ...
}
```

### 这里做了什么

- 先拿到响应输出缓冲区 `outbuf`
- 再用 `open()` 打开真实文件
- 再用 `evbuffer_add_file()` 直接把文件挂进响应缓冲区

这一步的重点不是“读文件内容到字符串”，而是：

**尽量直接把文件作为响应输出的一部分发回去。**

## 9. 第六步：设置响应头并发送响应

对应代码：`src/server/Service.hpp:481-495`

```cpp
evhttp_add_header(req->output_headers, "Accept-Ranges", "bytes");
evhttp_add_header(req->output_headers, "ETag", GetETag(info).c_str());
evhttp_add_header(req->output_headers, "Content-Type", "application/octet-stream");
if (retrans == false)
{
    evhttp_send_reply(req, HTTP_OK, "Success", NULL);
}
else
{
    evhttp_send_reply(req, 206, "breakpoint continuous transmission", NULL);
}
```

这里的含义是：

- `Accept-Ranges: bytes`
- `ETag`
- `Content-Type: application/octet-stream`

最后根据 `retrans`：

- 普通下载返回 `200`
- 续传下载返回 `206`

## 10. 第七步：如果是临时解压文件，下载后删除

对应代码：`src/server/Service.hpp:498-501`

```cpp
if (download_path != info.storage_path_)
{
    remove(download_path.c_str());
}
```

这说明 deep 文件下载时会产生中转文件，发送完成后要清理掉。

## 11. 下载 workflow 的数据流

```text
请求 URL
-> UrlDecode
-> DataManager::GetOneByURL
-> StorageInfo
-> storage_path_
-> 如果 deep 则 UnCompress 到临时文件
-> open(download_path)
-> evbuffer_add_file
-> HTTP 响应体
```

## 12. 用“代码跳转链”再压缩一遍

```text
src/server/Service.hpp:99-101
GenHandler()
-> src/server/Service.hpp:396
Download()
-> src/server/Service.hpp:401-404
读取 URL 并 GetOneByURL()
-> src/server/Service.hpp:409-421
判断 low/deep 并按需解压
-> src/server/Util.hpp:214
UnCompress()
-> src/server/Service.hpp:427-438
做文件状态检查
-> src/server/Service.hpp:443-448
判断 If-Range 与 ETag
-> src/server/Service.hpp:464
open(download_path)
-> src/server/Service.hpp:476
evbuffer_add_file()
-> src/server/Service.hpp:482-494
设置响应头并返回 200/206
-> src/server/Service.hpp:499-501
删除临时文件
```

## 13. 这条 workflow 里你最该记住的点

- 下载不是直接拿 URL 读文件。
- `download_path` 和 `storage_path_` 不一定相同。
- `ETag` 和 `If-Range` 是断点续传入口。

## 14. 当前实现里很值得你主动指出的问题

- 当前代码虽然返回了 `206`，但还没有真正完整实现 `Range` 解析和区间发送。
- 部分 `evhttp_send_reply()` 后没有 `return`，错误分支不够干净。
- deep/low 判断仍然依赖路径字符串。

## 15. 一句话总结

文件下载 workflow 的本质是：**先通过下载 URL 查到文件元数据，再决定直接发送还是临时解压后发送，最后结合 ETag 和 If-Range 返回 `200` 或 `206` 响应。**
