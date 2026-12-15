#ifndef BLINKER_ESP8266_TASK_MODULE_H
#define BLINKER_ESP8266_TASK_MODULE_H
#include "../TaskModule.h"
#include "../../ports/esp8266/Esp8266TaskStorage.h"
namespace blinker { namespace integration { namespace official_detail {
template<size_t Capacity> class Esp8266TaskModule {
 TaskModule<Capacity> tasks_;bool begun_;
public:
 Esp8266TaskModule(ITaskEnvironment& environment,ITaskTarget& target,const TaskWritePolicy& policy,Esp8266TaskSnapshotBlobStore& blob)
 :tasks_(blob,environment,target,policy),begun_(false){static_assert(Capacity==4,"Four slots only");}
 Result begin(){if(begun_)return Result::failure(ErrorCode::AlreadyExists);begun_=true;return tasks_.begin();}
 TaskEngine& engine(){return tasks_.engine();}
 bool initialCloudKeyCommitActive()const{return tasks_.initialCloudKeyCommitActive();}
 bool taskStorageFailed()const{return tasks_.taskStorageFailed();}
 Result installInitialCloudKeyVerified(IDeviceAccessStore& access,const DeviceKey& key,uint32_t epoch,
  const ControllerCredential& admin,IInitialCloudKeyCommitGuard* guard=nullptr){
  return tasks_.installInitialCloudKeyVerified(access,key,epoch,admin,guard);
 }
 Esp8266TaskModule(const Esp8266TaskModule&)=delete;
 Esp8266TaskModule& operator=(const Esp8266TaskModule&)=delete;
};
}}}
#endif
