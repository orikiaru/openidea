#pragma once
#include "oi_bytes.h"
#include <vector>
#include <array>
#include <span>
#include <list>
#include <map>
#include <string>
#include <string.h>
#include <algorithm>
#include <bit>
#include <exception>
#include <type_traits>
#include <utility>

namespace OI
{
namespace Rpc
{
class Serialize;
}
}
namespace OI
{
namespace Base
{
// 解码字节不够或类型写不进去。调用方用它丢掉这一包。
// Insufficient input or an unencodable type. The caller discards the packet.
struct ParserException : public std::exception
{
	const char* what() const noexcept override
	{
		return "ParserException";
	}
};

// PreparePbHeader 的结果。序号允许为负，框架协议号用负数。长度最高位为 1 是 BAD。
// Result of PreparePbHeader. Framework protocol IDs can be negative. A set high bit in the length means BAD.
enum PbHeaderState
{
	PB_HEADER_OK = 0,
	PB_HEADER_NEED_MORE,
	PB_HEADER_BAD,
};

template <typename T>
struct PbFixedTrait
{
	static const bool bValue = std::is_arithmetic<T>::value || std::is_enum<T>::value;
};

static_assert(std::endian::native == std::endian::little || std::endian::native == std::endian::big, "mixed-endian hosts are not supported");

// 序列化统一小端：小端主机原样拷贝，大端主机翻转字节。
// Encode in little-endian order. Copy bytes directly on little-endian hosts and reverse them on big-endian hosts.
template <typename T>
void StoreLittleEndian(void* pDestination, const T& stValue)
{
	static_assert(PbFixedTrait<T>::bValue);
	memcpy(pDestination, &stValue, sizeof(T));
	if constexpr (std::endian::native == std::endian::big)
	{
		auto* pBytes = static_cast<unsigned char*>(pDestination);
		std::reverse(pBytes, pBytes + sizeof(T));
	}
}

template <typename T>
T LoadLittleEndian(const void* pSource)
{
	static_assert(PbFixedTrait<T>::bValue);
	unsigned char vBytes[sizeof(T)];
	memcpy(vBytes, pSource, sizeof(T));
	if constexpr (std::endian::native == std::endian::big)
	{
		std::reverse(vBytes, vBytes + sizeof(T));
	}
	T stValue;
	memcpy(&stValue, vBytes, sizeof(T));
	return stValue;
}

class BytesStream;

// 按字段号升序排列，大小只与实际字段数有关。
// Sorted by field number. Storage depends only on the number of fields present.
using PbReadFn = void (*)(BytesStream&, uint32_t, void*);
struct PbField
{
	uint32_t iSequence;
	PbReadFn fnRead;
};

// 带读游标的字节流。编码往末尾追加，解码从游标往前读，字节不够抛 ParserException。
// Byte stream with a read cursor. Encoding appends. Decoding advances the cursor and throws ParserException on short input.
class BytesStream : public Bytes
{
	// 下一次读取的起点。
	// Starting position of the next read.
	size_t m_iCurrentPosition;
	// StartTransaction 记下的游标。RollBack 回到这里。
	// Cursor saved by StartTransaction and restored by RollBack.
	size_t m_iSnapshotPosition;
	size_t m_iLimit = SIZE_MAX;
	static constexpr size_t m_iDefaultDecodeBudgetBytes = 64 * 1024 * 1024;
	size_t m_iDecodeBudgetBytes = m_iDefaultDecodeBudgetBytes;
	size_t m_iDecodedBytes = 0;
	size_t m_iSnapshotDecodedBytes = 0;

	// 同一帧内按容器元素存储和变长正文累计，先除后乘避免长度溢出。
	// Charge container storage and variable-length payloads to the frame. Divide before multiplying to avoid overflow.
	void ChargeDecode(size_t iCount, size_t iElementBytes)
	{
		if (iCount > (m_iDecodeBudgetBytes - m_iDecodedBytes) / iElementBytes)
		{
			throw ParserException();
		}
		m_iDecodedBytes += iCount * iElementBytes;
	}

  public:
	BytesStream()
	    : m_iCurrentPosition(0), m_iSnapshotPosition(0)
	{
	}
	BytesStream(const Bytes& stBytes, size_t iDecodeBudgetBytes = m_iDefaultDecodeBudgetBytes)
	    : Bytes(stBytes), m_iCurrentPosition(0), m_iSnapshotPosition(0), m_iDecodeBudgetBytes(iDecodeBudgetBytes)
	{
	}
	BytesStream(const char* pData, size_t iDataLength, size_t iDecodeBudgetBytes = m_iDefaultDecodeBudgetBytes)
	    : Bytes(pData, iDataLength), m_iCurrentPosition(0), m_iSnapshotPosition(0), m_iDecodeBudgetBytes(iDecodeBudgetBytes)
	{
	}
	void Clear()
	{
		Bytes::Clear();
		m_iCurrentPosition = 0;
		m_iSnapshotPosition = 0;
		m_iLimit = SIZE_MAX;
		m_iDecodedBytes = 0;
		m_iSnapshotDecodedBytes = 0;
	}
	Bytes& GetMutableBuff()
	{
		return *this;
	}
	const Bytes& GetUnMutableBuff() const
	{
		return *this;
	}
	size_t GetCurPos() const
	{
		return m_iCurrentPosition;
	}
	void AddCurPos(size_t iOffset)
	{
		if (iOffset > RemainSize())
		{
			throw ParserException();
		}
		m_iCurrentPosition += iOffset;
	}
	char* GetCurPtr()
	{
		return &(Begin()[m_iCurrentPosition]);
	}
	size_t RemainSize() const
	{
		return std::min(Size(), m_iLimit) - m_iCurrentPosition;
	}

	size_t PushLimit(size_t iSize)
	{
		if (iSize > RemainSize())
		{
			throw ParserException();
		}
		const size_t iOld = m_iLimit;
		m_iLimit = m_iCurrentPosition + iSize;
		return iOld;
	}
	void PopLimit(size_t iOld)
	{
		m_iLimit = iOld;
	}
	class ReadLimit
	{
		BytesStream& m_stStream;
		size_t m_iOld;
		bool m_bSkip;

	  public:
		ReadLimit(BytesStream& stStream, size_t iSize, bool bSkip = false)
		    : m_stStream(stStream), m_iOld(stStream.PushLimit(iSize)), m_bSkip(bSkip)
		{
		}
		ReadLimit(const ReadLimit&) = delete;
		ReadLimit& operator=(const ReadLimit&) = delete;
		~ReadLimit()
		{
			if (m_bSkip)
			{
				m_stStream.AddCurPos(m_stStream.RemainSize());
			}
			m_stStream.PopLimit(m_iOld);
		}
	};

	// 记下当前读游标，半包解析失败时可以退回去。
	// Save the read cursor so a partial packet can be retried.
	void StartTransaction()
	{
		m_iSnapshotPosition = m_iCurrentPosition;
		m_iSnapshotDecodedBytes = m_iDecodedBytes;
	}
	// 同一收包缓冲可含多帧，每个独立帧有自己的预算。
	// Each frame in the receive buffer has its own budget.
	void StartReadFrame()
	{
		m_iDecodedBytes = 0;
		StartTransaction();
	}
	// 换每帧解码预算。只在开始解码前调用，下一次 StartReadFrame 起按新值计数。
	// Set the per-frame decoding budget before decoding begins. The new limit applies from the next StartReadFrame.
	void SetDecodeBudget(size_t iBytes)
	{
		m_iDecodeBudgetBytes = iBytes;
		m_iDecodedBytes = 0;
		m_iSnapshotDecodedBytes = 0;
	}
	static constexpr size_t DefaultDecodeBudgetBytes()
	{
		return m_iDefaultDecodeBudgetBytes;
	}
	// 读游标退回最近一次 StartTransaction。
	// Restore the cursor saved by the most recent StartTransaction.
	void RollBack()
	{
		if (m_iSnapshotPosition > std::min(Size(), m_iLimit))
		{
			throw ParserException();
		}
		m_iCurrentPosition = m_iSnapshotPosition;
		m_iDecodedBytes = m_iSnapshotDecodedBytes;
	}

	template <typename T>
	typename std::enable_if<PbFixedTrait<T>::bValue, BytesStream&>::type
	operator<<(const T& stValueLocal)
	{
		unsigned char vBytes[sizeof(T)];
		StoreLittleEndian(vBytes, stValueLocal);
		Append(vBytes, sizeof(T));
		return *this;
	}
	template <typename T>
	typename std::enable_if<PbFixedTrait<T>::bValue, BytesStream&>::type
	operator>>(T& stValueLocal)
	{
		if (RemainSize() < sizeof(T))
		{
			throw ParserException();
		}
		if constexpr (std::is_same_v<T, bool>)
		{
			const auto iValue = static_cast<unsigned char>(*GetCurPtr());
			if (iValue > 1)
			{
				throw ParserException();
			}
			stValueLocal = iValue != 0;
		}
		else
		{
			stValueLocal = LoadLittleEndian<T>(GetCurPtr());
		}
		m_iCurrentPosition += sizeof(T);
		return *this;
	}
	BytesStream& operator<<(const std::string& sFirst);
	BytesStream& operator<<(const Bytes& stFirst);
	BytesStream& operator<<(const BytesStream& stFirst); // 全量写入，内容本身已经是序列化结果 / Write all bytes as already serialized data

	BytesStream& operator<<(const ::OI::Rpc::Serialize& stFirst);

	BytesStream& operator>>(std::string& sFirst);
	BytesStream& operator>>(Bytes& stFirst);
	BytesStream& operator>>(::OI::Rpc::Serialize& stFirst);

	template <typename T>
	BytesStream& operator>>(std::vector<T>& stValueLocal)
	{
		static_assert(!std::is_same_v<T, bool>, "vector<bool> is not a protocol container");
		uint32_t iCount = 0;
		(*this) >> iCount;
		// 先验证线上最小长度及本地预算。变长元素逐个解码成功后才扩容。
		// Check the minimum wire size and local budget first. Grow only after each variable-length element decodes successfully.
		constexpr size_t iMinElementSize = PbFixedTrait<T>::bValue ? sizeof(T) : sizeof(uint32_t);
		if (iCount > 0x7FFFFFFF || iCount > RemainSize() / iMinElementSize)
		{
			throw ParserException();
		}
		ChargeDecode(iCount, sizeof(T));
		std::vector<T> vDecoded;
		if constexpr (PbFixedTrait<T>::bValue)
		{
			vDecoded.reserve(iCount);
		}
		for (uint32_t iIndex = 0; iIndex < iCount; ++iIndex)
		{
			T stElement{};
			(*this) >> stElement;
			vDecoded.push_back(std::move(stElement));
		}
		stValueLocal = std::move(vDecoded);
		return *this;
	}
	template <typename T>
	BytesStream& operator<<(const std::vector<T>& stValueLocal)
	{
		static_assert(!std::is_same_v<T, bool>, "vector<bool> is not a protocol container");
		if (stValueLocal.size() > 0x7FFFFFFF)
		{
			throw ParserException();
		}
		(*this) << static_cast<uint32_t>(stValueLocal.size());
		for (const auto& stValue : stValueLocal)
		{
			(*this) << stValue;
		}
		return *this;
	}
	template <typename K, typename V>
	BytesStream& operator>>(std::map<K, V>& stValueLocal)
	{
		uint32_t iCount = 0;
		(*this) >> iCount;
		constexpr size_t iMinKeySize = PbFixedTrait<K>::bValue ? sizeof(K) : sizeof(uint32_t);
		constexpr size_t iMinValueSize = PbFixedTrait<V>::bValue ? sizeof(V) : sizeof(uint32_t);
		if (iCount > 0x7FFFFFFF || iCount > RemainSize() / (iMinKeySize + iMinValueSize))
		{
			throw ParserException();
		}
		// 按键值对象加四个指针大小估计树节点，变长内容在读取时另计。
		// Estimate each tree node as a key-value pair plus four pointers. Charge variable-length data as it is read.
		ChargeDecode(iCount, sizeof(typename std::map<K, V>::value_type) + 4 * sizeof(void*));
		std::map<K, V> mDecoded;
		for (uint32_t iIndex = 0; iIndex < iCount; ++iIndex)
		{
			K stKey{};
			V stValue{};
			(*this) >> stKey >> stValue;
			if (!mDecoded.emplace(std::move(stKey), std::move(stValue)).second)
			{
				throw ParserException();
			}
		}
		stValueLocal = std::move(mDecoded);
		return *this;
	}
	template <typename K, typename V>
	BytesStream& operator<<(const std::map<K, V>& stValueLocal)
	{
		if (stValueLocal.size() > 0x7FFFFFFF)
		{
			throw ParserException();
		}
		(*this) << static_cast<uint32_t>(stValueLocal.size());
		for (const auto& [stKey, stValue] : stValueLocal)
		{
			(*this) << stKey << stValue;
		}
		return *this;
	}

	// 整包：协议id + totalsize + (seqid + size + data) 重复。
	// totalsize 是后面所有 seqid+size+data 的总字节数。
	// seqid 从 0 起，按字段声明顺序对应；允许缺号、乱序。
	// 没出现的 seqid 保持字段原值，不认识的 seqid 按 size 跳过。
	// 每个字段只占一条；vector/map 的字段体是数量加元素，嵌套值自行编码。
	// 字段头、长度前缀、定宽整数、枚举、float、double 都是小端，不看主机字节序。
	// Packet layout is protocol ID, totalsize and repeated (seqid, size, data) entries.
	// totalsize counts all bytes in the following entries.
	// seqid starts at zero and follows field declaration order. Gaps and out-of-order fields are allowed.
	// Missing fields retain their values. Skip unknown field numbers by size.
	// Each field occurs once. Vectors and maps encode a count followed by elements. Nested values encode themselves.
	// Field headers, length prefixes, fixed-width integers, enums, floats and doubles use little-endian wire order on every host.
	BytesStream& WritePbRaw(uint32_t iSequence, const void* pData, uint32_t iSize);
	PbHeaderState PreparePbHeader(uint32_t& iSequence, uint32_t& iSize)
	{
		if (RemainSize() < sizeof(uint32_t) * 2)
		{
			return PB_HEADER_NEED_MORE;
		}
		uint32_t iSequenceValue = LoadLittleEndian<uint32_t>(GetCurPtr());
		uint32_t iSizeValue = LoadLittleEndian<uint32_t>(GetCurPtr() + sizeof(uint32_t));
		if ((int32_t)iSizeValue < 0)
		{
			return PB_HEADER_BAD;
		}
		if (RemainSize() - sizeof(uint32_t) * 2 < (size_t)iSizeValue)
		{
			return PB_HEADER_NEED_MORE;
		}
		m_iCurrentPosition += sizeof(uint32_t) * 2;
		iSequence = iSequenceValue;
		iSize = iSizeValue;
		return PB_HEADER_OK;
	}
	void ReadPbHeader(uint32_t& iSequence, uint32_t& iSize)
	{
		if (PreparePbHeader(iSequence, iSize) != PB_HEADER_OK)
		{
			throw ParserException();
		}
	}
	void SkipPb(uint32_t iSize)
	{
		AddCurPos(iSize);
	}

	template <typename T>
	typename std::enable_if<PbFixedTrait<T>::bValue, BytesStream&>::type
	WritePb(uint32_t iSequence, const T& stValueLocal)
	{
		unsigned char vBytes[sizeof(T)];
		StoreLittleEndian(vBytes, stValueLocal);
		return WritePbRaw(iSequence, vBytes, (uint32_t)sizeof(T));
	}
	BytesStream& WritePb(uint32_t iSequence, const std::string& sValue);
	BytesStream& WritePb(uint32_t iSequence, const Bytes& stValueLocal);
	BytesStream& WritePb(uint32_t iSequence, const ::OI::Rpc::Serialize& stValueLocal);
	template <typename T>
	BytesStream& WritePb(uint32_t iSequence, const std::vector<T>& stValueLocal)
	{
		BytesStream stPayload;
		stPayload << stValueLocal;
		return WritePb(iSequence, static_cast<const Bytes&>(stPayload));
	}

	template <typename T>
	typename std::enable_if<PbFixedTrait<T>::bValue, void>::type
	ReadPb(uint32_t iSize, T& stValueLocal)
	{
		if (iSize != (uint32_t)sizeof(T))
		{
			throw ParserException();
		}
		(*this) >> stValueLocal;
	}
	void ReadPb(uint32_t iSize, std::string& sValue);
	void ReadPb(uint32_t iSize, Bytes& stValueLocal);
	void ReadPb(uint32_t iSize, ::OI::Rpc::Serialize& stValueLocal);
	template <typename T>
	void ReadPb(uint32_t iSize, std::vector<T>& stValueLocal)
	{
		ReadPbContainer(iSize, stValueLocal);
	}
	template <typename K, typename V>
	BytesStream& WritePb(uint32_t iSequence, const std::map<K, V>& stValueLocal)
	{
		BytesStream stPayload;
		stPayload << stValueLocal;
		return WritePb(iSequence, static_cast<const Bytes&>(stPayload));
	}
	template <typename K, typename V>
	void ReadPb(uint32_t iSize, std::map<K, V>& stValueLocal)
	{
		ReadPbContainer(iSize, stValueLocal);
	}

	BytesStream& ReadFields(void* pObject, std::span<const PbField> vFields, std::span<uint8_t> vSeen);
	// mFields 按字段号索引，一个进程一份。vSeen 用字段号当下标，长度要盖住最大字段号。
	// The process shares mFields, indexed by field number. vSeen must cover the largest field number.
	BytesStream& ReadFieldsByMap(void* pObject, const std::map<uint32_t, PbReadFn>& mFields, std::span<uint8_t> vSeen);

  private:
	template <typename T>
	void ReadPbContainer(uint32_t iSize, T& stValueLocal)
	{
		ReadLimit stLimit(*this, iSize);
		T stDecoded;
		(*this) >> stDecoded;
		if (RemainSize() != 0)
		{
			throw ParserException();
		}
		stValueLocal = std::move(stDecoded);
	}
};
}
}

// 表项直接生成对应成员的解码函数，不引入成员指针模板实例。
// Each entry generates a decoder for its member without instantiating a pointer-to-member template.
#define OI_PB_FIELD(Type, Sequence, Member)                                             \
	::OI::Base::PbField                                                                 \
	{                                                                                   \
		Sequence, +[](::OI::Base::BytesStream& stStream, uint32_t iSize, void* pObject) \
		{                                                                               \
			stStream.ReadPb(iSize, static_cast<Type*>(pObject)->Member);                \
		}                                                                               \
	}

// 和 OI_PB_FIELD 同一条读函数，收进按字段号索引的 map。没人调用就不会实例化到调用方里。
// Store the same reader as OI_PB_FIELD in a map keyed by field number. The caller instantiates it only when used.
#define OI_PB_MAP_FIELD(Type, Sequence, Member)                                         \
	{                                                                                   \
	    Sequence, +[](::OI::Base::BytesStream& stStream, uint32_t iSize, void* pObject) \
	{                                                                                   \
		stStream.ReadPb(iSize, static_cast<Type*>(pObject)->Member);                    \
	}}
