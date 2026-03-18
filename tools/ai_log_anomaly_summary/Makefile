CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -pedantic
CXXFLAGS += -I../../src/common
TARGET := ai_log_anomaly_summary
SRC := main.cpp
LDLIBS := -lsqlite3
ENABLE_STAGE4_LLM ?= 0

ifeq ($(ENABLE_STAGE4_LLM),1)
	CXXFLAGS += -DAI_LOG_ENABLE_LLM=1
	# 云服务器上 jsoncpp 头文件安装在 /usr/include/jsoncpp/json/，
	# SiliconFlowClient.hpp 用的是 #include "jsoncpp/json/json.h"，
	# 因此需要把 /usr/include 加入搜索路径才能正确解析。
	CXXFLAGS += -I/usr/include
	LDLIBS += -ljsoncpp -lcurl
endif

.PHONY: all clean

# 当前所有实现都放在头文件内联定义里，所以 main.cpp 仍然是唯一编译入口。
# 阶段三开始需要共享 src/common/AnalysisDB.hpp，因此上面额外加了公共 include 路径和 sqlite3。
# 阶段四需要真实 LLM 调用时，在云服务器上使用：
# make ENABLE_STAGE4_LLM=1
all: $(TARGET)

$(TARGET): $(SRC)
	$(CXX) $(CXXFLAGS) -o $@ $^ $(LDLIBS)

clean:
	rm -f $(TARGET) $(TARGET).exe
