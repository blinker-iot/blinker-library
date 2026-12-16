#pragma once
// Substitute the native crypto callbacks only. Session generations and
// decryption witnesses still run through the production Security1 hooks.
struct SecurityTable {
 int(*cleanup)(void*);
 int(*new_transport_session)(void*,uint32_t);int(*close_transport_session)(void*,uint32_t);
 int(*security_req_handler)(void*,const void*,uint32_t,const uint8_t*,ptrdiff_t,uint8_t**,ptrdiff_t*,void*);
 int(*decrypt)(void*,uint32_t,const uint8_t*,ptrdiff_t,uint8_t**,ptrdiff_t*);
};
struct NativeBinding{static const SecurityTable& original(){static SecurityTable t{+[](void*){return 0;},
 +[](void*,uint32_t){return 0;},+[](void*,uint32_t){return 0;},
 +[](void*,const void*,uint32_t,const uint8_t*,ptrdiff_t,uint8_t**,ptrdiff_t*,void*){return 0;},
 +[](void*,uint32_t,const uint8_t*,ptrdiff_t,uint8_t**,ptrdiff_t*){return 0;}};return t;}};
static auto hooks=ProvisioningSecurity1Hooks<NativeBinding>::wrap();
