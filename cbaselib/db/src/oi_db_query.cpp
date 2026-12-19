#include "oi_db_query.h"
#include "oi_json_wire.h"
#include <charconv>
#include <cmath>
#include <iterator>
#include <limits>

namespace OI::Db
{
std::string BoundSql::MySqlLiteral(std::string_view sBytes, bool bBinary)
{
	const bool bReadable = !bBinary && std::all_of(sBytes.begin(), sBytes.end(), [](unsigned char iByte)
	{
		return iByte >= 32 && iByte < 127 && iByte != '\\';
	});
	if (bReadable)
	{
		std::string sLiteral = "_utf8mb4'";
		for (const char iByte : sBytes)
		{
			sLiteral += iByte;
			if (iByte == '\'')
			{
				sLiteral += '\'';
			}
		}
		return sLiteral + "'";
	}
	constexpr char vHex[] = "0123456789ABCDEF";
	std::string sLiteral = bBinary ? "X'" : "CONVERT(X'";
	for (const unsigned char iByte : sBytes)
	{
		sLiteral += vHex[iByte >> 4];
		sLiteral += vHex[iByte & 15];
	}
	sLiteral += bBinary ? "'" : "' USING utf8mb4)";
	return sLiteral;
}

std::string BoundSql::ToMySqlScript() const
{
	if (sSql.empty() || !Rpc::ValidJsonUtf8(sSql))
	{
		return {};
	}
	std::string sScript = "SET @oi_sql = " + MySqlLiteral(sSql, false) + ";\nPREPARE oi_check FROM @oi_sql;\n";
	std::string sUsing;
	for (size_t iIndex = 0; iIndex < vParameters.size(); ++iIndex)
	{
		const auto& stValue = vParameters[iIndex];
		const auto sName = "@oi_p" + std::to_string(iIndex);
		std::string sValue;
		switch (stValue.iType)
		{
		case ParameterType::Null:
			sValue = "NULL";
			break;
		case ParameterType::Boolean:
		case ParameterType::Signed:
			sValue = "CAST(" + std::to_string(stValue.iSigned) + " AS SIGNED)";
			break;
		case ParameterType::Unsigned:
			sValue = "CAST(" + std::to_string(stValue.iUnsigned) + " AS UNSIGNED)";
			break;
		case ParameterType::Real:
		{
			if (!std::isfinite(stValue.dReal))
			{
				return {};
			}
			char vBuffer[64];
			const auto stNumber = std::to_chars(vBuffer, vBuffer + sizeof(vBuffer), stValue.dReal, std::chars_format::scientific, std::numeric_limits<double>::max_digits10);
			if (stNumber.ec != std::errc{})
			{
				return {};
			}
			sValue.assign(vBuffer, stNumber.ptr);
			break;
		}
		case ParameterType::Text:
			sValue = MySqlLiteral(stValue.sBytes, !Rpc::ValidJsonUtf8(stValue.sBytes));
			break;
		case ParameterType::Binary:
			sValue = MySqlLiteral(stValue.sBytes, true);
			break;
		default:
			return {};
		}
		sScript += "SET " + sName + " = " + sValue + ";\n";
		sUsing += iIndex == 0 ? " USING " : ", ";
		sUsing += sName;
	}
	return sScript + "EXECUTE oi_check" + sUsing + ";\nDEALLOCATE PREPARE oi_check;\n";
}

QueryPlan::QueryPlan(std::string sTable)
    : m_bValid(ValidTableName(sTable))
{
	if (m_bValid)
	{
		m_sQuotedTable = QuoteName(sTable);
	}
}

QueryPlan::QueryPlan(const std::string& sDatabase, const std::string& sTable)
    : m_bValid(ValidTableName(sDatabase) && ValidTableName(sTable))
{
	if (m_bValid)
	{
		m_sQuotedTable = QuoteName(sDatabase) + "." + QuoteName(sTable);
	}
}

QueryPlan::Step& QueryPlan::AfterPage()
{
	if (m_stStep.Paged())
	{
		// LIMIT/OFFSET 之后的筛选或排序只能作用在已经切出的页上。
		Step stOuter;
		stOuter.sOrder = m_stStep.sOrder;
		m_vPages.push_back(std::move(m_stStep));
		m_stStep = std::move(stOuter);
	}
	return m_stStep;
}

void QueryPlan::Filter(std::string sCondition, std::vector<Parameter> vParameters)
{
	if (sCondition.empty())
	{
		m_bValid = false;
		return;
	}
	auto& stFilter = AfterPage().stFilter;
	if (!stFilter.sSql.empty())
	{
		stFilter.sSql += " AND ";
	}
	stFilter.sSql += sCondition;
	stFilter.vParameters.insert(stFilter.vParameters.end(), std::make_move_iterator(vParameters.begin()), std::make_move_iterator(vParameters.end()));
}

void QueryPlan::Sort(const char* pColumn, bool bDescending, bool bAppend)
{
	if (!pColumn || (bAppend && m_stStep.sOrder.empty()))
	{
		m_bValid = false;
		return;
	}
	auto& sOrder = AfterPage().sOrder;
	if (bAppend)
	{
		sOrder += ",";
	}
	else
	{
		sOrder.clear();
	}
	sOrder += QuoteName(pColumn);
	if (bDescending)
	{
		sOrder += " DESC";
	}
}

void QueryPlan::Limit(int32_t iCount)
{
	const uint64_t iLimit = static_cast<uint64_t>((std::max)(0, iCount));
	auto& stLimit = m_stStep.stLimit;
	if (!stLimit || iLimit < *stLimit)
	{
		stLimit = iLimit;
	}
}

void QueryPlan::Offset(int32_t iCount)
{
	if (iCount <= 0)
	{
		return;
	}
	auto& stStep = m_stStep;
	uint64_t iSkip = static_cast<uint64_t>(iCount);
	if (stStep.stLimit)
	{
		iSkip = (std::min)(iSkip, *stStep.stLimit);
		*stStep.stLimit -= iSkip;
	}
	if (iSkip > UINT64_MAX - stStep.iOffset)
	{
		stStep.stLimit = 0;
		return;
	}
	stStep.iOffset += iSkip;
}

BoundSql QueryPlan::ReadSql(const std::string& sColumns, bool bOrdered) const
{
	// A lock on a derived table does not protect its underlying rows.
	if (!m_bValid || (m_bForUpdate && (!bOrdered || !m_vPages.empty() || sColumns == "*")))
	{
		return {};
	}
	auto stSql = ReadFrom(sColumns, {m_sQuotedTable, {}}, bOrdered);
	if (m_bForUpdate && !stSql.sSql.empty())
	{
		stSql.sSql += " FOR UPDATE";
	}
	return stSql;
}

BoundSql QueryPlan::ReadFrom(const std::string& sColumns, BoundSql stSource, bool bOrdered) const
{
	if (!m_bValid || sColumns.empty())
	{
		return {};
	}
	BoundSql stSql;
	stSql.vParameters = std::move(stSource.vParameters);
	std::string sSource = std::move(stSource.sSql);
	for (size_t iIndex = 0; iIndex <= m_vPages.size(); ++iIndex)
	{
		const bool bLast = iIndex == m_vPages.size();
		const auto& stStep = bLast ? m_stStep : m_vPages[iIndex];
		stSql.sSql = "SELECT " + (bLast ? sColumns : "*") + " FROM " + sSource;
		if (!stStep.stFilter.sSql.empty())
		{
			stSql.sSql += " WHERE " + stStep.stFilter.sSql;
			const auto& vValues = stStep.stFilter.vParameters;
			stSql.vParameters.insert(stSql.vParameters.end(), vValues.begin(), vValues.end());
		}
		if (!stStep.sOrder.empty() && (!bLast || bOrdered))
		{
			stSql.sSql += " ORDER BY " + stStep.sOrder;
		}
		if (stStep.Paged())
		{
			stSql.sSql += " LIMIT ?";
			stSql.vParameters.emplace_back(stStep.stLimit.value_or(UINT64_MAX));
			if (stStep.iOffset != 0)
			{
				stSql.sSql += " OFFSET ?";
				stSql.vParameters.emplace_back(stStep.iOffset);
			}
		}
		if (!bLast)
		{
			sSource = "(" + stSql.sSql + ") AS oi_page";
		}
	}
	return stSql;
}

BoundSql QueryPlan::WriteSql(const Picked* pAssignments) const
{
	const auto& stStep = m_stStep;
	if (!m_bValid || m_bForUpdate || !m_vPages.empty() || stStep.stFilter.sSql.empty() || stStep.Paged() || !stStep.sOrder.empty())
	{
		return {};
	}
	BoundSql stSql;
	if (pAssignments)
	{
		stSql.sSql = "UPDATE " + m_sQuotedTable + " SET " + pAssignments->sAssignments;
		stSql.vParameters = pAssignments->vParameters;
	}
	else
	{
		stSql.sSql = "DELETE FROM " + m_sQuotedTable;
	}
	stSql.sSql += " WHERE " + stStep.stFilter.sSql;
	const auto& vValues = stStep.stFilter.vParameters;
	stSql.vParameters.insert(stSql.vParameters.end(), vValues.begin(), vValues.end());
	return stSql;
}

BoundSql QueryPlan::CountSql(BoundSql stSql)
{
	if (!stSql.sSql.empty())
	{
		stSql.sSql = "SELECT COUNT(*) FROM (" + stSql.sSql + ") AS oi_count";
	}
	return stSql;
}

BoundSql QueryPlan::AnySql(BoundSql stSql)
{
	if (!stSql.sSql.empty())
	{
		stSql.sSql = "SELECT EXISTS(" + stSql.sSql + ") AS oi_found";
	}
	return stSql;
}

OI::Coro::TaskResult<int32_t> QueryPlan::Invalid(Error& stError)
{
	stError = {};
	stError.sStage = "build_statement";
	co_return OI_ERR_INVALID_ARGUMENT;
}

OI::Coro::TaskResult<int32_t> QueryPlan::Write(Client stClient, BoundSql stSql, uint64_t& iAffected, Error& stError)
{
	if (stSql.sSql.empty())
	{
		co_return co_await Invalid(stError);
	}
	Result stResult;
	const int32_t iCode = co_await stClient.Call(std::move(stSql.sSql), std::move(stSql.vParameters), stResult, stError);
	if (iCode == OI_OK)
	{
		iAffected = stResult.iAffected;
	}
	co_return iCode;
}
}
