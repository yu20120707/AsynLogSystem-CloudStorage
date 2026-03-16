# Service.hpp 讲解文档

## 1. 文件作用

`src/server/Service.hpp` 是整个存储服务端的 HTTP 入口。

它主要负责 5 件事：

1. 启动基于 libevent 的 HTTP 服务
2. 根据请求路径做路由分发
3. 处理文件上传
4. 渲染文件列表页面
5. 处理文件下载

如果把这个项目看成一个后端服务，那么 `Service.hpp` 就可以理解为控制层。

## 2. 依赖模块

`Service.hpp` 不是单独工作的，它依赖下面几个模块：

1. `Config.hpp`
   负责读取配置，比如服务端口、服务器地址、下载前缀、存储目录等。
2. `DataManager.hpp`
   负责管理文件元数据，比如存储路径、文件大小、时间、下载 URL。
3. `Util.hpp`
   提供文件读写、压缩解压、URL 解码等工具能力。
4. `base64.h`
   用来解码上传请求头里的文件名。
5. `libevent`
   提供事件循环、HTTP 服务、请求对象和响应缓冲区。

## 3. 整体请求流转

```text
客户端请求
    |
    v
RunModule() 启动 HTTP 服务
    |
    v
GenHandler() 按路径分发请求
    |
    +--> /upload      -> Upload()
    +--> /            -> ListShow()
    +--> /download/*  -> Download()
```

阅读这个文件时，最好的方式不是从上到下逐行看，而是沿着这个请求流去读。

## 4. 类成员

`Service` 类里保存了 3 个核心配置项：

1. `server_port_`
   当前服务监听的端口。
2. `server_ip_`
   当前服务的 IP，主要用于页面渲染时拼接后端地址。
3. `download_prefix_`
   下载路径前缀，例如 `/download/`。

这些值都在构造函数里从 `Config` 中读取。

## 5. RunModule

`RunModule()` 是 HTTP 服务的启动入口。

它主要做了以下几步：

1. 创建 `event_base`
2. 创建 `evhttp` 实例
3. 将服务绑定到 `0.0.0.0:<port>`
4. 注册统一回调函数 `GenHandler`
5. 进入 `event_base_dispatch()` 启动事件循环
6. 事件循环结束后释放资源

如果你只想先知道“这个服务是怎么启动起来的”，那就先看这个函数。

## 6. GenHandler

`GenHandler()` 是总路由函数。

它做了 3 件事：

1. 从请求中取出 URL 路径
2. 对路径做 `UrlDecode`
3. 根据路径转发到不同处理函数

路径分发规则如下：

1. 路径中包含 `/download/`：进入 `Download()`
2. 路径等于 `/upload`：进入 `Upload()`
3. 路径等于 `/`：进入 `ListShow()`
4. 其他路径：返回 `404 Not Found`

这个函数最适合用来建立对 `Service.hpp` 的整体认识。

## 7. Upload

`Upload()` 负责处理上传请求。

### 7.1 输入内容

它主要读取三类输入：

1. 请求体
   文件的二进制内容。
2. `FileName` 请求头
   经过 Base64 编码的文件名。
3. `StorageType` 请求头
   指定文件保存到 `low` 还是 `deep` 存储。

### 7.2 主要流程

1. 获取请求输入缓冲区
2. 将请求体内容拷贝到字符串中
3. 对文件名做 Base64 解码
4. 根据 `StorageType` 决定目标目录
5. 如果目录不存在则创建目录
6. 拼接出最终存储路径
7. 执行文件写入
   - `low_storage`：直接写原始内容
   - `deep_storage`：先压缩再写入
8. 构造 `StorageInfo`
9. 将元数据插入 `DataManager`
10. 返回 `HTTP 200`

### 7.3 这个函数体现了什么

它完整体现了文件进入系统的主链路：

请求到达 -> 解析参数 -> 选择存储策略 -> 写文件 -> 记录元数据 -> 返回结果

## 8. ListShow

`ListShow()` 负责生成首页文件列表页面，并将 HTML 直接返回给浏览器。

### 8.1 主要流程

1. 从 `DataManager` 中取出所有 `StorageInfo`
2. 读取 `index.html` 模板文件
3. 将 `{{FILE_LIST}}` 替换为实际生成的文件列表 HTML
4. 将 `{{BACKEND_URL}}` 替换为 `http://<ip>:<port>`
5. 把最终 HTML 写入响应缓冲区
6. 设置 `Content-Type` 为 `text/html;charset=utf-8`
7. 返回 `HTTP 200`

### 8.2 依赖的辅助函数

`ListShow()` 依赖以下几个辅助函数：

1. `generateModernFileList()`
   把元数据转换成文件列表的 HTML 字符串。
2. `formatSize()`
   把字节数格式化成 `B / KB / MB / GB`。
3. `TimetoStr()`
   把时间戳转成可读字符串。

所以 `ListShow()` 本质上不是一个 JSON 接口，而是一个服务端模板渲染函数。

## 9. Download

`Download()` 负责处理文件下载，以及深度存储文件的临时恢复。

### 9.1 主要流程

1. 获取请求路径
2. 对路径做解码
3. 通过 URL 去 `DataManager` 中查找 `StorageInfo`
4. 用 `info.storage_path_` 初始化 `download_path`
5. 如果文件属于深度存储
   先解压到 `low_storage` 下的临时文件
6. 检查文件是否存在
7. 读取 `If-Range` 并与当前 `ETag` 比较
8. 使用 `evbuffer_add_file` 将文件挂到响应缓冲区
9. 设置 `Accept-Ranges`、`ETag`、`Content-Type` 等响应头
10. 返回 `200` 或 `206`
11. 如果产生了临时文件，则在发送后删除

### 9.2 为什么深度存储需要额外处理

深度存储目录里保存的是压缩包，不是用户原始文件。

因此下载深度存储文件时，服务端需要：

1. 找到压缩后的存储文件
2. 解压成临时文件
3. 将临时文件发送给用户
4. 发送结束后删除临时文件

### 9.3 ETag 逻辑

`GetETag()` 生成 ETag 的方式是：

```text
文件名-文件大小-修改时间
```

它的目的，是让客户端和服务端确认当前请求的是不是同一个版本的文件。

## 10. 辅助函数

`Service.hpp` 里还有几个支撑函数：

1. `TimetoStr(time_t t)`
   将时间戳转成字符串。
2. `generateModernFileList(const std::vector<StorageInfo>& files)`
   负责生成文件列表的 HTML 片段。
3. `formatSize(uint64_t bytes)`
   将文件大小转换为更友好的显示形式。
4. `GetETag(const StorageInfo& info)`
   为下载逻辑生成文件标识。

这些函数不是请求入口，但对页面展示和下载逻辑很重要。

## 11. 推荐阅读顺序

如果你想高效读懂这个文件，建议按下面顺序看：

1. `RunModule()`
   先理解服务怎么启动。
2. `GenHandler()`
   再理解请求如何分发。
3. `Upload()`
   理解文件怎么进入系统。
4. `ListShow()`
   理解元数据怎么变成页面。
5. `Download()`
   理解文件怎么从系统中取出。
6. `GetETag()` 和其他辅助函数
   补齐细节。
7. `DataManager.hpp`
   理解元数据如何管理和持久化。
8. `Util.hpp`
   理解文件操作、压缩解压、URL 解码等基础能力。

这个顺序会比直接从头看到尾高效很多。

## 12. 学习时重点关注的问题

在阅读 `Service.hpp` 时，建议带着下面几个问题去看：

1. 服务端是如何从 URL 找到真实文件路径的？
2. 为什么上传接口既需要 `FileName`，又需要 `StorageType`？
3. `low_storage` 和 `deep_storage` 的区别是什么？
4. 为什么文件内容和元数据要分开管理？
5. 首页文件列表的数据是从哪里来的？
6. 下载时为什么有时需要先解压？
7. 当前 `ETag` 的实现到底保证了什么？

如果这些问题你都能讲清楚，说明你对这个文件已经掌握得比较扎实了。

## 13. 当前实现里值得注意的问题

阅读时你还可以顺手留意下面这些实现细节：

1. 有些错误分支在 `evhttp_send_reply(...)` 之后没有立刻 `return`
2. `Download()` 虽然判断了 `If-Range`，但没有完整处理 `Range` 头
3. 有些路径判断和注释不够严谨，容易混淆
4. 页面渲染主要靠字符串拼接，简单直接，但后期维护成本会更高

这些点以后既可以作为你做代码优化的切入点，也可以作为面试时的代码审视能力体现。

## 14. 一句话总结

`Service.hpp` 是整个存储系统的 HTTP 入口，负责启动服务、路由请求、处理上传、渲染文件列表页面，以及基于元数据完成文件下载。
