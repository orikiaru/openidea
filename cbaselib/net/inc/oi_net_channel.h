#pragma once
#include "oi_channel.h"
#include "oi_bytes.h"
namespace OI
{
namespace Net
{
//Session需要提供接口
//virtual void SwapInBuff(::OI::Base::Bytes& inBuff);			//全量交换读取来的inbuff
//virtual void SwapOutBuff(::OI::Base::Bytes& outBuff);			//全量交换需要输出的outbuff
//virtual bool IsClosed();							//确定会话是否已经处于关闭状态,处于此状态将会将会话析构
// Required Session interface.
// SwapInBuff exchanges the entire input buffer received from the channel.
// SwapOutBuff exchanges the entire buffer awaiting transmission.
// IsClosed reports whether the session can be destroyed.

class NetChannel : public Channel
{
	friend class Poll;
	void CloseOnStop();

  protected:
	::OI::Base::Bytes stInputBuffer;
	::OI::Base::Bytes stOutputBuffer;

  public:
	NetChannel(NetSocket, Session* pSession);
	virtual ~NetChannel();
	//epoll事件回调接口
	// epoll event callbacks.
	void DataIn() override = 0;  // 处理已解码的数据 / real_data_handle
	void DataOut() override = 0; // 发送实际数据 / real_data_send
	bool TryClose() override;
	//自定义销毁接口,默认为销毁会话并销毁自身
	// Custom destruction hook. By default, destroy the session and this object.
	virtual void Destroy();
};
}
}