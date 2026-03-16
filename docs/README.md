# 项目文档

该目录用于存放项目学习文档、源码讲解文档和核心流程说明。

当前文档如下：

- [00_项目总览.md](./00_项目总览.md)：面向初学者的项目总览，先讲项目目标、整体架构、核心 workflow 与数据流。
- [01_服务启动workflow.md](./01_服务启动workflow.md)：服务端启动流程文档，梳理日志初始化、配置读取、元数据恢复与 HTTP 服务启动过程。
- [02_文件上传workflow.md](./02_文件上传workflow.md)：上传链路文档，讲清请求如何进入 `Upload`、如何落盘以及如何生成元数据。
- [03_文件列表workflow.md](./03_文件列表workflow.md)：列表页链路文档，讲清首页如何读取元数据、渲染模板并返回 HTML。
- [04_文件下载workflow.md](./04_文件下载workflow.md)：下载链路文档，讲清 URL 如何映射到文件、如何解压、如何回包。
- [05_日志系统workflow.md](./05_日志系统workflow.md)：日志主链路文档，讲清一条日志从调用到异步刷盘、错误备份的完整过程。
- [06_服务端模块讲解.md](./06_服务端模块讲解.md)：从模块视角讲解服务端子系统，串联 `Service`、`Config`、`DataManager`、`Util` 的职责和协作关系。
- [07_日志模块讲解.md](./07_日志模块讲解.md)：从模块视角讲解日志系统，串联 `MyLog`、`Manager`、`AsyncLogger`、`AsyncWorker`、`AsyncBuffer`、`LogFlush` 等组件。
- [08_面试常见问题与参考回答.md](./08_面试常见问题与参考回答.md)：整理项目面试高频问题、回答要点与可直接使用的参考措辞。
- [service_hpp_guide.md](./service_hpp_guide.md)：`src/server/Service.hpp` 讲解文档。
- [data_manager_hpp_guide.md](./data_manager_hpp_guide.md)：`src/server/DataManager.hpp` 讲解文档。

建议阅读顺序：

1. 先看 `00_项目总览.md`，建立对项目整体结构的认识。
2. 再看 `01_服务启动workflow.md`，建立对程序入口、日志初始化和服务启动顺序的认识。
3. 再看 `02_文件上传workflow.md`，吃透上传请求、文件落盘和元数据写入这条主线。
4. 再看 `03_文件列表workflow.md`，理解首页为什么能显示已有文件列表。
5. 再看 `04_文件下载workflow.md`，理解下载 URL、解压、ETag 和回包链路。
6. 再看 `05_日志系统workflow.md`，把日志从调用到异步刷盘的全过程串起来。
7. 再看 `06_服务端模块讲解.md`，建立对服务端各模块边界与协作关系的整体认识。
8. 再看 `07_日志模块讲解.md`，建立对日志系统分层设计的整体认识。
9. 再看 `08_面试常见问题与参考回答.md`，把前面的流程和模块知识转成可输出的面试表达。
10. 最后再回看 `service_hpp_guide.md` 和 `data_manager_hpp_guide.md`，会更容易进入源码细节。
