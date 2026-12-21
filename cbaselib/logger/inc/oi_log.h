#pragma once

#include <stddef.h>
#include <sstream>
#include <string_view>
#include <type_traits>
#include <utility>
#include "oi_header.h"
#define _CHECK_LOG_FORMAT_
#ifdef _CHECK_LOG_FORMAT_
#define CHECK_FORMAT(string_index, first_to_check) __attribute__((format(printf, string_index, first_to_check)))
#else
#define CHECK_FORMAT(string_index, first_to_check)
#endif

namespace OI
{
namespace Log
{
// 错误文本只转义控制字符，不把外部换行/NUL 当成日志边界；超长文本明确标记截断。
// 不分配堆内存，异常处理路径也可使用。调用方不要传请求正文或凭据。
// Escape control characters so line breaks and NUL in external errors cannot split entries. Mark truncated text explicitly.
// No heap allocation. Safe on exception paths. Never pass request bodies or credentials.
class DiagnosticText
{
  public:
	explicit DiagnosticText(std::string_view sText) noexcept;
	// 转义后的文本。
	// Escaped text.
	const char* GetText() const noexcept
	{
		return m_vText;
	}
	// 原文是否被截断。
	// Whether the original text was truncated.
	bool IsTruncated() const noexcept
	{
		return m_bTruncated;
	}

  private:
	// 转义后的文本，末尾带结束符。最长 4096 个可见字符。
	// Null-terminated escaped text, up to 4,096 visible characters.
	char m_vText[4097]{};
	// 原文超长，文本里已经标了截断。
	// The input exceeded the limit and the text contains a truncation marker.
	bool m_bTruncated = false;
};

// 按配置启用本地文件或远程日志客户端。
// Enable local file output or the remote logging client according to configuration.
int32_t Init();
// logd 用此入口接收整行日志。摘掉回调后，有已初始化的远程客户端就恢复远发，否则只打 stdout。
// logd receives complete lines here. Removing the callback restores remote output if initialized, otherwise output goes only to stdout.
typedef int32_t (*LocalSink)(LOG_LEVEL iLevel, const char* pText, size_t iLength);
void InitLocal(LocalSink fnSink);
// 日志宏在一次调用内拼完整行，Log 只在表达式结束后读取缓冲。
// The logging macro builds a complete line in one call. Log reads the buffer only after the expression finishes.
class LogStream
{
	std::ostringstream m_stBuffer;

  public:
	template <typename T>
	LogStream& operator<<(T&& stValue)
	{
		if constexpr (std::is_same_v<std::remove_cvref_t<T>, std::ostringstream>)
		{
			m_stBuffer << stValue.view();
		}
		else
		{
			m_stBuffer << std::forward<T>(stValue);
		}
		return *this;
	}
	LogStream& operator<<(std::ostream& (*fnManipulator)(std::ostream&))
	{
		fnManipulator(m_stBuffer);
		return *this;
	}
	const std::ostringstream& Buffer() const noexcept
	{
		return m_stBuffer;
	}
};
bool IsEnabled(LOG_LEVEL iLevel) noexcept;
int32_t Log(LOG_LEVEL iLevel, const LogStream& stStream);
// 低于 min_level 时直接返回 OI_OK。文件模式成功表示已入队，队列满返回 OI_ERR_BUSY。
// Return OI_OK below min_level. In file mode OI_OK means queued and OI_ERR_BUSY means the queue is full.
int32_t Log(LOG_LEVEL iLevel, const char* pFormat, ...) __attribute__((format(printf, 2, 3)));
}
}

#define LOG_WRAPPER(lv, ...) ::OI::Log::Log(lv, __VA_ARGS__)
#define OI_LOG_LINE(lv, expr) (::OI::Log::IsEnabled(lv) ? ::OI::Log::Log(lv, ::OI::Log::LogStream{} << expr) : OI_OK)
#define OI_LOG_FIRST(name, ...) name
#if defined(_MSC_VER) && defined(_MSVC_TRADITIONAL) && _MSVC_TRADITIONAL
// 传统 MSVC 不支持 __VA_OPT__。只取首个格式化实参判空，其余实参原样传给 Log。
// Traditional MSVC lacks __VA_OPT__. Test only the first format argument for emptiness and pass the rest unchanged to Log.
#define OI_LOG_THIRD(a, b, name, ...) name
#define OI_LOG_PICK(args) OI_LOG_THIRD args
#define OI_LOG_CHOICES(...) (unused, ##__VA_ARGS__, LOG_WRAPPER, OI_LOG_LINE)
#define OI_LOG_HAS_VALUE(value) OI_LOG_PICK(OI_LOG_CHOICES(value))
#define OI_LOG_SELECT(lv, first, ...) OI_LOG_HAS_VALUE(OI_LOG_FIRST(__VA_ARGS__, ))
#else
#define OI_LOG_SELECT(lv, first, ...) OI_LOG_FIRST(__VA_OPT__(LOG_WRAPPER, ) OI_LOG_LINE)
#endif
#define OI_LOG_DISPATCH(args) OI_LOG_SELECT args args
#define LOG_TRACE(...) OI_LOG_DISPATCH((LOG_LEVEL::LOG_TRACE, __VA_ARGS__))
#define LOG_DEBUG(...) OI_LOG_DISPATCH((LOG_LEVEL::LOG_DEBUG, __VA_ARGS__))
#define LOG_INFO(...) OI_LOG_DISPATCH((LOG_LEVEL::LOG_INFO, __VA_ARGS__))
#define LOG_WARNING(...) OI_LOG_DISPATCH((LOG_LEVEL::LOG_WARNING, __VA_ARGS__))
#define LOG_ERROR(...) OI_LOG_DISPATCH((LOG_LEVEL::LOG_ERROR, __VA_ARGS__))
