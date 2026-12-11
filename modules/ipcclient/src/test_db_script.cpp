#include "test_db_script.h"
#ifdef OI_ENABLE_MYSQL
#include "oi_mysql_native.h"
#include "oi_errno.h"
#include "json/json.h"
#include <bit>
#include <stdexcept>

namespace
{
using namespace OI::Db;

class ScriptConnection final : public Connection
{
	std::unique_ptr<Connection> m_pConnection;
	OI::Mysql::NativeConnection& m_stNative;
	std::shared_ptr<TestDbScript> m_pTrace;
	bool m_bReplay;

	// JSON 字符串不能直接存无效 UTF-8；null、空串、任意字节必须可区分。
	static std::string Hex(std::string_view sBytes)
	{
		constexpr char vHex[] = "0123456789abcdef";
		std::string sValue;
		sValue.reserve(sBytes.size() * 2);
		for (unsigned char iByte : sBytes)
		{
			sValue += vHex[iByte >> 4];
			sValue += vHex[iByte & 15];
		}
		return sValue;
	}

	static Json::Value Parameters(const std::vector<Parameter>& vParameters)
	{
		Json::Value stParameters(Json::arrayValue);
		for (const auto& stParam : vParameters)
		{
			Json::Value stEntry(Json::arrayValue);
			stEntry.append(static_cast<int>(stParam.iType));
			switch (stParam.iType)
			{
			case ParameterType::Null:
				stEntry.append(Json::nullValue);
				break;
			case ParameterType::Boolean:
			case ParameterType::Signed:
				stEntry.append(Json::Int64(stParam.iSigned));
				break;
			case ParameterType::Unsigned:
				stEntry.append(Json::UInt64(stParam.iUnsigned));
				break;
			case ParameterType::Real:
				stEntry.append(Json::UInt64(std::bit_cast<uint64_t>(stParam.dReal)));
				break;
			case ParameterType::Text:
			case ParameterType::Binary:
				stEntry.append(Hex(stParam.sBytes));
				break;
			}
			stParameters.append(std::move(stEntry));
		}
		return stParameters;
	}
	static Json::Value Rows(const Result& stResult)
	{
		Json::Value stRows(Json::arrayValue);
		for (const auto& stRow : stResult.vRows)
		{
			Json::Value stValues(Json::objectValue);
			for (const auto& [sName, stCell] : stRow.mCells)
			{
				if (!stCell)
				{
					stValues[sName] = Json::nullValue;
					continue;
				}
				stValues[sName] = Hex(*stCell);
			}
			stRows.append(std::move(stValues));
		}
		return stRows;
	}

	static std::string WriteTable(std::string_view sSql)
	{
		for (std::string_view sPrefix : {"INSERT INTO ", "UPDATE ", "DELETE FROM "})
		{
			if (sSql.starts_with(sPrefix))
			{
				sSql.remove_prefix(sPrefix.size());
				const auto iEnd = sSql.find_first_of(" (");
				return std::string(sSql.substr(0, iEnd));
			}
		}
		return {};
	}

	int32_t Replay(const BoundSql& stSql, const std::string& sScript, Result& stResult, Error& stError)
	{
		const bool bRead = stSql.sSql.starts_with("SELECT ") || stSql.sSql.starts_with("EXPLAIN ");
		size_t iBegin = 0;
		bool bExecuted = false;
		while (iBegin < sScript.size())
		{
			const auto iEnd = sScript.find(";\n", iBegin);
			if (iEnd == std::string::npos)
			{
				throw std::runtime_error("incomplete exported MySQL statement");
			}
			const std::string_view sCommand(sScript.data() + iBegin, iEnd - iBegin);
			iBegin = iEnd + 2;
			int32_t iCode = OI_OK;
			if (sCommand.starts_with("EXECUTE "))
			{
				if (bExecuted)
				{
					throw std::runtime_error("duplicate exported EXECUTE");
				}
				bExecuted = true;
				if (bRead)
				{
					// 过程体就是基准记录中原样导出的 EXECUTE 行。CALL 使用二进制结果协议，
					// 避免文本客户端显示 FLOAT 时舍入，掩盖低位差异。
					const BoundSql stCall{"CALL oi_replay_" + std::to_string(stSql.vParameters.size()) + "()", {}};
					iCode = m_stNative.ReadProcedure(stCall, stResult, stError);
				}
				else
				{
					iCode = m_stNative.ExecuteText(sCommand, stResult, stError);
				}
			}
			else
			{
				iCode = m_pConnection->ExecuteControl(sCommand, stError);
			}
			if (iCode != OI_OK)
			{
				if (stError.sStage == "control")
				{
					stError.sStage = sCommand.starts_with("PREPARE ") ? "prepare" : "execute";
				}
				return iCode;
			}
		}
		if (!bExecuted)
		{
			throw std::runtime_error("missing exported EXECUTE");
		}
		return OI_OK;
	}

  public:
	ScriptConnection(std::unique_ptr<Connection> pConnection, std::shared_ptr<TestDbScript> pTrace, bool bReplay)
	    : m_pConnection(std::move(pConnection)), m_stNative(dynamic_cast<OI::Mysql::NativeConnection&>(*m_pConnection)), m_pTrace(std::move(pTrace)), m_bReplay(bReplay)
	{
	}
	bool Healthy() const override
	{
		return m_pConnection->Healthy();
	}
	bool Reset(Error& stError) override
	{
		return m_pConnection->Reset(stError);
	}
	int32_t ExecuteControl(std::string_view sSql, Error& stError) override
	{
		return m_pConnection->ExecuteControl(sSql, stError);
	}
	int32_t Execute(const BoundSql& stSql, Result& stResult, Error& stError) override
	{
		const auto sScript = stSql.ToMySqlScript();
		if (sScript.empty())
		{
			throw std::runtime_error("test statement could not be exported");
		}
		int32_t iCode;
		if (m_bReplay)
		{
			iCode = Replay(stSql, sScript, stResult, stError);
		}
		else
		{
			iCode = m_pConnection->Execute(stSql, stResult, stError);
		}
		Json::Value stRecord(Json::objectValue);
		stRecord["sql"] = stSql.sSql;
		stRecord["script"] = sScript;
		stRecord["parameters"] = Parameters(stSql.vParameters);
		stRecord["code"] = iCode;
		if (iCode != OI_OK)
		{
			stRecord["stage"] = stError.sStage;
			stRecord["native"] = stError.iNativeCode;
		}
		else
		{
			stRecord["rows"] = Rows(stResult);
			const auto sTable = WriteTable(stSql.sSql);
			if (!sTable.empty())
			{
				stRecord["affected"] = Json::UInt64(stResult.iAffected);
				stRecord["insert_id"] = Json::UInt64(stResult.iInsertId);
				Result stImage;
				Error stImageError;
				if (m_stNative.ReadTableImage({"SELECT * FROM " + sTable, {}}, stImage, stImageError) != OI_OK)
				{
					throw std::runtime_error("cannot read table image after write");
				}
				stRecord["table"] = Rows(stImage);
			}
		}
		Json::StreamWriterBuilder stWriter;
		stWriter["indentation"] = "";
		m_pTrace->Append(Json::writeString(stWriter, stRecord));
		return iCode;
	}
};

class ScriptDriver final : public Driver
{
	std::shared_ptr<Driver> m_pDriver;
	std::shared_ptr<TestDbScript> m_pTrace;
	bool m_bReplay;

  public:
	ScriptDriver(std::shared_ptr<Driver> pDriver, std::shared_ptr<TestDbScript> pTrace, bool bReplay)
	    : m_pDriver(std::move(pDriver)), m_pTrace(std::move(pTrace)), m_bReplay(bReplay)
	{
	}
	std::unique_ptr<Connection> Connect(Error& stError) override
	{
		auto pConnection = m_pDriver->Connect(stError);
		if (!pConnection)
		{
			return {};
		}
		return std::make_unique<ScriptConnection>(std::move(pConnection), m_pTrace, m_bReplay);
	}
};
}

TestDbScript::TestDbScript(const char* pPath)
    : m_stFile(pPath, std::ios::binary)
{
	m_stFile.exceptions(std::ios::badbit | std::ios::failbit);
}
void TestDbScript::Append(const std::string& sRecord)
{
	OI::Thread::NativeMutexGuard stGuard(m_stMutex);
	m_stFile << sRecord << '\n';
	m_stFile.flush();
}
std::shared_ptr<OI::Db::Driver> TestDbScript::Driver(const OI::Mysql::Config& stConfig, const std::shared_ptr<TestDbScript>& pTrace, bool bReplay)
{
	auto pDriver = OI::Mysql::MakeDriver(stConfig);
	if (!pTrace)
	{
		return pDriver;
	}
	return std::make_shared<ScriptDriver>(std::move(pDriver), pTrace, bReplay);
}
#endif
