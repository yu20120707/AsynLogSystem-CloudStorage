# Asynchronous Log System Cloud Storage

## 概述
基于 libevent 的文件服务，提供上传、下载与文件列表展示。支持两级存储（low/deep），deep 采用 bundle 压缩；内置异步日志系统与数据持久化。集成独立 AI 日志异常分析工具，可对服务运行日志进行聚类并调用 LLM 生成结构化诊断摘要。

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

## AI 日志异常分析工具

位于 `tools/ai_log_anomaly_summary/`，是一个独立的 C++ 离线工具，读取服务日志、聚类异常、调用 LLM 生成结构化诊断摘要并写入 JSON 文件，不影响主服务链路。

### 功能概述
- 扫描指定目录下的 `.log` 文件，提取 `ERROR` / `FATAL` 级别日志
- 对相同错误模式的日志进行签名聚类，合并重复告警
- 调用 SiliconFlow（兼容 OpenAI chat/completions 协议）生成诊断摘要
- 输出字段：`ai_title`、`ai_summary`、`likely_root_cause`、`impact`、`next_checks`
- 无异常日志时 `items` 为空数组，不发起 LLM 调用，正常退出

### 编译

```bash
cd tools/ai_log_anomaly_summary
make ENABLE_STAGE4_LLM=1
```

依赖：`g++ 11+`、`libjsoncpp-dev`、`libcurl4-openssl-dev`（Ubuntu 22.04 均已预装）。

### 配置

编辑同目录下的 `ai_summary.conf`（已加入 `.gitignore`，不会提交）：

```json
{
    "api_key"        : "sk-xxxxxxxx",
    "base_url"       : "https://api.siliconflow.cn/v1",
    "model"          : "Qwen/Qwen2.5-7B-Instruct",
    "timeout_seconds": 30,
    "log_dir"        : "./src/server/logfile",
    "output_path"    : "./logfile/anomaly_summary.json",
    "max_items"      : 10,
    "sample_count"   : 3,
    "window_minutes" : 60
}
```

配置优先级（低 → 高）：`ai_summary.conf` < 环境变量（`SILICONFLOW_API_KEY` 等）< 命令行参数。

### 使用

```bash
cd tools/ai_log_anomaly_summary

# 使用默认配置（读取 ../../src/server/logfile）
./run_summary.sh

# 临时覆盖日志目录
./run_summary.sh --log-dir /path/to/logs

# 完整参数说明
./ai_log_anomaly_summary --help
```

### 输出格式

`logfile/anomaly_summary.json` 顶层结构：

```json
{
  "generated_at": "2026-03-17 21:00:00",
  "window_minutes": 60,
  "total_clusters": 4,
  "items": [
    {
      "summary_id": "err-1",
      "level": "ERROR",
      "signature": "ERROR|Storage.cpp|...",
      "occurrences": 3,
      "top_source": "Storage.cpp:142",
      "ai_title": "磁盘配额超出导致写入失败",
      "ai_summary": "...",
      "likely_root_cause": "...",
      "impact": "...",
      "next_checks": ["检查磁盘使用情况", "..."]
    }
  ]
}
```

### 目录结构

| 文件 | 说明 |
|---|---|
| `main.cpp` | 主流程入口 |
| `Config.hpp` | 配置读取（配置文件/环境变量/命令行三级优先级） |
| `LogReader.hpp` | 日志文件扫描与读取 |
| `Parser.hpp` | 日志行解析 |
| `Signature.hpp` | 异常签名生成（数字/IP 模式替换） |
| `Detector.hpp` | 签名聚类 |
| `SiliconFlowClient.hpp` | LLM HTTP 调用（libcurl + jsoncpp） |
| `Store.hpp` | JSON 结果写盘 |
| `Makefile` | `ENABLE_STAGE4_LLM=1` 开启真实 LLM 后端 |
| `ai_summary.conf` | 本地配置文件（不提交 git） |
| `run_summary.sh` | 一键启动脚本 |

## 关键依赖
- libevent（HTTP/事件）
- jsoncpp（元数据序列化）
- bundle（压缩/解压）
- cpp-base64（请求头文件名编码）
- libcurl（AI 工具 LLM HTTP 调用）

## 目录速览
- `src/server/Service.hpp`：HTTP 路由与处理
- `src/server/DataManager.hpp`：元数据与持久化
- `src/server/Util.hpp`：文件/目录/压缩/URL 工具
- `log_system/logs_code/*`：异步日志核心
- `src/server/index.html`：列表页模板
- `tools/ai_log_anomaly_summary/`：AI 日志异常分析工具
