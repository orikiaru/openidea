#include "test_json.h"
#include "hold_test.h"
#include "oi_rpc_coro.h"
#include "oi_http.h"
#include "oi_http_json.h"
#include "oi_db_json.h"
#include <stdexcept>
#include "oi_log_client.h"
#include "oi_log.h"
#include "oi_registry.h"
#if defined(__GLIBC__)
#include <malloc.h>
#endif
#include "oi_rpcdata_jsonall.h"
#include "oi_rpcdata_jsonbatch.h"
#include <limits>
#include "oi_config.h"
#include "oi_rpcdata_allechoreq.h"
#include "oi_rpcdata_allechores.h"
#include "oi_rpcdata_holdreq.h"
#include "oi_rpcdata_holdres.h"
#include "ipcclient.h"
#include "rpc_ids.h"
#include "oi_redis.h"
#include "oi_poll.h"
#include "oi_net_session.h"
#include "oi_timer_manager.h"
#include <uv.h>
#include "test_board.h"
#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <fstream>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <thread>
#include <vector>

// Run with the existing Test.hold switch in both thread modes.
template <typename T>
int TestJson::CheckJsonInteger()
{
	int iBad = 0;
	T stValue{};
	const Json::Value stMinimum = std::is_signed_v<T>
	                                  ? Json::Value(static_cast<Json::Int64>((std::numeric_limits<T>::min)()))
	                                  : Json::Value(Json::UInt64(0));
	const Json::Value stMaximum(static_cast<Json::UInt64>((std::numeric_limits<T>::max)()));
	if (!OI::Rpc::FromJsonValue(stMinimum, stValue) || stValue != (std::numeric_limits<T>::min)())
	{
		++iBad;
	}
	if (!OI::Rpc::FromJsonValue(stMaximum, stValue) || stValue != (std::numeric_limits<T>::max)())
	{
		++iBad;
	}
	std::vector<Json::Value> vInvalid{Json::Value(1.0), Json::Value(true), Json::Value("1"), Json::Value()};
	if constexpr (std::is_signed_v<T>)
	{
		vInvalid.emplace_back(static_cast<Json::UInt64>((std::numeric_limits<T>::max)()) + 1);
		if constexpr (sizeof(T) < sizeof(int64_t))
		{
			vInvalid.emplace_back(static_cast<Json::Int64>((std::numeric_limits<T>::min)()) - 1);
		}
	}
	else
	{
		vInvalid.emplace_back(-1);
		if constexpr (sizeof(T) < sizeof(uint64_t))
		{
			vInvalid.emplace_back(static_cast<Json::UInt64>((std::numeric_limits<T>::max)()) + 1);
		}
	}
	for (const auto& stInput : vInvalid)
	{
		stValue = 7;
		if (OI::Rpc::FromJsonValue(stInput, stValue) || stValue != 7)
		{
			++iBad;
		}
	}
	return iBad;
}

int TestJson::CheckJsonOptions()
{
	int iBad = 0;
	OI::RpcData::JsonBatch stBatch;
	stBatch.vItems.resize(1);
	Json::Value stOutput;
	stBatch.ToJson(stOutput);
	const auto& stEmpty = stOutput["items"][0];
	if (stEmpty.size() != 3 || stEmpty["required"] != "" || stEmpty["enabled"] != false || stEmpty["count"] != 0)
	{
		++iBad;
	}
	const std::string sFull = R"({"items":[{"enabled":true,"count":3,"text":"x","ids":[0],"flags":{"a":false},"active":true,"score":1.5,"delta":-1}]})";
	if (!stBatch.FromJson(sFull))
	{
		return iBad + 1;
	}
	stBatch.ToJson(stOutput);
	const auto& stFull = stOutput["items"][0];
	if (stFull.size() != 9 || stFull["text"] != "x" || stFull["ids"][0] != 0 || stFull["flags"]["a"] != false ||
	    stFull["active"] != true || stFull["score"] != 1.5 || stFull["delta"] != -1)
	{
		++iBad;
	}
	const std::string sBefore = stBatch.ToJson();
	const std::vector<std::string> vInvalid{
	    R"({})",
	    R"({"items":[{"count":0}]})",
	    R"({"items":[{"enabled":false,"count":0},{"enabled":true}]})",
	    R"({"items":[{"enabled":false,"count":null}]})",
	    R"({"items":[{"enabled":0,"count":0}]})"};
	for (const auto& sInput : vInvalid)
	{
		if (stBatch.FromJson(sInput) || stBatch.ToJson() != sBefore)
		{
			++iBad;
		}
	}
	const std::string sExplicit = R"({"items":[{"enabled":false,"count":0,"text":"","ids":[],"flags":{},"active":false,"score":0,"delta":0}]})";
	if (!stBatch.FromJson(sExplicit) || stBatch.vItems.size() != 1 || stBatch.vItems.front().bEnabled || stBatch.vItems.front().iCount != 0)
	{
		++iBad;
	}
	stBatch.ToJson(stOutput);
	if (stOutput["items"][0].size() != 3)
	{
		++iBad;
	}
	return iBad;
}

int TestJson::CheckJsonDecoding()
{
	int iBad = CheckJsonInteger<int8_t>() + CheckJsonInteger<uint8_t>() + CheckJsonInteger<int16_t>() + CheckJsonInteger<uint16_t>() + CheckJsonInteger<int32_t>() + CheckJsonInteger<uint32_t>() + CheckJsonInteger<int64_t>() + CheckJsonInteger<uint64_t>();
	Json::Value stInput(Json::objectValue);
	stInput[std::string(40, '0') + "1"] = 1;
	std::map<int32_t, int32_t> mSigned;
	if (!OI::Rpc::FromJsonValue(stInput, mSigned) || mSigned != std::map<int32_t, int32_t>{{1, 1}})
	{
		++iBad;
	}
	const std::vector<std::string> vInvalidKeys{"", "2147483648", "-2147483649", "1x", " 1", "+1", std::string("1\0x", 3)};
	for (const auto& sKey : vInvalidKeys)
	{
		stInput = Json::Value(Json::objectValue);
		stInput[sKey] = 2;
		if (OI::Rpc::FromJsonValue(stInput, mSigned) || mSigned != std::map<int32_t, int32_t>{{1, 1}})
		{
			++iBad;
		}
	}
	stInput = Json::Value(Json::objectValue);
	stInput["1"] = 1;
	stInput["01"] = 2;
	if (OI::Rpc::FromJsonValue(stInput, mSigned) || mSigned != std::map<int32_t, int32_t>{{1, 1}})
	{
		++iBad;
	}
	float fValue = 7.0f;
	OI::Http::Message stMessage;
	stMessage.sContentType = "application/json";
	stMessage.sBody = "1e100";
	if (stMessage.GetJson(fValue) != OI_ERR_DECODE || fValue != 7.0f)
	{
		++iBad;
	}
	const std::vector<std::string> vOriginal{std::string("hello\0world", 11), "\xe4\xb8\xad"};
	const auto stParameter = OI::Db::EncodeDbJson(vOriginal);
	std::vector<std::string> vDecoded;
	if (!stParameter.is_text() || !OI::Db::DecodeDbJson(stParameter.sBytes, vDecoded) || vDecoded != vOriginal)
	{
		++iBad;
	}
	bool bInvalidRejected = false;
	try
	{
		(void)OI::Db::EncodeDbJson(std::vector<std::string>{std::string("\xff", 1)});
	}
	catch (const std::invalid_argument&)
	{
		bInvalidRejected = true;
	}
	if (!bInvalidRejected)
	{
		++iBad;
	}
	std::map<uint64_t, int32_t> mUnsigned{{3, 7}};
	for (const auto& sKey : std::vector<std::string>{"-1", "18446744073709551616", "1x"})
	{
		stInput = Json::Value(Json::objectValue);
		stInput[sKey] = 2;
		if (OI::Rpc::FromJsonValue(stInput, mUnsigned) || mUnsigned != std::map<uint64_t, int32_t>{{3, 7}})
		{
			++iBad;
		}
	}
	stInput = Json::Value(Json::objectValue);
	stInput["1"] = 1;
	stInput["01"] = 2;
	if (OI::Rpc::FromJsonValue(stInput, mUnsigned) || mUnsigned != std::map<uint64_t, int32_t>{{3, 7}})
	{
		++iBad;
	}
	stInput = Json::Value(Json::objectValue);
	stInput["18446744073709551615"] = 2;
	if (!OI::Rpc::FromJsonValue(stInput, mUnsigned) || mUnsigned.count(UINT64_MAX) != 1)
	{
		++iBad;
	}
	std::vector<int8_t> vValues{7};
	Json::Value stArray(Json::arrayValue);
	stArray.append(1);
	stArray.append(128);
	if (OI::Rpc::FromJsonValue(stArray, vValues) || vValues != std::vector<int8_t>{7})
	{
		++iBad;
	}
	std::map<std::string, int8_t> mValues{{"old", 7}};
	stInput = Json::Value(Json::objectValue);
	stInput["a"] = 1;
	stInput["b"] = 128;
	if (OI::Rpc::FromJsonValue(stInput, mValues) || mValues != std::map<std::string, int8_t>{{"old", 7}})
	{
		++iBad;
	}
	OI::RpcData::JsonAll stOriginal;
	stOriginal.iInt8 = 7;
	stOriginal.sMessage = "unchanged";
	stOriginal.vNumbers = {3, 4};
	const std::string sBefore = stOriginal.ToJson();
	stInput = Json::Value(Json::objectValue);
	stInput["c"] = 1;
	stInput["u8"] = 256;
	if (stOriginal.FromJson(stInput) || stOriginal.ToJson() != sBefore)
	{
		++iBad;
	}
	stInput = Json::Value(Json::objectValue);
	stInput["c"] = 2;
	if (!stOriginal.FromJson(stInput) || stOriginal.iInt8 != 2 || stOriginal.sMessage != "unchanged" || stOriginal.vNumbers != std::vector<int32_t>{3, 4})
	{
		++iBad;
	}
	iBad += CheckJsonOptions();
	LOG_TRACE("hold json validation bad=%d", iBad);
	return iBad;
}

// 各宽度整数的 JSON 上下界。非法键、越界元素和坏对象解码失败，并且不改已有值。出现的字段才更新。
int TestJson::Run()
{
	return CheckJsonDecoding();
}
