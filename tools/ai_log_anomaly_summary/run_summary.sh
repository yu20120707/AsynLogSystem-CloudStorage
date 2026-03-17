#!/bin/bash

# ai_log_anomaly_summary 启动脚本
# 用法：./run_summary.sh [--log-dir <路径>] [其他参数]
# 默认读取 ../../src/server/logfile，结果写到 ./logfile/anomaly_summary.json

# 切换到脚本所在目录，保证配置文件和输出路径相对位置正确
cd "$(dirname "$0")"

# 检查可执行文件是否存在，不存在则先编译
if [ ! -f "./ai_log_anomaly_summary" ]; then
    echo "未找到可执行文件，正在编译..."
    make ENABLE_STAGE4_LLM=1
    if [ $? -ne 0 ]; then
        echo "编译失败，请检查依赖环境"
        exit 1
    fi
fi

echo "=========================================="
echo "   AI 日志异常摘要工具"
echo "=========================================="

# 把所有命令行参数透传给工具，方便临时覆盖 log-dir 等参数
./ai_log_anomaly_summary --log-dir ../../src/server/logfile "$@"

EXIT_CODE=$?
if [ $EXIT_CODE -eq 0 ]; then
    echo ""
    echo "摘要已写入 ./logfile/anomaly_summary.json"
else
    echo ""
    echo "运行失败，退出码: $EXIT_CODE"
fi

exit $EXIT_CODE


