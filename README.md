# Asynchronous Log System Cloud Storage

## 概述
基于 libevent 的文件服务，提供上传、下载与文件列表展示。支持两级存储（low/deep），deep 采用 bundle 压缩；内置异步日志系统与数据持久化。

## HTTP 接口
- 上传：POST `/upload`
  - 请求头：
    - `FileName`: Base64 编码的文件名
    - `StorageType`: `low` | `deep`
  - 请求体：文件二进制
  - 行为：`low` 直接落盘；`deep` 使用 bundle 压缩后落盘；记录元数据。
- 列表：GET `/`
  - 返回内嵌静态页，动态渲染文件清单（名称/类型/大小/时间/下载链接）。
- 下载：GET `/download/<filename>`
  - 自动解压深度存储文件到临时路径再下发。
  - 支持断点续传：使用 `If-Range` 与响应头 `ETag`。
  - 响应：
    - 200 OK（完整）
    - 206 Partial Content（断点续传）
    - `Accept-Ranges: bytes`
    - `ETag: <filename-fsize-mtime>`

## 存储模型
- 路径：
  - `low_storage/`：原始文件
  - `deep_storage/`：压缩包（bundle）
- 压缩/解压：`Util::Compress/UnCompress`（bundle：`pack/unpack`）
- 文件工具：`FileUtil`
  - `SetContent/GetContent/FileSize/LastModifyTime`
  - 目录：`CreateDirectory/ScanDirectory`
  - URL 编解码：`UrlDecode`

## 元数据与持久化
- 结构：`StorageInfo`
  - `mtime_ / atime_ / fsize_ / storage_path_ / url_`
- 管理：`DataManager`
  - 并发控制：`pthread_rwlock_t`（读写锁）
  - 操作：`Insert/Update/GetOneByURL/GetAll`
  - 持久化：JSON 文件读写（`Storage()`），进程启动时 `InitLoad()` 反序列化载入
  - `url_ = download_prefix + filename`

## 服务组件
- `Service`
  - 事件循环：`event_base_dispatch`
  - 分发：`GenHandler` 路由 `upload`/`download`/`list`
  - 上传：解析头部/落盘或压缩/添加 `StorageInfo`
  - 列表：读取模板 `index.html`，替换 `{{FILE_LIST}}`、`{{BACKEND_URL}}`
  - 下载：按存储类型选择直读或解压后读，设置断点续传头，必要时清理中转文件

## 断点续传核心
- 生成 ETag：`filename-fsize-mtime`
- 客户端带 `If-Range: <etag>` 且匹配时，返回 206；否则返回 200
- 使用 `evbuffer_add_file` 发送文件，性能优先

## 异步日志系统
- 入口：`mylog::GetLogger("asynclogger")` 与宏 `Debug/Info/Warn/Error/Fatal`
- 组件：
  - `AsyncLogger`：格式化、入队、异步刷盘（`AsyncWorker`）
  - `AsyncBuffer`：缓冲
  - `LogFlush`：标准输出/文件等多路刷盘
  - `LoggerManager`：单例管理日志器
  - `ThreadPool`：错误/致命日志异步备份（`backlog`）
- 关键行为：
  - Error/Fatal 触发备份（线程池异步）
  - 采用安全/性能可选的异步模式（`AsyncType`）

## 关键依赖
- libevent（HTTP/事件）
- jsoncpp（元数据序列化）
- bundle（压缩/解压）
- cpp-base64（请求头文件名编码）

## 目录速览
- `src/server/Service.hpp`：HTTP 路由与处理
- `src/server/DataManager.hpp`：元数据与持久化
- `src/server/Util.hpp`：文件/目录/压缩/URL 工具
- `log_system/logs_code/*`：异步日志核心
- `src/server/index.html`：列表页模板
