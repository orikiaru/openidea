#include "oi_log.h"
#include <atomic>
#include <stdarg.h>
#include <stdio.h>
#include <string>
#include "oi_log_client.h"
#include "oi_log_output.h"
#include "oi_base.h"
#include "oi_errno.h"
namespace OI
{
namespace Log
{
DiagnosticText::DiagnosticText(std::string_view sText) noexcept
{
	constexpr char vHex[] = "0123456789abcdef";
	size_t iUsed = 0;
	for (const auto& iCharacter : sText)
	{
		const auto iByte = static_cast<unsigned char>(iCharacter);
		const bool bEscape = iByte < 32 || iByte == 127 || iByte == '\\';
		const size_t iNeeded = bEscape ? 4 : 1;
		if (iUsed + iNeeded >= sizeof(m_vText))
		{
			m_bTruncated = true;
			break;
		}
		if (bEscape)
		{
			m_vText[iUsed++] = '\\';
			m_vText[iUsed++] = 'x';
			m_vText[iUsed++] = vHex[iByte >> 4];
			m_vText[iUsed++] = vHex[iByte & 15];
		}
		else
		{
			m_vText[iUsed++] = iCharacter;
		}
	}
	m_vText[iUsed] = 0;
}

// 多线程模式下 poll 已在模块初始化前启动，连接回调也会写日志。
static std::atomic<bool> bClientReady{false};
static std::atomic<LocalSink> fnLocalSink{nullptr};

int32_t Init()
{
	auto& stOutput = LogOutput::GetInstance();
	const int32_t iConfig = stOutput.Configure();
	if (iConfig != OI_OK || stOutput.IsLocal())
	{
		return iConfig;
	}
	const int32_t iReturnCode = LogClient::GetInstance().Init();
	if (iReturnCode != OI_OK)
	{
		return iReturnCode;
	}
	LogClient::GetInstance().StartClient();
	bClientReady = true;
	return OI_OK;
}

void InitLocal(LocalSink fnSink)
{
	fnLocalSink = fnSink;
}

static int32_t WriteLine(LOG_LEVEL iLevel, Base::Bytes& stLine)
{
	stLine.Append("\n", 1);
	auto& stOutput = LogOutput::GetInstance();
	if (stOutput.IsLocal())
	{
		return stOutput.Append(iLevel, std::move(stLine));
	}
	fwrite(stLine.Data(), 1, stLine.Size(), stdout);
	if (const LocalSink fnSink = fnLocalSink)
	{
		return fnSink(iLevel, stLine.Data(), stLine.Size());
	}
	if (bClientReady)
	{
		return LogClient::GetInstance().SendLog(iLevel, stLine.Data(), stLine.Size());
	}
	return OI_ERR_CONNECT;
}

bool IsEnabled(LOG_LEVEL iLevel) noexcept
{
	return LogOutput::GetInstance().Enabled(iLevel);
}

int32_t Log(LOG_LEVEL iLevel, const LogStream& stStream)
{
	if (iLevel < LOG_DEBUG || iLevel >= LOG_LEVEL_COUNT)
	{
		return OI_ERR_INVALID_ARGUMENT;
	}
	const auto& stOutput = LogOutput::GetInstance();
	if (!stOutput.Enabled(iLevel))
	{
		return OI_OK;
	}
	if (stStream.Buffer().fail())
	{
		return OI_ERR_ENCODE;
	}
	auto sText = stStream.Buffer().view();
	if (sText.ends_with('\n'))
	{
		sText.remove_suffix(1);
	}
	const auto& sTitle = stOutput.Title();
	Base::Bytes stLine;
	stLine.Reserve(sTitle.size() + sText.size() + 1);
	stLine.Append(sTitle.data(), sTitle.size());
	stLine.Append(sText.data(), sText.size());
	return WriteLine(iLevel, stLine);
}

int32_t Log(LOG_LEVEL iLevel, const char* pFormat, ...)
{
	auto& stOutput = LogOutput::GetInstance();
	if (iLevel < LOG_DEBUG || iLevel >= LOG_LEVEL_COUNT)
	{
		return OI_ERR_INVALID_ARGUMENT;
	}
	if (!stOutput.Enabled(iLevel))
	{
		return OI_OK;
	}
	// 先格式化到栈上，放得下就只格式化一次；放不下再按实际长度格式化进 tmp。
	char vStack[2048];
	va_list vVl;
	va_start(vVl, pFormat);
	va_list vAgain;
	va_copy(vAgain, vVl);
	int iNeed = vsnprintf(vStack, sizeof(vStack), pFormat, vVl);
	va_end(vVl);
	if (iNeed < 0)
	{
		va_end(vAgain);
		return OI_ERR_ENCODE;
	}
	::OI::Base::Bytes stTmp;
	const auto& sTitle = stOutput.Title();
	stTmp.Reserve(sTitle.length() + (size_t)iNeed + 2);
	stTmp.Append(sTitle.c_str(), sTitle.length());
	if ((size_t)iNeed < sizeof(vStack))
	{
		stTmp.Append(vStack, (size_t)iNeed);
	}
	else
	{
		vsnprintf(stTmp.End(), (size_t)iNeed + 1, pFormat, vAgain);
		stTmp.Commit((size_t)iNeed);
	}
	va_end(vAgain);
	return WriteLine(iLevel, stTmp);
}
}
}
