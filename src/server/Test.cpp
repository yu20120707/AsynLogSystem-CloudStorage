
#define DEBUG_LOG
#include "Service.hpp"
#include "AnalysisDB.hpp"
#include <thread>
using namespace std;

storage::DataManager *data_;
storage::AnalysisDB *analysis_db_;
ThreadPool* tp=nullptr;
mylog::Util::JsonData* g_conf_data;
void service_module()
{
    storage::Service s;
    mylog::GetLogger("asynclogger")->Info("service step in RunModule");
    s.RunModule();
}

void log_system_module_init()
{
    g_conf_data = mylog::Util::JsonData::GetJsonData();
    tp = new ThreadPool(g_conf_data->thread_count);
    std::shared_ptr<mylog::LoggerBuilder> Glb(new mylog::LoggerBuilder());
    Glb->BuildLoggerName("asynclogger");
    Glb->BuildLoggerFlush<mylog::RollFileFlush>("./logfile/RollFile_log",
                                              1024 * 1024);
    // The LoggerManger has been built and is managed by members of the LoggerManger class
    //The logger is assigned to the managed object, and the caller lands the log by invoking the singleton managed object
    mylog::LoggerManager::GetInstance().AddLogger(Glb->Build());
}
int main()
{
    log_system_module_init();
    data_ = new storage::DataManager();
    analysis_db_ = new storage::AnalysisDB(storage::Config::GetInstance()->GetAnalysisDbFile());
    if (analysis_db_->Ready() == false)
    {
        mylog::GetLogger("asynclogger")->Fatal("analysis_db init fail: %s", analysis_db_->LastError().c_str());
        delete analysis_db_;
        analysis_db_ = nullptr;
        delete(data_);
        return 1;
    }

    thread t1(service_module);

    t1.join();
    delete(analysis_db_);
    delete(data_);
    delete(tp);
    return 0;
}
