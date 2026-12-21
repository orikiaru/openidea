#include "oi_db_select.h"

namespace OI::Db
{
namespace
{
bool SameAlias(const std::string& sLeft, const std::string& sRight)
{
	if (sLeft.size() != sRight.size())
	{
		return false;
	}
	auto fnLower = [](char iChar)
	{
		return iChar >= 'A' && iChar <= 'Z' ? iChar + ('a' - 'A') : iChar;
	};
	return std::equal(sLeft.begin(), sLeft.end(), sRight.begin(), [fnLower](char iLeft, char iRight)
	{
		return fnLower(iLeft) == fnLower(iRight);
	});
}
}

void SqlSelect::Part::Append(const Part& stOther)
{
	stSql.sSql += stOther.stSql.sSql;
	const auto& vParams = stOther.stSql.vParameters;
	stSql.vParameters.insert(stSql.vParameters.end(), vParams.begin(), vParams.end());
	vSources.insert(vSources.end(), stOther.vSources.begin(), stOther.vSources.end());
}

SqlSelect::Part SqlSelect::Wrap(const char* pPrefix, Part stValue, const char* pSuffix)
{
	if (!stValue.stSql.sSql.empty())
	{
		stValue.stSql.sSql = pPrefix + stValue.stSql.sSql + pSuffix;
	}
	return stValue;
}

SqlSelect::Part SqlSelect::Combine(const char* pPrefix, Part stLeft, const char* pSeparator, const Part& stRight, const char* pSuffix)
{
	if (stLeft.stSql.sSql.empty() || stRight.stSql.sSql.empty())
	{
		return {};
	}
	stLeft.stSql.sSql += pSeparator;
	stLeft.Append(stRight);
	return Wrap(pPrefix, std::move(stLeft), pSuffix);
}

SqlSelect::Source::Source(std::string sAlias, BoundSql stSql, std::type_index stType)
    : m_pAlias(std::make_shared<const std::string>(std::move(sAlias))), m_stSql(std::move(stSql)), m_stType(stType)
{
	if (m_stSql.sSql.empty() || !ValidTableName(*m_pAlias))
	{
		m_stSql = {};
		return;
	}
	m_stSql.sSql += " AS " + QuoteName(*m_pAlias);
}

SqlSelect::Part SqlSelect::Source::Reference(const char* pColumn) const
{
	if (!pColumn || m_stSql.sSql.empty())
	{
		return {};
	}
	return {{QuoteName(*m_pAlias) + "." + QuoteName(pColumn), {}}, {m_pAlias}};
}

SqlSelect::Expr<uint64_t> SqlSelect::Length(const Expr<std::string>& stValue)
{
	return Expr<uint64_t>(Wrap("LENGTH(", stValue.m_stPart, ")"));
}

SqlSelect::Expr<std::string> SqlSelect::Substr(const Expr<std::string>& stValue, int32_t iStart, uint32_t iLength)
{
	auto stPart = Combine("SUBSTR(", stValue.m_stPart, ",", Value(iStart).m_stPart, "");
	return Expr<std::string>(Combine("", std::move(stPart), ",", Value(iLength).m_stPart, ")"));
}

SqlSelect::Expr<uint64_t> SqlSelect::UnixTimestamp(const Expr<std::string>& stValue)
{
	// Prepared datetime parameters may yield decimal seconds even for whole seconds.
	return Expr<uint64_t>(Wrap("CAST(FLOOR(UNIX_TIMESTAMP(", stValue.m_stPart, ")) AS UNSIGNED)"));
}

SqlSelect::Expr<bool> SqlSelect::JsonValid(const Expr<std::string>& stValue)
{
	return Expr<bool>(Wrap("JSON_VALID(", stValue.m_stPart, ")"));
}

SqlSelect::Expr<std::string> SqlSelect::JsonExtract(const Expr<std::string>& stValue, std::string sPath)
{
	return Expr<std::string>(Combine("JSON_EXTRACT(", stValue.m_stPart, ",", Value(std::move(sPath)).m_stPart, ")"));
}

SqlSelect::Expr<std::string> SqlSelect::JsonUnquote(const Expr<std::string>& stValue)
{
	return Expr<std::string>(Wrap("JSON_UNQUOTE(", stValue.m_stPart, ")"));
}

SqlSelect::Expr<uint64_t> SqlSelect::Count()
{
	return Expr<uint64_t>(Part{{"COUNT(*)", {}}, {}});
}

SqlSelect::Expr<uint64_t> SqlSelect::CountIf(const Expr<bool>& stCondition)
{
	return Expr<uint64_t>(Wrap("COUNT(CASE WHEN ", stCondition.m_stPart, " THEN 1 END)"));
}

SqlSelect::SqlSelect(const Source& stFrom)
    : m_stFrom{stFrom.m_stSql, {}}, m_vLocal{stFrom.m_pAlias}, m_bValid(!stFrom.m_stSql.sSql.empty())
{
}

SqlSelect SqlSelect::AddJoin(const Source& stTable, const Expr<bool>& stOn, const char* pKind) const
{
	auto stNext = *this;
	if (!m_bValid || m_stLimit || stTable.m_stSql.sSql.empty() || stOn.m_stPart.stSql.sSql.empty())
	{
		stNext.m_bValid = false;
		return stNext;
	}
	for (const auto& pLocal : m_vLocal)
	{
		if (SameAlias(*pLocal, *stTable.m_pAlias))
		{
			stNext.m_bValid = false;
			return stNext;
		}
	}
	stNext.m_vLocal.push_back(stTable.m_pAlias);
	for (const auto& pRef : stOn.m_stPart.vSources)
	{
		if (std::find(stNext.m_vLocal.begin(), stNext.m_vLocal.end(), pRef) == stNext.m_vLocal.end())
		{
			stNext.m_bValid = false;
			return stNext;
		}
	}
	stNext.m_stFrom.stSql.sSql += pKind;
	stNext.m_stFrom.Append({stTable.m_stSql, {}});
	stNext.m_stFrom.stSql.sSql += " ON ";
	stNext.m_stFrom.Append(stOn.m_stPart);
	return stNext;
}

SqlSelect SqlSelect::Join(const Source& stTable, const Expr<bool>& stOn) const
{
	return AddJoin(stTable, stOn, " INNER JOIN ");
}

SqlSelect SqlSelect::LeftJoin(const Source& stTable, const Expr<bool>& stOn) const
{
	return AddJoin(stTable, stOn, " LEFT JOIN ");
}

SqlSelect SqlSelect::Where(const Expr<bool>& stCondition) const
{
	auto stNext = *this;
	stNext.m_bValid = m_bValid && !m_stLimit;
	stNext.m_vFilters.push_back(stCondition.m_stPart);
	return stNext;
}

SqlSelect SqlSelect::Distinct() const
{
	auto stNext = *this;
	stNext.m_bValid = m_bValid && !m_stLimit;
	stNext.m_bDistinct = true;
	return stNext;
}

SqlSelect SqlSelect::Order(Part stValue, bool bDescending) const
{
	auto stNext = *this;
	stNext.m_bValid = m_bValid && !m_stLimit;
	stNext.m_vOrders.push_back(Wrap("", std::move(stValue), bDescending ? " DESC" : " ASC"));
	return stNext;
}

SqlSelect SqlSelect::Take(uint64_t iCount) const
{
	auto stNext = *this;
	stNext.m_stLimit = std::min(m_stLimit.value_or(iCount), iCount);
	return stNext;
}

SqlSelect SqlSelect::MaxExecutionTime(uint32_t iMilliseconds) const
{
	auto stNext = *this;
	stNext.m_iMilliseconds = iMilliseconds;
	return stNext;
}

SqlSelect::Part SqlSelect::Build(bool bExists) const
{
	if (!m_bValid || (!bExists && m_vItems.empty()))
	{
		return {};
	}
	Part stBlock;
	auto& sSql = stBlock.stSql.sSql;
	sSql = "SELECT ";
	if (m_iMilliseconds)
	{
		sSql += "/*+ MAX_EXECUTION_TIME(" + std::to_string(m_iMilliseconds) + ") */ ";
	}
	if (m_bDistinct)
	{
		sSql += "DISTINCT ";
	}
	if (m_vItems.empty())
	{
		sSql += "1";
	}
	for (size_t iIndex = 0; iIndex < m_vItems.size(); ++iIndex)
	{
		const auto& stItem = m_vItems[iIndex];
		if (!stItem.pName || !ValidTableName(*stItem.pName) || stItem.stValue.stSql.sSql.empty())
		{
			return {};
		}
		for (size_t iPrior = 0; iPrior < iIndex; ++iPrior)
		{
			if (SameAlias(*m_vItems[iPrior].pName, *stItem.pName))
			{
				return {};
			}
		}
		if (iIndex)
		{
			sSql += ",";
		}
		stBlock.Append(stItem.stValue);
		sSql += " AS " + QuoteName(*stItem.pName);
	}
	sSql += " FROM ";
	stBlock.Append(m_stFrom);
	auto fnClause = [&stBlock](const std::vector<Part>& vParts, const char* pFirst, const char* pNext)
	{
		bool bFirst = true;
		for (const auto& stPart : vParts)
		{
			if (stPart.stSql.sSql.empty())
			{
				return false;
			}
			stBlock.stSql.sSql += bFirst ? pFirst : pNext;
			bFirst = false;
			stBlock.Append(stPart);
		}
		return true;
	};
	if (!fnClause(m_vFilters, " WHERE ", " AND ") || !fnClause(m_vGroups, " GROUP BY ", ",") || !fnClause(m_vOrders, " ORDER BY ", ","))
	{
		return {};
	}
	if (m_stLimit)
	{
		sSql += " LIMIT ?";
		stBlock.stSql.vParameters.emplace_back(*m_stLimit);
	}
	// Only EXISTS may export unresolved references to the enclosing block.
	for (const auto& pLocal : m_vLocal)
	{
		std::erase(stBlock.vSources, pLocal);
		for (const auto& pRef : stBlock.vSources)
		{
			if (SameAlias(*pRef, *pLocal))
			{
				return {};
			}
		}
	}
	if (!bExists && !stBlock.vSources.empty())
	{
		return {};
	}
	return stBlock;
}

SqlSelect::Source SqlSelect::AsTable(std::string sAlias) const
{
	auto stBody = Wrap("(", Build(false), ")");
	Source stDerived(std::move(sAlias), std::move(stBody.stSql), typeid(void));
	stDerived.m_vColumns = m_vItems;
	return stDerived;
}

SqlSelect::Expr<bool> SqlSelect::Exists() const
{
	return Expr<bool>(Wrap("EXISTS (", Build(true), ")"));
}

BoundSql SqlSelect::ToSql() const
{
	return Build(false).stSql;
}
}
