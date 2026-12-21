#pragma once
#include <assert.h>
#include "oi_net_session.h"
namespace OI
{
namespace Log
{

class LogClientSession : public ::OI::Net::NetSession
{
  public:
	LogClientSession(::OI::Net::SessionManager* pMgr)
	    : NetSession(pMgr)
	{
	}
	virtual ~LogClientSession()
	{
	}
	void OnDataIn() override;  // 将原始数据解码或解密为实际数据 / raw_data->real_data   decode or decrypt
	void OnDataOut() override; // 将实际数据编码或加密为原始数据 / real_data->raw_data 	encode or encrypt
};
}
}
