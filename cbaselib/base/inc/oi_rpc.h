#pragma once
#include "oi_bytes_stream.h"

namespace OI
{
namespace Rpc
{
// 协议对象的二进制读写基类。生成结构和手写结构都从这里派生。
// Base for binary I/O of generated and handwritten protocol objects.
class Serialize
{
  public:
	virtual ~Serialize()
	{
	}
	// 把对象写进流。
	// Write this object to the stream.
	virtual ::OI::Base::BytesStream& serialize(::OI::Base::BytesStream& stOutputStream) const = 0;
	// 从流里读回对象。字节不够时由流抛出。
	// Read the object back from the stream. The stream throws on short input.
	virtual ::OI::Base::BytesStream& deserialize(::OI::Base::BytesStream& stOutputStream) = 0;
	// 编码入口，默认转到 serialize。
	// Encoding entry point. Delegates to serialize by default.
	virtual void Encode(::OI::Base::BytesStream& stOutputStream) const
	{
		serialize(stOutputStream);
	}
	// 解码入口，默认转到 deserialize。字节不够时由流抛出。
	// Decoding entry point. Delegates to deserialize by default. The stream throws on short input.
	virtual bool Decode(::OI::Base::BytesStream& stOutputStream)
	{
		deserialize(stOutputStream);
		return true;
	}

	virtual ::OI::Base::BytesStream& operator<<(::OI::Base::BytesStream& stOutputStream) const
	{
		return serialize(stOutputStream);
	}
	virtual ::OI::Base::BytesStream& operator>>(::OI::Base::BytesStream& stOutputStream)
	{
		return deserialize(stOutputStream);
	}
};

// 生成出来的协议结构的公共基类。必须实现 serialize 和 deserialize。
// Common base for generated protocol structures. Implement both serialize and deserialize.
class RpcData : public Serialize
{
  public:
	::OI::Base::BytesStream& serialize(::OI::Base::BytesStream& stOutputStream) const override = 0;
	::OI::Base::BytesStream& deserialize(::OI::Base::BytesStream& stOutputStream) override = 0;
};
}
}
