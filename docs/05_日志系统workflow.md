# 日志系统 workflow

## 1. 这篇文档讲什么

这篇文档只讲日志主链路：

**一条日志从业务代码里被调用开始，到最终被异步刷到终端或日志文件，严重日志再走远程备份，这中间到底经过了哪些模块。**

这套日志系统虽然放在云存储项目里，但它本质上是一套相对独立的基础组件。  
如果你能把这条链路吃透，后面不管你是讲项目、写简历，还是自己实现简化版异步日志，都会更有底。

## 2. 先看整体结构

日志系统相关代码主要在：

- `log_system/logs_code/MyLog.hpp`
- `log_system/logs_code/Manager.hpp`
- `log_system/logs_code/AsyncLogger.hpp`
- `log_system/logs_code/Message.hpp`
- `log_system/logs_code/AsyncWorker.hpp`
- `log_system/logs_code/AsyncBuffer.hpp`
- `log_system/logs_code/LogFlush.hpp`
- `log_system/logs_code/Util.hpp`
- `log_system/logs_code/ThreadPoll.hpp`
- `log_system/logs_code/backlog/CliBackupLog.hpp`

你可以先把它们的角色粗略记成下面这样：

- `MyLog`：对外入口
- `Manager`：日志器注册中心
- `AsyncLogger`：日志主调度器
- `Message`：日志格式化器
- `AsyncWorker`：后台搬运线程
- `AsyncBuffer`：日志内存缓冲区
- `LogFlush`：最终输出层

## 3. 日志总流程图

先把整条链路记住：

```text
业务代码调用 mylog::GetLogger("asynclogger")->Info(...)
-> MyLog / LoggerManager 返回 logger
-> AsyncLogger::Info
-> vasprintf 组织原始日志文本
-> AsyncLogger::serialize
-> LogMessage::format 生成标准日志字符串
-> Error/Fatal 额外走线程池备份链路
-> AsyncLogger::Flush
-> AsyncWorker::Push
-> 写入生产者缓冲区
-> 后台线程 ThreadEntry
-> 交换双缓冲
-> AsyncLogger::RealFlush
-> LogFlush::Flush
-> stdout / file / roll file
```

一句话概括：

**业务线程负责“生成日志并交出去”，后台线程负责“真正把日志刷出去”。**

## 4. 先补一条启动时的准备链路

虽然这篇文档主要讲“写一条日志时发生了什么”，但有一个前提你必须先知道：

日志器 `asynclogger` 在服务启动时就已经被创建并注册好了。

对应代码在 `src/server/Test.cpp:17-27`：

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

它完成了 4 件关键事：

- 读取日志配置 `config.conf`
- 创建线程池 `tp`
- 构造一个名为 `asynclogger` 的 logger
- 注册进 `LoggerManager`

## 5. 第一步：业务代码如何拿到 logger

入口在 `log_system/logs_code/MyLog.hpp:5-6`

```cpp
AsyncLogger::ptr GetLogger(const std::string &name) {
    return LoggerManager::GetInstance().GetLogger(name);
}
```

真正管理 logger 的类在 `log_system/logs_code/Manager.hpp:32-38`

```cpp
AsyncLogger::ptr GetLogger(const std::string &name)
{
    std::unique_lock<std::mutex> lock(mtx_);
    auto it = loggers_.find(name);
    if (it == loggers_.end())
        return AsyncLogger::ptr();
    return it->second;
}
```

所以这条线是：

```text
mylog::GetLogger("asynclogger")
-> LoggerManager::GetInstance()
-> GetLogger("asynclogger")
-> 返回 AsyncLogger::ptr
```

## 6. 第二步：进入 `AsyncLogger::Info / Error / Fatal`

以 `Info()` 为例，定义在 `log_system/logs_code/AsyncLogger.hpp:51-67`

```cpp
void Info(const std::string &file, size_t line, const std::string format,
          ...)
{
    va_list va;
    va_start(va, format);
    char *ret;
    int r = vasprintf(&ret, format.c_str(), va);
    ...
    serialize(LogLevel::value::INFO, file, line, ret);
    free(ret);
}
```

这里的 5 个接口：

- `Debug`
- `Info`
- `Warn`
- `Error`
- `Fatal`

本质上都是：

**先标记日志级别，再把内容统一转交给 `serialize()`。**

## 7. 第三步：`serialize()` 组织标准日志字符串

定义在 `log_system/logs_code/AsyncLogger.hpp:122-146`

```cpp
void serialize(LogLevel::value level, const std::string &file, size_t line,
               char *ret)
{
    LogMessage msg(level, file, line, logger_name_, ret);
    std::string data = msg.format();
    ...
    Flush(data.c_str(), data.size());
}
```

### `LogMessage::format()` 长什么样

定义在 `log_system/logs_code/Message.hpp:25-36`

```cpp
std::string format()
{
  std::stringstream ret;
  ...
  std::string tmp2 = '[' + std::string(LogLevel::ToString(level_)) + "][" + name_ + "][" + file_name_ + ":" + std::to_string(line_) + "]\t" + payload_ + "\n";
  ret << tmp1 << tid_ << tmp2;
  return ret.str();
}
```

所以最终生成的日志一般会包含：

- 时间
- 线程 ID
- 日志级别
- 日志器名
- 文件名和行号
- 具体消息内容

## 8. 第四步：Error / Fatal 会额外走远程备份链路

仍然在 `serialize()` 中，代码位置是 `log_system/logs_code/AsyncLogger.hpp:128-141`

```cpp
if (level == LogLevel::value::FATAL ||
    level == LogLevel::value::ERROR)
{
    try
    {
        auto ret = tp->enqueue(start_backup, data);
        ret.get();
    }
    catch (const std::runtime_error &e)
    {
        ...
    }
}
```

如果当前日志级别是：

- `ERROR`
- `FATAL`

除了正常刷盘外，还会额外提交一个线程池任务：

```cpp
start_backup(data)
```

备份真正怎么做，在 `log_system/logs_code/backlog/CliBackupLog.hpp:14-50`

```cpp
void start_backup(const std::string &message)
{
    int sock = socket(AF_INET, SOCK_STREAM, 0);
    ...
    server.sin_port = htons(g_conf_data->backup_port);
    inet_aton(g_conf_data->backup_addr.c_str(), &(server.sin_addr));
    ...
    write(sock, message.c_str(), message.size());
    close(sock);
}
```

这意味着严重日志还会额外通过 socket 发到远端备份服务。

### 这里有个很值得你注意的点

虽然它用了线程池：

```cpp
tp->enqueue(...)
```

但紧接着又调用了：

```cpp
ret.get();
```

所以这条备份链路并不是完全异步，更准确地说是“线程池执行 + 当前线程等待结果”。

## 9. 第五步：把日志字符串交给 `AsyncWorker`

对应代码：`log_system/logs_code/AsyncLogger.hpp:148-151`

```cpp
void Flush(const char *data, size_t len)
{
    asyncworker->Push(data, len);
}
```

这就是普通日志和严重日志最终都会走到的公共主线：

```text
标准日志字符串 data
-> AsyncLogger::Flush
-> AsyncWorker::Push
```

## 10. 第六步：`AsyncWorker::Push()` 把日志写入生产者缓冲区

定义在 `log_system/logs_code/AsyncWorker.hpp:29-38`

```cpp
void Push(const char *data, size_t len)
{
    std::unique_lock<std::mutex> lock(mtx_);
    if (AsyncType::ASYNC_SAFE == async_type_)
        cond_productor_.wait(lock, [&]()
                             { return len <= buffer_productor_.WriteableSize(); });
    buffer_productor_.Push(data, len);
    cond_consumer_.notify_one();
}
```

这里的含义是：

- 前台线程先把日志写进 `buffer_productor_`
- 如果是安全模式且空间不够，就阻塞等待
- 写完后唤醒后台线程

## 11. 第七步：`AsyncBuffer` 负责真正存放待刷日志

缓冲区定义在 `log_system/logs_code/AsyncBuffer.hpp`

最关键的几个接口是：

- `Push()`：`17-23`
- `Swap()`：`31-36`
- `ReadableSize()`：`41-44`
- `Begin()`：`45`
- `Reset()`：`56-60`

其中 `Push()` 的核心逻辑是：

```cpp
void Push(const char *data, size_t len)
{
    ToBeEnough(len);
    std::copy(data, data + len, &buffer_[write_pos_]);
    write_pos_ += len;
}
```

它只负责：

**把已经格式化好的日志字节流，存放在内存缓冲区里。**

## 12. 第八步：后台线程交换双缓冲并触发回调

后台线程主逻辑在 `log_system/logs_code/AsyncWorker.hpp:48-65`

```cpp
void ThreadEntry()
{
    while (!stop_)
    {
        {
            std::unique_lock<std::mutex> lock(mtx_);
            cond_consumer_.wait(lock, [&]()
                                { return stop_ || !buffer_productor_.IsEmpty(); });
            buffer_productor_.Swap(buffer_consumer_);
            if (async_type_ == AsyncType::ASYNC_SAFE)
                cond_productor_.notify_one();
        }
        callback_(buffer_consumer_);
        buffer_consumer_.Reset();
        if (stop_ && buffer_productor_.IsEmpty())
            return;
    }
}
```

这体现的是：

- 前台线程写 `buffer_productor_`
- 后台线程刷 `buffer_consumer_`
- 通过 `Swap()` 快速交换两块缓冲区

这就是双缓冲异步刷盘模型。

## 13. 第九步：回调 `AsyncLogger::RealFlush()`

回调函数在构造 `AsyncLogger` 时绑定进去，位置在 `AsyncLogger.hpp:23-28`

```cpp
asyncworker(std::make_shared<AsyncWorker>(
    std::bind(&AsyncLogger::RealFlush, this, std::placeholders::_1),
    type))
```

真正的回调函数定义在 `AsyncLogger.hpp:153-160`

```cpp
void RealFlush(Buffer &buffer)
{
    if (flushs_.empty())
        return;
    for (auto &e : flushs_)
    {
        e->Flush(buffer.Begin(), buffer.ReadableSize());
    }
}
```

`AsyncWorker` 自己并不知道怎么写日志，它只知道“什么时候该把一块缓冲区交给回调函数处理”。

## 14. 第十步：`LogFlush` 决定日志最终落地到哪里

抽象接口在 `log_system/logs_code/LogFlush.hpp:9-15`

```cpp
class LogFlush
{
public:
    virtual void Flush(const char *data, size_t len) = 0;
};
```

当前主要有三种输出方式：

- `StdoutFlush`：`17-24`
- `FileFlush`：`25-60`
- `RollFileFlush`：`62-137`

### 当前项目里真正用的是哪种

从 `src/server/Test.cpp:23-24` 可以看到：

```cpp
Glb->BuildLoggerFlush<mylog::RollFileFlush>("./logfile/RollFile_log",
                                          1024 * 1024);
```

也就是说，当前服务端日志最终走的是：

**滚动文件输出**

而 `RollFileFlush` 在 `72-92` 行中会：

- 检查是否需要切新文件
- `fwrite` 写日志
- 根据配置决定是否 `fflush` 或 `fsync`

## 15. 日志 workflow 的完整数据流

```text
业务代码中的 format + args
-> AsyncLogger::Info / Error / Fatal
-> vasprintf 生成原始字符串
-> LogMessage::format 生成标准日志行
-> AsyncWorker::Push
-> AsyncBuffer::Push
-> 后台线程 Swap 双缓冲
-> AsyncLogger::RealFlush
-> LogFlush::Flush
-> 滚动日志文件 / 标准输出
```

如果是 `Error/Fatal`，还会额外多一条：

```text
serialize()
-> tp->enqueue(start_backup, data)
-> CliBackupLog::start_backup()
-> socket 发送到远端备份服务
```

## 16. 用“代码跳转链”再压缩一遍

```text
log_system/logs_code/MyLog.hpp:5-6
GetLogger("asynclogger")
-> log_system/logs_code/Manager.hpp:32-38
LoggerManager::GetLogger()
-> log_system/logs_code/AsyncLogger.hpp:51-67
AsyncLogger::Info()
或
-> log_system/logs_code/AsyncLogger.hpp:85-117
Error() / Fatal()
-> log_system/logs_code/AsyncLogger.hpp:122-146
serialize()
-> log_system/logs_code/Message.hpp:25-36
LogMessage::format()
-> log_system/logs_code/AsyncLogger.hpp:148
Flush()
-> log_system/logs_code/AsyncWorker.hpp:29-38
Push()
-> log_system/logs_code/AsyncBuffer.hpp:17-23
Buffer::Push()
-> log_system/logs_code/AsyncWorker.hpp:48-65
ThreadEntry()
-> log_system/logs_code/AsyncLogger.hpp:153-160
RealFlush()
-> log_system/logs_code/LogFlush.hpp:72-92
RollFileFlush::Flush()
```

## 17. 这条 workflow 里最值得你记住的设计点

- 日志器管理和日志执行是分开的。
- 格式化和落盘是分开的。
- 前台线程和后台线程是分开的。
- 缓冲区和输出层是分开的。

这也是为什么这套日志系统虽然不大，但结构已经比较像一个独立组件。

## 18. 当前实现里非常值得你主动指出的问题

- Error / Fatal 备份并不是完全异步，因为后面有 `ret.get()`。
- `AsyncLogger.hpp` 里有一行明显可疑的残留文本，说明文件还可以继续清理。
- `log_system/logs_code/Util.hpp` 里的 `UnSerialize()` 成功分支最后仍然 `return false;`，这是明确的实现缺陷。

## 19. 一句话总结

日志系统 workflow 的本质是：**业务线程先把日志格式化成标准字符串，再交给 `AsyncWorker` 和 `AsyncBuffer` 异步缓存，最后由后台线程通过 `LogFlush` 刷到滚动文件或其他输出目标，严重日志还会额外走远程备份链路。**
