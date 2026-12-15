#pragma once
#define PubSubClient FixturePubSubBase
#include "../../../host/stubs/PubSubClient.h"
#undef PubSubClient
class PubSubClient:public FixturePubSubBase {public:template<class T>explicit PubSubClient(T&){};};
