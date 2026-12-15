#include <protocomm.h>
#include <protocomm_security.h>
#include <cstring>
#include <cstdlib>
#include <BlinkerV2/security/ProvisioningNativeSessions.h>
// Required target link options: --wrap=protocomm_security1 and
// --wrap=protocomm_req_handle. Unwrapped code produces NO current witness and
// cannot authenticate this endpoint; a macro alone cannot manufacture a session.
extern "C" const protocomm_security_t __real_protocomm_security1;
extern "C" decltype(protocomm_req_handle) __real_protocomm_req_handle;
namespace {struct ModeNativeBinding{static const protocomm_security_t&original(){return __real_protocomm_security1;}};}
extern "C" const protocomm_security_t __wrap_protocomm_security1=blinker::ProvisioningSecurity1Hooks<ModeNativeBinding>::wrap();
extern "C" esp_err_t __wrap_protocomm_req_handle(protocomm_t*pc,const char*name,uint32_t session,const uint8_t*in,ssize_t n,uint8_t**out,ssize_t*written){
 // No serialization or output changes for other endpoint purposes/instances.
 if(!name||std::strcmp(name,"blinker-maint-v1")!=0)return __real_protocomm_req_handle(pc,name,session,in,n,out,written);
 esp_err_t result=ESP_ERR_INVALID_STATE;
 if(!blinker::ProvisioningNativeSessions::instance().request([&]{result=__real_protocomm_req_handle(pc,name,session,in,n,out,written);
   if(result==ESP_OK&&!blinker::ProvisioningNativeSessions::instance().currentWitness(session)){
       if(out&&*out){std::free(*out);*out=nullptr;}if(written)*written=0;result=ESP_ERR_INVALID_STATE;
   }})){if(out)*out=nullptr;if(written)*written=0;}
 return result;
}
