#include "oi_db_query.h"
#include <iterator>

namespace OI::Db
{
QueryPlan::QueryPlan(std::string sTable)
    : m_sTable(std::move(sTable)), m_bValid(ValidTableName(m_sTable))
{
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
	if (!m_bValid || sColumns.empty())
	{
		return {};
	}
	BoundSql stSql;
	std::string sSource = QuoteName(m_sTable);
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
	if (!m_bValid || !m_vPages.empty() || stStep.stFilter.sSql.empty() || stStep.Paged() || !stStep.sOrder.empty())
	{
		return {};
	}
	BoundSql stSql;
	if (pAssignments)
	{
		stSql.sSql = "UPDATE " + QuoteName(m_sTable) + " SET " + pAssignments->sAssignments;
		stSql.vParameters = pAssignments->vParameters;
	}
	else
	{
		stSql.sSql = "DELETE FROM " + QuoteName(m_sTable);
	}
	stSql.sSql += " WHERE " + stStep.stFilter.sSql;
	const auto& vValues = stStep.stFilter.vParameters;
	stSql.vParameters.insert(stSql.vParameters.end(), vValues.begin(), vValues.end());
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
