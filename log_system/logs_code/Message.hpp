#pragma once

#include <memory>
#include <sstream>
#include <thread>

#include "Level.hpp"
#include "Util.hpp"
#include "../../src/server/RequestTrace.hpp"

namespace mylog
{
  struct LogMessage
  {
    using ptr = std::shared_ptr<LogMessage>;

    LogMessage() = default;

    LogMessage(LogLevel::value level, std::string file, size_t line,
               std::string name, std::string payload)
        : name_(name),
          file_name_(file),
          payload_(payload),
          level_(level),
          line_(line),
          ctime_(Util::Date::Now()),
          tid_(std::this_thread::get_id())
    {
    }

    std::string format()
    {
      std::stringstream ret;

      struct tm t;
      localtime_r(&ctime_, &t);
      char buf[128];
      strftime(buf, sizeof(buf), "%H:%M:%S", &t);

      const std::string req_tag = storage::RequestTrace::CurrentReqTag(); /* req 前缀统一在这里补 */
      const std::string formatted_payload = req_tag + payload_;           /* 空 request_id 时格式保持不变 */

      std::string tmp1 = "[" + std::string(buf) + "][";
      std::string tmp2 = "[" + std::string(LogLevel::ToString(level_)) + "][" +
                         name_ + "][" + file_name_ + ":" +
                         std::to_string(line_) + "]\t" + formatted_payload + "\n";
      ret << tmp1 << tid_ << tmp2;
      return ret.str();
    }

    size_t line_;
    time_t ctime_;
    std::string file_name_;
    std::string name_;
    std::string payload_;
    std::thread::id tid_;
    LogLevel::value level_;
  };
} // namespace mylog
