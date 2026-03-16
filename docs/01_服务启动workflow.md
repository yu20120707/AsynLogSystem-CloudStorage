# 服务启动 workflow

## 1. 这篇文档要解决什么问题

很多人第一次看这个项目时，容易只记住“`main` 里启动了服务”，但并不清楚启动之前到底做了哪些准备工作。

这篇文档只讲一件事：

**程序从进入 `main` 开始，到 HTTP 服务真正开始监听端口为止，中间到底发生了什么。**

如果你把这条启动链路吃透，后面再去看上传、下载、列表展示，就不会再觉得所有模块都是突然冒出来的。

## 2. 先看启动涉及哪些文件

服务启动 workflow 主要涉及下面这些文件：

- `src/server/Test.cpp`：程序入口，决定启动顺序。
- `src/server/Config.hpp`：读取服务端配置。
- `src/server/DataManager.hpp`：加载历史元数据。
- `src/server/Service.hpp`：启动 libevent HTTP 服务。
- `log_system/logs_code/Util.hpp`：读取日志系统配置。
- `log_system/logs_code/ThreadPoll.hpp`：初始化线程池。
- `log_system/logs_code/AsyncLogger.hpp`：构造日志器。
- `log_system/logs_code/Manager.hpp`：把日志器注册到全局管理中心。
- `log_system/logs_code/MyLog.hpp`：后续业务代码通过它获取 logger。

## 3. 启动总流程图

先不要急着看代码，先记住整体流程：

```text
程序进入 main
-> 初始化日志系统
   -> 读取日志配置
   -> 创建线程池
   -> 构造 asynclogger
   -> 注册到 LoggerManager
-> 创建 DataManager
   -> 触发 Config 单例初始化
   -> 读取 Storage.conf
   -> 读取 storage.data
   -> 恢复历史元数据到内存表
-> 启动服务线程
   -> 创建 Service
   -> 从 Config 中取端口/IP/下载前缀
   -> 初始化 libevent
   -> 绑定监听端口
   -> 注册通用回调 GenHandler
   -> 进入事件循环
```

你现在只需要先记住一句话：

**这个项目启动时，先准备“日志能力”，再准备“元数据状态”，最后才真正启动 HTTP 服务。**

## 4. 启动入口在哪里

程序入口在 `src/server/Test.cpp`。

### 关键代码

`src/server/Test.cpp` 第 29 到 37 行：

```cpp
int main()
{
    log_system_module_init();
    data_ = new storage::DataManager();

    thread t1(service_module);

    t1.join();
    delete(tp);
    return 0;
}
```

### 这段代码的含义

`main` 并没有直接把所有逻辑都写在一起，而是按顺序做了三件事：

1. 先调用 `log_system_module_init()` 初始化日志系统。
2. 再创建 `DataManager`，恢复元数据。
3. 最后开一个线程执行 `service_module()`，由它启动 HTTP 服务。

这也是整个启动 workflow 的总顺序。

## 5. 第一步：初始化日志系统

### 5.1 日志初始化入口

入口在 `src/server/Test.cpp` 第 17 到 28 行。

```cpp
void log_system_module_init()
{
    g_conf_data = mylog::Util::JsonData::GetJsonData();
    tp = new ThreadPool(g_conf_data->thread_count);
    std::shared_ptr<mylog::LoggerBuilder> Glb(new mylog::LoggerBuilder());
    Glb->BuildLoggerName("asynclogger");
    Glb->BuildLoggerFlush<mylog::RollFileFlush>("./logfile/RollFile_log",
                                              1024 * 1024);
    mylog::LoggerManager::GetInstance().AddLogger(Glb->Build());
}
```

### 5.2 这一小段代码实际上完成了什么

它不是简单“开个 logger”，而是一次性把日志系统启动所需的核心对象都准备好了：

- `g_conf_data`：保存日志系统运行参数。
- `tp`：线程池，主要给严重日志备份链路使用。
- `LoggerBuilder`：用于组装一个名为 `asynclogger` 的日志器。
- `RollFileFlush`：指定日志输出到滚动文件。
- `LoggerManager`：把 logger 注册进全局管理器，后续整个项目都能通过名字取到它。

### 5.3 日志配置是从哪里来的

日志配置读取逻辑在 `log_system/logs_code/Util.hpp` 第 147 到 178 行。

最关键的是：

```cpp
static JsonData* GetJsonData(){
   static JsonData* json_data = new JsonData;
   return json_data;
}
```

和构造函数里的：

```cpp
if (file.GetContent(&content, "../../log_system/logs_code/config.conf") == false){
    ...
}
```

这说明日志系统启动时会做下面这条数据流：

```text
config.conf
-> JsonData::GetJsonData()
-> JsonData 构造函数
-> 读取 buffer_size / threshold / flush_log / thread_count 等参数
-> 写入全局配置对象 g_conf_data
```

### 5.4 线程池是怎么启动的

线程池定义在 `log_system/logs_code/ThreadPoll.hpp` 第 12 到 102 行。

真正启动工作线程的是第 23 到 51 行的构造函数：

```cpp
ThreadPool(size_t threads)
    : stop(false)
{
    for (size_t i = 0; i < threads; ++i)
    {
        workers.emplace_back([this] { ... });
    }
}
```

也就是说，在 `Test.cpp` 第 20 行执行：

```cpp
tp = new ThreadPool(g_conf_data->thread_count);
```

时，线程池里的工作线程就已经真正创建出来了。

### 5.5 logger 是怎么被构造并注册的

`LoggerBuilder` 定义在 `log_system/logs_code/AsyncLogger.hpp` 第 172 到 199 行。

这里最关键的几个接口是：

- 第 176 行：`BuildLoggerName`
- 第 179 到 183 行：`BuildLoggerFlush`
- 第 184 到 192 行：`Build`

在 `Test.cpp` 中的调用顺序是：

```text
BuildLoggerName("asynclogger")
-> BuildLoggerFlush<RollFileFlush>("./logfile/RollFile_log", 1024 * 1024)
-> Build()
```

这意味着最终得到的是一个：

- 名字叫 `asynclogger`
- 异步模式默认是 `ASYNC_SAFE`
- 输出方式是滚动文件

的日志器对象。

随后在 `log_system/logs_code/Manager.hpp` 第 24 到 29 行：

```cpp
void AddLogger(const AsyncLogger::ptr &&AsyncLogger)
{
    if (LoggerExist(AsyncLogger->Name()))
        return;
    std::unique_lock<std::mutex> lock(mtx_);
    loggers_.insert(std::make_pair(AsyncLogger->Name(), AsyncLogger));
}
```

该 logger 被注册进 `LoggerManager`。

### 5.6 为什么后面到处都能写 `GetLogger("asynclogger")`

答案在 `log_system/logs_code/MyLog.hpp` 第 5 到 6 行：

```cpp
AsyncLogger::ptr GetLogger(const std::string &name) {
    return LoggerManager::GetInstance().GetLogger(name);
}
```

也就是说，后续业务代码其实不是自己保存 logger，而是随用随取：

```text
mylog::GetLogger("asynclogger")
-> LoggerManager::GetInstance()
-> GetLogger("asynclogger")
-> 返回之前注册好的日志器对象
```

## 6. 第二步：创建 DataManager，恢复历史元数据

当 `main` 执行到 `Test.cpp` 第 32 行时：

```cpp
data_ = new storage::DataManager();
```

会进入 `src/server/DataManager.hpp` 第 54 到 62 行的构造函数：

```cpp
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
```

### 6.1 这里最重要的一点

`DataManager` 构造函数里第一件实质性的事情不是恢复数据，而是：

```cpp
storage::Config::GetInstance()->GetStorageInfoFile();
```

这意味着：

**只要你一创建 `DataManager`，就一定会先触发 `Config` 单例初始化。**

## 7. 第三步：Config 单例初始化并读取 `Storage.conf`

### 7.1 入口在哪里

入口在 `src/server/Config.hpp` 第 93 到 104 行：

```cpp
static Config *GetInstance()
{
    if (_instance == nullptr)
    {
        _mutex.lock();
        if (_instance == nullptr)
        {
            _instance = new Config();
        }
        _mutex.unlock();
    }
    return _instance;
}
```

第一次调用 `GetInstance()` 时，会进入 `Config` 构造函数，也就是第 23 到 31 行：

```cpp
Config()
{
    if (ReadConfig() == false)
    {
        mylog::GetLogger("asynclogger")->Fatal("ReadConfig failed");
        return;
    }
    mylog::GetLogger("asynclogger")->Info("ReadConfig complicate");
}
```

### 7.2 真正读取配置的代码

在 `src/server/Config.hpp` 第 35 到 58 行：

```cpp
bool ReadConfig()
{
    storage::FileUtil fu(Config_File);
    std::string content;
    if (!fu.GetContent(&content))
    {
        return false;
    }

    Json::Value root;
    storage::JsonUtil::UnSerialize(content, &root);

    server_port_ = root["server_port"].asInt();
    server_ip = root["server_ip"].asString();
    download_prefix_ = root["download_prefix"].asString();
    storage_info_ = root["storage_info"].asString();
    deep_storage_dir_ = root["deep_storage_dir"].asString();
    low_storage_dir_ = root["low_storage_dir"].asString();
    bundle_format_ = root["bundle_format"].asInt();
    return true;
}
```

### 7.3 这一段的配置流

```text
Storage.conf
-> FileUtil::GetContent
-> JsonUtil::UnSerialize
-> Config 成员变量
   -> server_port_
   -> server_ip
   -> download_prefix_
   -> storage_info_
   -> deep_storage_dir_
   -> low_storage_dir_
   -> bundle_format_
```

从这一刻开始，服务端后面所有模块都可以通过 `Config::GetInstance()` 取配置。

## 8. 第四步：`InitLoad()` 恢复 `storage.data`

在 `DataManager` 构造函数里，配置拿到之后，会继续调用 `InitLoad()`，对应 `src/server/DataManager.hpp` 第 73 到 101 行。

```cpp
bool InitLoad()
{
    storage::FileUtil f(storage_file_);
    if (!f.Exists())
    {
        return true;
    }

    std::string body;
    if (!f.GetContent(&body))
        return false;

    Json::Value root;
    storage::JsonUtil::UnSerialize(body, &root);
    for (int i = 0; i < root.size(); i++)
    {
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
```

### 8.1 这一步在做什么

它会检查 `storage.data` 是否存在：

- 如果不存在，说明当前是首次启动或还没有历史文件，直接返回。
- 如果存在，就读取其中的 JSON 内容，并逐条还原成 `StorageInfo`。

### 8.2 为什么这里要先 `need_persist_ = false`

这是一个很容易被忽略的细节。

在 `DataManager` 构造函数中：

```cpp
need_persist_ = false;
InitLoad();
need_persist_ = true;
```

其意义是：

- 启动恢复阶段允许调用 `Insert(info)` 往内存表中灌数据。
- 但这时候不应该每插一条就重新写回 `storage.data`。

否则会出现“边加载旧数据，边又把旧数据重新持久化一遍”的低效行为。

### 8.3 这一段的数据流

```text
storage.data
-> FileUtil::GetContent
-> JsonUtil::UnSerialize
-> for 循环逐条构造 StorageInfo
-> DataManager::Insert
-> table_ 内存哈希表
```

这一步完成后，服务端就具备了“记得住历史文件”的能力。

## 9. 第五步：启动服务线程

当 `main` 执行到 `src/server/Test.cpp` 第 34 行时：

```cpp
thread t1(service_module);
```

说明服务不是在主线程里直接跑，而是单独起了一个线程。

这个线程的入口是 `src/server/Test.cpp` 第 10 到 15 行：

```cpp
void service_module()
{
    storage::Service s;
    mylog::GetLogger("asynclogger")->Info("service step in RunModule");
    s.RunModule();
}
```

这里有两个动作：

1. 先构造 `Service` 对象。
2. 再调用 `RunModule()` 启动 HTTP 服务。

## 10. 第六步：构造 `Service` 对象

`Service` 构造函数在 `src/server/Service.hpp` 第 25 到 35 行：

```cpp
Service()
{
    server_port_ = Config::GetInstance()->GetServerPort();
    server_ip_ = Config::GetInstance()->GetServerIp();
    download_prefix_ = Config::GetInstance()->GetDownloadPrefix();
}
```

### 10.1 这一段的含义

这里并没有真正启动网络服务，而是先把后续服务运行所需的三个关键参数取出来：

- 监听端口 `server_port_`
- 服务 IP `server_ip_`
- 下载前缀 `download_prefix_`

从设计上看，`Service` 本身不关心配置文件怎么读，它只关心“我需要的参数能不能从 `Config` 拿到”。

## 11. 第七步：`RunModule()` 启动 libevent HTTP 服务

核心逻辑在 `src/server/Service.hpp` 第 37 到 80 行。

### 11.1 初始化事件循环

```cpp
event_base *base = event_base_new();
```

对应第 40 行。  
这一步是在创建 libevent 的事件循环上下文。

### 11.2 创建 HTTP 上下文

```cpp
evhttp *httpd = evhttp_new(base);
```

对应第 52 行。  
这一步是在基于事件循环创建 HTTP 服务对象。

### 11.3 绑定监听端口

```cpp
if (evhttp_bind_socket(httpd, "0.0.0.0", server_port_) != 0)
```

对应第 54 行。  
这说明服务端最终监听的是：

```text
0.0.0.0:server_port_
```

也就是说会监听当前机器该端口上的所有网卡地址。

### 11.4 注册统一回调入口

```cpp
evhttp_set_gencb(httpd, GenHandler, NULL);
```

对应第 61 行。

这一步非常关键，因为它定义了：

**之后所有 HTTP 请求都会先进入 `GenHandler`。**

也正因如此，后面你在 `Service.hpp` 里看到的上传、列表和下载逻辑，都是从这个统一入口再分发出去的。

### 11.5 进入事件循环

```cpp
if (-1 == event_base_dispatch(base))
```

对应第 69 行。

一旦执行到这里，程序就进入“长期运行”状态，开始等待外部请求。

换句话说：

**服务启动 workflow 到这里就结束了，后面进入的是请求处理 workflow。**

## 12. 用“跳转视角”重新串一次

如果你更习惯按照“代码从哪里跳到哪里”来理解，可以直接记下面这条链：

```text
src/server/Test.cpp:29
main()
-> src/server/Test.cpp:31
log_system_module_init()
-> log_system/logs_code/Util.hpp:148
JsonData::GetJsonData()
-> log_system/logs_code/ThreadPoll.hpp:23
ThreadPool::ThreadPool(size_t)
-> log_system/logs_code/AsyncLogger.hpp:176
LoggerBuilder::BuildLoggerName()
-> log_system/logs_code/AsyncLogger.hpp:179
LoggerBuilder::BuildLoggerFlush()
-> log_system/logs_code/AsyncLogger.hpp:184
LoggerBuilder::Build()
-> log_system/logs_code/Manager.hpp:24
LoggerManager::AddLogger()
-> src/server/Test.cpp:32
new DataManager()
-> src/server/DataManager.hpp:57
Config::GetInstance()->GetStorageInfoFile()
-> src/server/Config.hpp:93
Config::GetInstance()
-> src/server/Config.hpp:35
ReadConfig()
-> src/server/DataManager.hpp:60
InitLoad()
-> src/server/Test.cpp:34
thread t1(service_module)
-> src/server/Test.cpp:12
Service s
-> src/server/Service.hpp:25
Service::Service()
-> src/server/Test.cpp:14
s.RunModule()
-> src/server/Service.hpp:37
Service::RunModule()
-> src/server/Service.hpp:61
evhttp_set_gencb(httpd, GenHandler, NULL)
-> src/server/Service.hpp:69
event_base_dispatch(base)
```

这条链建议你反复看几遍，直到脑子里真的有一条“程序是怎么活起来的”路线。

## 13. 启动完成后，系统处于什么状态

当启动流程跑完后，系统已经具备下面这些能力：

- 已经有一个可用的 `asynclogger`，业务代码可以随时写日志。
- 线程池已经启动，可以处理错误日志备份等异步任务。
- 服务端配置已经从 `Storage.conf` 加载到内存。
- 历史文件元数据已经从 `storage.data` 恢复到 `DataManager::table_`。
- HTTP 服务已经监听指定端口，并把所有请求统一交给 `GenHandler`。

也就是说，后续上传、列表和下载逻辑所依赖的基础设施，到这里都已经准备好了。

## 14. 这一条 workflow 里最值得初学者注意的点

### 先启动日志，再启动其他模块

这样后续 `Config`、`DataManager`、`Service` 在初始化过程中都能正常打印日志。

### `DataManager` 会间接触发 `Config` 初始化

这说明模块之间并不是平铺的，而是有依赖链的。

### `Service` 构造和 `RunModule` 是两件事

构造函数只是拿配置，真正启动网络循环的是 `RunModule()`。

### `event_base_dispatch()` 是启动链和请求链的分界点

到它之前是“启动准备”；从它开始是“等待并处理请求”。

## 15. 当前实现里有几个值得你带着问题意识去看的点

这部分不是为了否定代码，而是帮助你建立工程判断力。

### `main` 里只 `delete(tp)`，没有显式释放 `data_`

说明当前实现对资源释放还不算完整，适合作为后续重构点。

### `Config_File` 和日志配置路径都是相对路径

这意味着程序启动是否成功，会依赖当前工作目录，部署时容易踩坑。

### 日志配置反序列化函数实现有瑕疵

`log_system/logs_code/Util.hpp` 第 133 到 145 行里的 `JsonUtil::UnSerialize` 在成功分支最后仍然 `return false;`，当前因为调用方基本不检查返回值，所以暂时没暴露得很明显，但这是一个值得修的点。

### 服务线程是单独创建的

当前主线程只负责创建并等待服务线程，结构比较简单，但后续如果扩展更多后台模块，线程模型还需要进一步梳理。

## 16. 一句话总结

服务启动 workflow 的本质是：**先把日志系统和配置能力准备好，再恢复元数据状态，最后启动 libevent HTTP 服务进入事件循环。**  
把这条线真正理顺后，你后面再看上传、下载和日志异步刷盘，就能明确知道它们分别建立在什么基础之上。
