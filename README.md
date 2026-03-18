# 异步日志云存储系统（含 AI 异常日志分析）

## 概述
![输入图片说明](docs/AI%E6%97%A5%E5%BF%97%E5%88%86%E6%9E%90%E4%BA%91%E5%AD%98%E5%82%A8.png)基于 libevent 的文件云存储服务，提供上传、下载与文件列表展示。支持两级存储（low/deep），deep 采用 bundle 压缩；内置异步日志系统与 JSON 元数据持久化。集成 SQLite 分析数据库，记录每次上传的请求级事件；配套独立 AI 日志异常分析工具，可按上传请求精确过滤日志、聚类异常并调用 LLM 生成结构化诊断摘要。

## 快速启动

### 1. 编译服务端

```bash
cd src/server
make
```

依赖：`g++`、`libjsoncpp-dev`、`libsqlite3-dev`、`libevent-dev`、`libcurl4-openssl-dev`。

bundle 库需提前编译并放到 `/home/chenyu/bundle/`。

### 2. 启动服务端

```bash
cd src/server
export LD_LIBRARY_PATH=/home/chenyu/bundle:$LD_LIBRARY_PATH
./test
```

服务默认监听 `8081` 端口，配置见 `src/server/Storage.conf`：

```json
{
    "server_port"      : 8081,
    "server_ip"        : "your.server.ip",
    "download_prefix"  : "/download/",
    "deep_storage_dir" : "./deep_storage/",
    "low_storage_dir"  : "./low_storage/",
    "bundle_format"    : 4,
    "storage_info"     : "./storage.data",
    "analysis_db"      : "./analysis.db"
}
```

启动后自动创建 `analysis.db`（SQLite），记录每次上传事件。

### 3. 编译 AI 分析工具

```bash
cd tools/ai_log_anomaly_summary
make ENABLE_STAGE4_LLM=1
```

### 4. 运行 AI 分析

编辑 `tools/ai_log_anomaly_summary/ai_summary.conf`，填入 API Key：

```json
{
    "api_key"        : "sk-xxxxxxxx",
    "base_url"       : "https://api.siliconflow.cn/v1",
    "model"          : "Qwen/Qwen2.5-7B-Instruct",
    "timeout_seconds": 30,
    "db_path"        : "../../src/server/analysis.db",
    "log_dir"        : "../../src/server/logfile",
    "output_path"    : "./logfile/anomaly_summary.json",
    "max_items"      : 10,
    "sample_count"   : 3
}
```

对某次上传的文件运行分析（`--url` 填该文件的下载地址）：

```bash
cd tools/ai_log_anomaly_summary

# 使用一键脚本（推荐）
./run_summary.sh --url /download/your_file.txt

# 或直接调用二进制
./ai_log_anomaly_summary --url /download/your_file.txt
```

查询可分析的文件列表：

```bash
sqlite3 ../../src/server/analysis.db \
  'SELECT file_name, download_url FROM upload_event ORDER BY upload_time DESC;'
```

查看分析结果：

```bash
sqlite3 ../../src/server/analysis.db \
  'SELECT request_id, result_kind, ai_title FROM anomaly_summary;'
```

结果同时写入 `./logfile/anomaly_summary.json`。

## HTTP 接口

- **上传**：`POST /upload`
  - 请求头：`FileName`（Base64 编码文件名）、`StorageType`（`low` | `deep`）
  - 请求体：文件二进制
  - 行为：`low` 直接落盘；`deep` 使用 bundle 压缩后落盘；写入元数据和 `upload_event`。
- **列表**：`GET /`
  - 返回内嵌静态页，动态渲染文件清单（名称/类型/大小/时间/下载链接）。
- **下载**：`GET /download/<filename>`
  - 自动解压深度存储文件后下发。
  - 支持断点续传：`If-Range` + `ETag`（`filename-fsize-mtime`）。
  - 响应：200 OK / 206 Partial Content。

## 存储与分析数据库

### 文件存储

| 路径 | 说明 |
|------|------|
| `low_storage/` | 原始文件 |
| `deep_storage/` | bundle 压缩包 |
| `storage.data` | 文件元数据 JSON 持久化 |

### SQLite（`analysis.db`）

| 表 | 写入方 | 说明 |
|----|--------|------|
| `upload_event` | 服务端 | 每次上传成功后写入，记录 `request_id`、文件名、下载地址、存储类型、时间戳 |
| `anomaly_summary` | AI 分析工具 | 每次分析后覆盖写入，记录异常聚类结果和 LLM 诊断摘要 |

`request_id` 是两张表的关联键，也是日志行过滤的依据。

## AI 日志异常分析工具

位于 `tools/ai_log_anomaly_summary/`，独立 C++ 工具，不影响主服务链路。

### 分析流程

```
--url /download/xxx
  └─ 查 upload_event → 拿到 request_id
       └─ 过滤 logfile/ 中带该 request_id 的日志行
            └─ ERROR/FATAL 聚类
                 ├─ 有异常 → 调 LLM → 写 anomaly_summary + JSON
                 └─ 无异常 → 写 no_anomaly + JSON
```

### 命令行参数

```
--url <download_url>    目标文件下载地址（必填）
--db <path>             SQLite db 路径（默认从 ai_summary.conf 读）
--log-dir <path>        日志目录（默认从 ai_summary.conf 读）
--output <path>         输出 JSON 路径
--max-items <n>         最多保留异常簇数量，默认 10
--sample-count <n>      每簇保留样本日志数，默认 3
--model <name>          LLM 模型名
--timeout <seconds>     LLM 请求超时，默认 30
-h, --help              帮助
```

配置优先级（低 → 高）：`ai_summary.conf` < 环境变量（`SILICONFLOW_API_KEY` 等）< 命令行参数。

### 输出格式

`logfile/anomaly_summary.json`：

```json
{
  "generated_at": "2026-03-19 01:01:44",
  "window_minutes": 0,
  "total_clusters": 1,
  "items": [
    {
      "summary_id": "err-1",
      "level": "ERROR",
      "signature": "ERROR|DataManager.hpp|setcontent for storageinfo error",
      "occurrences": 2,
      "top_source": "DataManager.hpp:125",
      "ai_title": "SetContent for StorageInfo 错误诊断",
      "ai_summary": "...",
      "likely_root_cause": "...",
      "impact": "...",
      "next_checks": ["检查初始化逻辑", "验证输入数据"]
    }
  ]
}
```

无异常时 `total_clusters` 为 0，`items[0].summary_id` 为 `no-anomaly`。

### 目录结构

| 文件 | 说明 |
|------|------|
| `main.cpp` | 主流程入口 |
| `Config.hpp` | 配置读取（三级优先级） |
| `LogReader.hpp` | 日志文件扫描与读取 |
| `Parser.hpp` | 日志行解析，提取 `request_id` |
| `Signature.hpp` | 异常签名生成 |
| `Detector.hpp` | 签名聚类 |
| `SiliconFlowClient.hpp` | LLM HTTP 调用（libcurl + jsoncpp） |
| `Store.hpp` | JSON 结果写盘 |
| `Makefile` | `ENABLE_STAGE4_LLM=1` 开启真实 LLM 后端 |
| `ai_summary.conf` | 本地配置文件（不提交 git） |
| `run_summary.sh` | 一键启动脚本 |

## 异步日志系统

- 入口：`mylog::GetLogger("asynclogger")` 与宏 `Debug/Info/Warn/Error/Fatal`
- 日志文件：`src/server/logfile/RollFile_log*.log`（滚动写入，单文件上限 1MB）
- 每条日志格式：`[时间][线程ID][LEVEL][logger][文件:行号]\t[req:request_id] 内容`
- `[req:request_id]` 由 `RequestTraceGuard` RAII 自动注入，仅在上传请求生命周期内存在

## 关键依赖

| 库 | 用途 |
|----|------|
| libevent | HTTP 服务/事件循环 |
| jsoncpp | 元数据 JSON 序列化 |
| libsqlite3 | 分析数据库 |
| bundle | 文件压缩/解压 |
| cpp-base64 | 请求头文件名编解码 |
| libcurl | AI 工具 LLM HTTP 调用 |

## 目录速览

```
asyn-log-system-cloud-storage/
├── src/
│   ├── server/
│   │   ├── Test.cpp          # 主入口
│   │   ├── Service.hpp       # HTTP 路由与处理
│   │   ├── DataManager.hpp   # 元数据管理与持久化
│   │   ├── RequestTrace.hpp  # request_id 生成与 RAII 绑定
│   │   ├── Config.hpp        # 服务端配置读取
│   │   ├── Util.hpp          # 文件/目录/压缩/URL 工具
│   │   ├── Storage.conf      # 服务端配置文件
│   │   └── index.html        # 列表页模板
│   └── common/
│       └── AnalysisDB.hpp    # SQLite 公共数据库层
├── tools/
│   └── ai_log_anomaly_summary/  # AI 日志异常分析工具
├── log_system/logs_code/        # 异步日志核心实现
└── docs/                        # 设计文档
```
