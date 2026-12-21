#pragma once

#include "oi_net_session.h"
namespace OI
{
namespace Rpc
{
class ProtoSessionManager;

class ProtoSession : public ::OI::Net::NetSession
{
	struct PartialFrameTimer;
	PartialFrameTimer* m_pIncompleteTimer = nullptr;
	void ArmIncompleteTimer();
	void CancelIncompleteTimer();
	size_t m_iFrameBytes;
	uint64_t m_iFrameTimeoutMilliseconds;
	// UDP 会话：一包里只放整帧，坏包和残包整包丢掉，不关会话，也不等后续字节。
	// UDP datagrams contain whole frames only. Drop malformed or incomplete datagrams in full without closing the session or waiting for more bytes.
	bool m_bDatagram;

  public:
	explicit ProtoSession(ProtoSessionManager* pMgr);
	void SetFrameLimits(size_t iBytes, uint64_t iTimeoutMilliseconds)
	{
		m_iFrameBytes = iBytes;
		m_iFrameTimeoutMilliseconds = iTimeoutMilliseconds;
	}
	void OnDataIn() override;  // 原始数据解码或解密为明文。 / raw_data->real_data   decode or decrypt
	void OnDataOut() override; // 明文编码或加密为原始数据。 / real_data->raw_data 	encode or encrypt
	void OnClose() override;
};
}
}
