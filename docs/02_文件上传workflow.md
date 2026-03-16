# 文件上传 workflow

## 1. 这篇文档讲什么

这篇文档只讲一条主线：

**客户端发起一次上传请求后，服务端是怎么接收文件、决定存储方式、把文件写到磁盘，并把元数据记录下来的。**

如果你能把这条链路讲清楚，后面面试时就不只是会说“我做了上传接口”，而是能真正说明：

- 请求是怎么进来的。
- 文件内容最后写到了哪里。
- 为什么还要单独维护元数据。
- 为什么会有 `low` 和 `deep` 两种存储方式。

## 2. 先看上传接口长什么样

上传接口在 `src/server/Service.hpp` 的 `Upload()` 中处理，路径是：

```text
POST /upload
```

从代码实现来看，上传请求至少依赖两类输入：

- 请求头
- `FileName`：Base64 编码后的文件名。
- `StorageType`：存储类型，取值为 `low` 或 `deep`。
- 请求体
- 文件的二进制内容。

对应代码位置：

- `src/server/Service.hpp:125-156`

## 3. 上传总流程图

先把整条链路记成下面这样：

```text
客户端发起 POST /upload
-> Service::GenHandler 判断路径
-> Service::Upload
-> 读取请求体中的文件内容
-> 解析请求头中的 FileName / StorageType
-> 选择 low_storage 或 deep_storage
-> 创建目标目录
-> 普通存储直接写文件，深度存储先压缩再写文件
-> 生成 StorageInfo 元数据
-> DataManager::Insert
-> DataManager::Storage
-> 把元数据写入 storage.data
-> 返回 HTTP 200
```

你现在先记住一句话：

**上传链路实际上同时做了两件事：一件是保存文件内容，另一件是保存文件档案。**

## 4. 上传请求是怎么进入 `Upload()` 的

统一入口在 `src/server/Service.hpp:89-117` 的 `GenHandler()`：

```cpp
else if (path == "/upload")
{
    Upload(req, arg);
}
```

这说明上传 workflow 的真正入口不是 `Upload()` 本身，而是：

```text
GenHandler()
-> Upload()
```

## 5. 第一步：读取请求体中的文件内容

对应代码：`src/server/Service.hpp:125-148`

关键逻辑如下：

```cpp
struct evbuffer *buf = evhttp_request_get_input_buffer(req);
size_t len = evbuffer_get_length(buf);
std::string content(len, 0);
if (-1 == evbuffer_copyout(buf, (void *)content.c_str(), len))
{
    evhttp_send_reply(req, HTTP_INTERNAL, NULL, NULL);
    return;
}
```

### 这一段在做什么

- 先通过 `evhttp_request_get_input_buffer(req)` 拿到请求体缓冲区。
- 再通过 `evbuffer_get_length(buf)` 拿到请求体长度。
- 然后把请求体里的二进制内容复制到 `content` 字符串里。

### 这里的数据流

```text
HTTP 请求体
-> libevent 输入缓冲区 evbuffer
-> std::string content
```

### 这里还做了什么校验

在 `src/server/Service.hpp:134-138`，如果请求体长度为 0，会直接返回：

```cpp
evhttp_send_reply(req, HTTP_BADREQUEST, "file empty", NULL);
```

## 6. 第二步：从请求头里拿文件名和存储类型

对应代码：`src/server/Service.hpp:150-173`

```cpp
std::string filename = evhttp_find_header(req->input_headers, "FileName");
filename = base64_decode(filename);

std::string storage_type = evhttp_find_header(req->input_headers, "StorageType");
```

### 文件名为什么要做 Base64 解码

因为文件名里可能有中文、空格或其他特殊字符，直接放进 HTTP 头不够稳。  
所以客户端先把文件名做 Base64 编码，服务端再解码回来。

### 存储类型是怎么决定存储目录的

代码在 `src/server/Service.hpp:158-166`：

```cpp
if (storage_type == "low")
{
    storage_path = Config::GetInstance()->GetLowStorageDir();
}
else if (storage_type == "deep")
{
    storage_path = Config::GetInstance()->GetDeepStorageDir();
}
```

也就是说：

- `low` -> `low_storage`
- `deep` -> `deep_storage`

如果既不是 `low` 也不是 `deep`，则在 `src/server/Service.hpp:167-172` 返回 `HTTP_BADREQUEST`。

## 7. 第三步：创建目标目录并拼接最终文件路径

对应代码：`src/server/Service.hpp:175-180`

```cpp
FileUtil dirCreate(storage_path);
dirCreate.CreateDirectory();
storage_path += filename;
```

底层真正创建目录的逻辑在 `src/server/Util.hpp:245-249`：

```cpp
bool CreateDirectory()
{
    if (Exists())
        return true;
    return fs::create_directories(filename_);
}
```

这一步完成后，服务端已经知道：

- 文件内容在 `content`
- 文件最终应该写到 `storage_path`

## 8. 第四步：low 分支直接写文件，deep 分支先压缩再写

对应代码：`src/server/Service.hpp:185-217`

### 8.1 普通存储分支

```cpp
if (storage_path.find("low_storage") != std::string::npos)
{
    if (fu.SetContent(content.c_str(), len) == false)
    {
        evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
        return;
    }
}
```

实际写文件的底层函数在 `src/server/Util.hpp:170-187`：

```cpp
bool SetContent(const char *content, size_t len)
{
    std::ofstream ofs;
    ofs.open(filename_.c_str(), std::ios::binary);
    ...
    ofs.write(content, len);
    ...
    return true;
}
```

这条支线可以记成：

```text
content
-> FileUtil::SetContent
-> 直接写入 low_storage/文件名
```

### 8.2 深度存储分支

```cpp
else
{
    if (fu.Compress(content, Config::GetInstance()->GetBundleFormat()) == false)
    {
        evhttp_send_reply(req, HTTP_INTERNAL, "server error", NULL);
        return;
    }
}
```

底层压缩逻辑在 `src/server/Util.hpp:194-210`：

```cpp
std::string packed = bundle::pack(format, content);
FileUtil f(filename_);
if (f.SetContent(packed.c_str(), packed.size()) == false)
{
    return false;
}
```

这条支线的意思是：

```text
content
-> bundle::pack 压缩
-> FileUtil::SetContent
-> 写入 deep_storage/文件名
```

## 9. 第五步：生成元数据 `StorageInfo`

对应代码：`src/server/Service.hpp:219-222`

```cpp
StorageInfo info;
info.NewStorageInfo(storage_path);
data_->Insert(info);
```

这里开始进入“文件档案”这条线。

### `NewStorageInfo()` 做了什么

定义在 `src/server/DataManager.hpp:18-40`

```cpp
bool NewStorageInfo(const std::string &storage_path)
{
    FileUtil f(storage_path);
    mtime_ = f.LastAccessTime();
    atime_ = f.LastModifyTime();
    fsize_ = f.FileSize();
    storage_path_ = storage_path;
    url_ = config->GetDownloadPrefix() + f.FileName();
    return true;
}
```

它会把一个真实文件，转成一条完整的元数据记录，主要包括：

- 文件大小 `fsize_`
- 访问时间 `atime_`
- 修改时间 `mtime_`
- 文件真实存储路径 `storage_path_`
- 对外下载 URL `url_`

## 10. 第六步：把元数据交给 `DataManager`

调用位置仍然是 `src/server/Service.hpp:222`：

```cpp
data_->Insert(info);
```

`Insert()` 定义在 `src/server/DataManager.hpp:144-156`

```cpp
bool Insert(const StorageInfo &info)
{
    pthread_rwlock_wrlock(&rwlock_);
    table_[info.url_] = info;
    pthread_rwlock_unlock(&rwlock_);
    if (need_persist_ == true && Storage() == false)
    {
        return false;
    }
    return true;
}
```

### 这里发生了两件事

1. 先把 `StorageInfo` 放进内存表 `table_`
2. 再调用 `Storage()` 写回持久化文件

而 `Storage()` 最终会在 `src/server/DataManager.hpp:130-135` 中把 JSON 写到 `storage.data`。

## 11. 第七步：返回上传成功响应

对应代码：`src/server/Service.hpp:224-225`

```cpp
evhttp_send_reply(req, HTTP_OK, "Success", NULL);
mylog::GetLogger("asynclogger")->Info("upload finish:success");
```

也就是说，只要前面的：

- 请求体读取成功
- 文件名和存储类型解析成功
- 文件写入成功
- 元数据插入成功

整个上传请求就会返回 `HTTP 200`。

## 12. 用数据流再串一次

上传 workflow 最容易乱的地方，是“文件内容”和“元数据”混在一起。  
你可以强行把它拆成两条线。

### 12.1 文件内容流

```text
HTTP Body
-> content
-> FileUtil::SetContent
或
-> FileUtil::Compress
-> 磁盘文件
```

### 12.2 元数据流

```text
真实文件路径 storage_path
-> StorageInfo::NewStorageInfo
-> DataManager::Insert
-> DataManager::table_
-> DataManager::Storage
-> storage.data
```

## 13. 用“代码跳转链”再压缩一遍

```text
src/server/Service.hpp:103-106
GenHandler()
-> src/server/Service.hpp:119
Upload()
-> src/server/Service.hpp:125-148
读取请求体
-> src/server/Service.hpp:150-156
读取 FileName / StorageType
-> src/server/Service.hpp:161 或 165
从 Config 获取 low/deep 目录
-> src/server/Service.hpp:176-177
CreateDirectory()
-> src/server/Service.hpp:190
SetContent()
或
-> src/server/Service.hpp:206
Compress()
-> src/server/DataManager.hpp:18
NewStorageInfo()
-> src/server/DataManager.hpp:144
Insert()
-> src/server/DataManager.hpp:106
Storage()
-> src/server/Service.hpp:224
evhttp_send_reply(HTTP_OK)
```

## 14. 这条 workflow 里值得你注意的问题

- `NewStorageInfo()` 和 `Insert()` 的返回值没有被严格处理。
- low / deep 的判断依赖路径字符串，能跑通但不够稳。
- 如果站在工程角度，后续还可以继续补文件名校验、覆盖策略、大小限制和失败回滚。

## 15. 一句话总结

文件上传 workflow 的本质是：**先从 HTTP 请求中拿到文件内容和存储类型，再把文件按 low/deep 规则写入磁盘，最后生成 `StorageInfo` 交给 `DataManager` 管理并持久化。**
