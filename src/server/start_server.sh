#!/bin/bash

# 设置库路径
export LD_LIBRARY_PATH=/home/chenyu/bundle:$LD_LIBRARY_PATH

# 启动服务器
cd /home/chenyu/Chenyu-AsynLogSystem-CloudStorage/src/server

echo "=========================================="
echo "   Chenyu异步日志存储系统"
echo "=========================================="
echo "正在启动服务器..."
echo ""

# 检查是否已有实例在运行
if pgrep -f "./test" > /dev/null; then
    echo "⚠️  检测到已有服务器实例在运行"
    read -p "是否要终止旧实例并启动新实例? (y/n) " -n 1 -r
    echo ""
    if [[ $REPLY =~ ^[Yy]$ ]]; then
        pkill -f "./test"
        echo "已终止旧实例"
    else
        echo "退出..."
        exit 0
    fi
fi

# 启动服务器
./test
