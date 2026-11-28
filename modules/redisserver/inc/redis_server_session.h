#pragma once
#include "oi_net_session.h"

class RedisServer;

class RedisServerSession : public ::OI::Net::NetSession
{
	RedisServer* m_pOwner;
	int32_t m_iLink;
	bool m_bReadPaused = false;
	size_t ProcessInput(size_t iBudget);

  public:
	RedisServerSession(RedisServer* pOwner);
	virtual ~RedisServerSession();
	void Bind(int32_t iLink)
	{
		m_iLink = iLink;
	}
	int32_t LinkIndex() const
	{
		return m_iLink;
	}
	bool ResumeRead();
	void OnDataIn() override;
	void OnDataOut() override;
};
