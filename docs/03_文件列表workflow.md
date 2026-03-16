# 文件列表 workflow

## 1. 这篇文档讲什么

这篇文档只讲首页文件列表这条链路：

**浏览器访问 `/` 之后，服务端为什么能把“已经上传过的文件列表”渲染成一个 HTML 页面返回出来。**

它看起来不像上传和下载那么复杂，但对理解整个项目非常重要，因为它把下面几件事串到了一起：

- `DataManager` 里的元数据到底有什么用。
- 后端为什么要读 `index.html` 模板。
- 服务端是怎么把数据渲染进页面的。

## 2. 列表页总流程图

先记住这条总流程：

```text
浏览器访问 GET /
-> Service::GenHandler
-> Service::ListShow
-> DataManager 获取全部文件元数据
-> 读取 index.html 模板
-> 调 generateModernFileList 把元数据转成 HTML 片段
-> 替换模板中的 {{FILE_LIST}} 和 {{BACKEND_URL}}
-> 写入 HTTP 输出缓冲区
-> 返回 text/html 页面
```

一句话概括：

**列表页不是前端自己去查数据，而是服务端把元数据取出来、拼成 HTML 后直接回给浏览器。**

## 3. 请求是怎么进入 `ListShow()` 的

统一入口依然是 `src/server/Service.hpp:89-117` 的 `GenHandler()`。

与列表相关的分支是：

```cpp
else if (path == "/")
{
    ListShow(req, arg);
}
```

也就是说：

```text
GET /
-> GenHandler()
-> ListShow()
```

## 4. `ListShow()` 主体代码在哪里

主函数在 `src/server/Service.hpp:354-383`。

核心代码如下：

```cpp
static void ListShow(struct evhttp_request *req, void *arg)
{
    std::vector<StorageInfo> arry;
    data_->GetAll(&arry);

    std::ifstream templateFile("index.html");
    std::string templateContent(
        (std::istreambuf_iterator<char>(templateFile)),
        std::istreambuf_iterator<char>());

    templateContent = std::regex_replace(templateContent,
                                         std::regex("\\{\\{FILE_LIST\\}\\}"),
                                         generateModernFileList(arry));
    templateContent = std::regex_replace(templateContent,
                                         std::regex("\\{\\{BACKEND_URL\\}\\}"),
                                         "http://"+storage::Config::GetInstance()->GetServerIp()+":"+std::to_string(storage::Config::GetInstance()->GetServerPort()));

    struct evbuffer *buf = evhttp_request_get_output_buffer(req);
    evbuffer_add(buf, (const void *)templateContent.c_str(), templateContent.size());
    evhttp_add_header(req->output_headers, "Content-Type", "text/html;charset=utf-8");
    evhttp_send_reply(req, HTTP_OK, NULL, NULL);
}
```

这个函数可以理解成 4 步：

1. 取数据
2. 读模板
3. 替换占位符
4. 返回页面

## 5. 第一步：先拿到全部文件元数据

对应代码：`src/server/Service.hpp:357-359`

```cpp
std::vector<StorageInfo> arry;
data_->GetAll(&arry);
```

### 这里在做什么

`ListShow()` 自己并不扫磁盘目录，它直接向 `DataManager` 要“所有文件的元数据”。

也就是说，列表页展示依赖的不是实时磁盘扫描，而是元数据中心。

### 这里有一个你要注意的点

从 `Service.hpp` 的调用关系看，`ListShow()` 明确依赖：

```cpp
data_->GetAll(&arry);
```

但你当前打开的 [DataManager.hpp](/f:/chenyu_project/asyn-log-system-cloud-storage/src/server/DataManager.hpp) 版本里，没有直接看到 `GetAll()` 的定义。  
从整个系统设计来看，这个接口的职责非常明确：

**把当前内存中的全部 `StorageInfo` 导出成一个 `vector`，供列表页使用。**

## 6. 第二步：读取 `index.html` 模板

对应代码：`src/server/Service.hpp:361-365`

```cpp
std::ifstream templateFile("index.html");
std::string templateContent(
    (std::istreambuf_iterator<char>(templateFile)),
    std::istreambuf_iterator<char>());
```

### 这一段在做什么

服务端会把 `index.html` 整个文件读进一个字符串 `templateContent`。

这说明列表页不是：

- 后端返回 JSON
- 前端再异步请求数据自己渲染

而是：

- 后端直接读模板
- 后端把数据塞进模板
- 后端一次性返回最终 HTML

这是一种典型的“服务端模板渲染”思路。

## 7. 第三步：把文件元数据渲染成 HTML 片段

对应代码：`src/server/Service.hpp:369-371`

```cpp
templateContent = std::regex_replace(templateContent,
                                     std::regex("\\{\\{FILE_LIST\\}\\}"),
                                     generateModernFileList(arry));
```

也就是说，真正把 `arry` 变成 HTML 字符串的，不是 `ListShow()` 本身，而是：

```cpp
generateModernFileList(arry)
```

这个函数定义在 `src/server/Service.hpp:235-334`。

## 8. `generateModernFileList()` 到底做了什么

### 8.1 空列表分支

对应代码：`src/server/Service.hpp:250-257`

```cpp
if (files.empty()) {
  ...
  return ss.str();
}
```

如果没有任何文件，就返回一个空状态页面。

### 8.2 有文件时逐个渲染

对应代码：`src/server/Service.hpp:269-330`

```cpp
for (const auto &file : files)
{
    std::string filename = FileUtil(file.storage_path_).FileName();
    ...
    if (file.storage_path_.find("deep") != std::string::npos)
    {
        storage_type = "deep";
    }
    ...
    ss << "<div class='file-row' onclick=\"window.location='"
       << file.url_ << "'\">"
       ...
}
```

这段代码主要做了这些事：

- 通过 `storage_path_` 提取文件名。
- 根据路径里有没有 `deep` 推断存储类型。
- 根据扩展名决定图标颜色和图标文案。
- 把文件大小、时间、下载 URL 一起渲染进 HTML。

### 8.3 文件大小和时间是怎么格式化的

辅助函数在同一个文件里：

- `TimetoStr()`：`src/server/Service.hpp:228-232`
- `formatSize()`：`src/server/Service.hpp:338-352`

也就是说，页面里显示的“大小”和“时间”都是服务端渲染阶段准备好的。

## 9. 第四步：替换 `BACKEND_URL`

对应代码：`src/server/Service.hpp:373-375`

```cpp
templateContent = std::regex_replace(templateContent,
                                     std::regex("\\{\\{BACKEND_URL\\}\\}"),
                                     "http://"+storage::Config::GetInstance()->GetServerIp()+":"+std::to_string(storage::Config::GetInstance()->GetServerPort()));
```

这一段的意义是把模板中的后端地址占位符替换成实际运行地址：

```text
http://服务器IP:端口
```

## 10. 第五步：把最终 HTML 写入响应并返回

对应代码：`src/server/Service.hpp:376-382`

```cpp
struct evbuffer *buf = evhttp_request_get_output_buffer(req);
evbuffer_add(buf, (const void *)templateContent.c_str(), templateContent.size());
evhttp_add_header(req->output_headers, "Content-Type", "text/html;charset=utf-8");
evhttp_send_reply(req, HTTP_OK, NULL, NULL);
```

这说明浏览器拿到的是一整页已经渲染完成的 HTML。

## 11. 列表 workflow 的数据流

### 11.1 元数据流

```text
DataManager::table_
-> GetAll(&arry)
-> vector<StorageInfo>
-> generateModernFileList()
```

### 11.2 页面渲染流

```text
index.html
-> templateContent
-> regex_replace({{FILE_LIST}})
-> regex_replace({{BACKEND_URL}})
-> 最终 HTML
-> evbuffer
-> HTTP 响应
```

## 12. 用“代码跳转链”再压缩一遍

```text
src/server/Service.hpp:109-111
GenHandler()
-> src/server/Service.hpp:354
ListShow()
-> src/server/Service.hpp:359
data_->GetAll(&arry)
-> src/server/Service.hpp:362-365
读取 index.html
-> src/server/Service.hpp:369
generateModernFileList(arry)
-> src/server/Service.hpp:271
FileUtil(file.storage_path_).FileName()
-> src/server/Service.hpp:321
formatSize(file.fsize_)
-> src/server/Service.hpp:323
TimetoStr(file.mtime_)
-> src/server/Service.hpp:373-375
替换 BACKEND_URL
-> src/server/Service.hpp:376-382
写入响应并返回
```

## 13. 这条 workflow 里值得你特别注意的点

- 它返回的是 HTML，不是 JSON。
- 文件列表来自元数据，不是实时扫磁盘。
- 列表页中的下载按钮最终会继续导向下载 workflow。

## 14. 当前实现里适合你带着问题意识去看的点

- `GetAll()` 在当前 `DataManager.hpp` 版本里没有直接看到定义。
- `generateModernFileList()` 里字符串拼接很多，可读性一般。
- 模板文件路径是相对路径，工作目录不对时可能读不到 `index.html`。

## 15. 一句话总结

文件列表 workflow 的本质是：**从 `DataManager` 取出全部文件元数据，把它们渲染进 `index.html` 模板，再作为完整 HTML 页面返回给浏览器。**
