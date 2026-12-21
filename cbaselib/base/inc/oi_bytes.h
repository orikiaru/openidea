#pragma once
#include "oi_header.h"
#include <stddef.h>
#include <string>

namespace OI
{
namespace Base
{
// 连续字节缓冲。
// 容量和有效长度分开：Begin() 在 [0, Capacity()) 内可写，Size() 才是有效数据。
// 这样 read/aio 可以先 Reserve，再往 Begin() 里写，写完 Commit。
// 从头部删除只挪起点，不搬数据；扩容不清零，拷贝只拷有效数据。
// Contiguous byte buffer.
// Begin() is writable over [0, Capacity()). Only Size() bytes contain valid data.
// For read or asynchronous I/O, call Reserve, write at Begin(), then call Commit.
// Removing a prefix advances the start offset. Growth leaves new memory uninitialized. Copies include only valid bytes.
class Bytes
{
	// 一整块分配。空缓冲不使用它。
	// Single backing allocation, unused when the buffer is empty.
	char* m_pMemory;
	// 分配长度。
	// Allocated size.
	size_t m_iCapacity;
	// 有效数据在块里的起点。从头部删除只增加它，不搬数据。
	// Offset of valid data. Removing a prefix advances the offset without moving bytes.
	size_t m_iHead;
	// 有效字节数。
	// Number of valid bytes.
	size_t m_iSize;
	// 空缓冲的 Data() 指向它，避免返回空指针。
	// Data() points here when empty so it always returns a valid pointer.
	static char m_iEmptyCharacter;

	// 容量不够时换一块更大的。
	// Replace the allocation with a larger one when capacity runs out.
	void Grow(size_t iNeed, size_t iCapacityLimit = SIZE_MAX);
	// 可写起点。
	// Start of writable storage.
	char* Mutable()
	{
		return m_pMemory ? m_pMemory + m_iHead : &m_iEmptyCharacter;
	}
	// 源区间是否落在本缓冲里。插入时用来避免覆盖自己。
	// Check whether the source range lies in this buffer to avoid overwriting it during insertion.
	bool Overlaps(const void* pData) const;

  public:
	Bytes();
	Bytes(const char* pData, size_t iLength);
	Bytes(const Bytes& stOther);
	Bytes& operator=(const Bytes& stOther);
	Bytes(Bytes&& stOther);
	Bytes& operator=(Bytes&& stOther);
	virtual ~Bytes();

	void Erase(const void* pBegin, size_t iLength)
	{
		Erase((const char*)pBegin, iLength);
	}
	void Erase(const char* pBegin, size_t iLength);
	void Erase(int iOffset, size_t iLength)
	{
		if (iOffset >= 0)
		{
			Erase((size_t)iOffset, iLength);
		}
	}
	// 删除 [offset, offset+len)，超出末尾的部分会被截断
	// Erase [offset, offset+len), clipping the range at the end.
	size_t Erase(size_t iOffset, size_t iLength);

	// 插到 offset。offset == Size() 时等同 Append；offset 更大则断言
	// Insert at offset. Size() appends. A larger offset triggers an assertion.
	size_t Insert(size_t iOffset, const void* pData, size_t iLength);

	// 追加到末尾。返回写入的字节数。
	// Append and return the number of bytes written.
	size_t Append(const void* pData, size_t iLength);
	size_t Append(const Bytes& stBytes);
	// 插到开头。
	// Prepend to the buffer.
	size_t AppendForward(const void* pData, size_t iLength);

	// 覆盖 [offset, offset+len)。超出 Size() 会断言并截断
	// Overwrite [offset, offset+len). Writing past Size() triggers an assertion and clips the range.
	size_t Replace(size_t iOffset, const void* pData, size_t iLength);

	// 有效数据起点，只读。空缓冲不返回空指针。
	// Read-only start of valid data. Always non-null, even when empty.
	const char* Data() const
	{
		return m_pMemory ? m_pMemory + m_iHead : &m_iEmptyCharacter;
	}
	// 可写起点，范围到 Capacity()。
	// Start of writable storage, with Capacity() bytes available.
	char* Begin()
	{
		return Mutable();
	}
	// 指向有效数据的末尾，这个位置本身不能读
	// One past the last valid byte. Do not read at this position.
	char* End()
	{
		return Begin() + m_iSize;
	}

	size_t Size() const
	{
		return m_iSize;
	}
	size_t Capacity() const
	{
		return m_iCapacity - m_iHead;
	}

	// n 大于当前有效长度时只扩容，不改 Size()。
	// n 更小时把 Size() 收到 n，容量保留，避免写缓冲反复缩容。
	// If n exceeds the valid length, grow capacity without changing Size().
	// For smaller n, shrink Size() to n and retain capacity for subsequent writes.
	size_t Reserve(size_t iSize);
	// 按需扩容，分配时连同增长余量一起限制。
	// Grow as needed, applying the allocation limit to the growth margin as well.
	size_t Reserve(size_t iSize, size_t iCapacityLimit);
	// 直接往 End() 写了 n 字节后调用。n 超过 Capacity() - Size() 抛 std::out_of_range
	// Call after writing n bytes at End(). Throws std::out_of_range if n exceeds Capacity() - Size().
	void Commit(size_t iNumber);
	// 交换两块缓冲的指针和长度。
	// Swap the pointers and lengths of two buffers.
	void Swap(Bytes& stOther);
	// 有效数据清掉，容量保留。
	// Clear valid data and retain capacity.
	void Clear();
};
}
}
