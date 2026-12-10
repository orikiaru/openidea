#pragma once
#include "oi_db_driver.h"
#include "oi_db_row.h"

namespace OI::Db
{
// 表名由调用方给，拼进 SQL 前只认字母、数字、下划线，最长 64。
inline bool ValidTableName(const std::string& sTable)
{
	if (sTable.empty() || sTable.size() > 64)
	{
		return false;
	}
	for (const char iChar : sTable)
	{
		const bool bWord = (iChar >= 'a' && iChar <= 'z') || (iChar >= 'A' && iChar <= 'Z') || (iChar >= '0' && iChar <= '9') || iChar == '_';
		if (!bWord)
		{
			return false;
		}
	}
	return true;
}

inline std::string QuoteName(const std::string& sName)
{
	return "`" + sName + "`";
}

// 条件只持有由字段描述生成的 SQL 片段和已绑定的值。空片段表示构造失败。
template <typename C>
class Predicate
{
	template <typename R, typename M>
	friend class Cond;
	friend class TableQuery<C>;

	std::string m_sSql;
	std::vector<Parameter> m_vParameters;

	Predicate() = default;
	Predicate(std::string sSql, Parameter stValue)
	    : m_sSql(std::move(sSql))
	{
		m_vParameters.push_back(std::move(stValue));
	}

	Predicate Join(const char* pOperator, const Predicate& stOther) const
	{
		if (m_sSql.empty() || stOther.m_sSql.empty())
		{
			return {};
		}
		Predicate stJoined;
		stJoined.m_sSql = "(" + m_sSql + pOperator + stOther.m_sSql + ")";
		stJoined.m_vParameters = m_vParameters;
		stJoined.m_vParameters.insert(stJoined.m_vParameters.end(), stOther.m_vParameters.begin(), stOther.m_vParameters.end());
		return stJoined;
	}

  public:
	[[nodiscard]] Predicate operator&&(const Predicate& stOther) const
	{
		return Join(" AND ", stOther);
	}
	[[nodiscard]] Predicate operator||(const Predicate& stOther) const
	{
		return Join(" OR ", stOther);
	}
};

template <typename V>
concept DbNumericParameter = (std::integral<V> && sizeof(V) <= sizeof(uint64_t)) || std::same_as<V, float> || std::same_as<V, double>;

template <typename V, typename M>
concept DbComparisonValue = (std::is_arithmetic_v<M> && DbNumericParameter<V>) ||
                            (!std::is_arithmetic_v<M> && std::is_convertible_v<const V&, M> && !std::is_null_pointer_v<V>);

template <typename C, typename M>
class Cond
{
	M C::*m_pMember;

	template <typename V>
	Predicate<C> Compare(const char* pOperator, const V& stValue) const
	{
		const auto* pField = FindField(m_pMember);
		if (!pField)
		{
			return {};
		}
		std::string sSql = QuoteName(pField->pColumn) + pOperator + "?";
		if constexpr (std::is_arithmetic_v<M>)
		{
			// 右侧保持自身的数值范围。例如 byte 列与 256 比较时不能先截断到 0。
			return {std::move(sSql), EncodeDbValue(stValue)};
		}
		else
		{
			if constexpr (std::is_pointer_v<V> && std::is_same_v<M, std::string>)
			{
				if (!stValue)
				{
					return {};
				}
			}
			try
			{
				C stRow{};
				stRow.*m_pMember = stValue;
				return {std::move(sSql), pField->fnEncode(stRow)};
			}
			catch (const std::invalid_argument&)
			{
				return {};
			}
		}
	}

  public:
	explicit Cond(M C::*pMember)
	    : m_pMember(pMember)
	{
	}

	[[nodiscard]] Predicate<C> operator==(const DbComparisonValue<M> auto& stValue) const
	{
		return Compare("=", stValue);
	}
	[[nodiscard]] Predicate<C> operator!=(const DbComparisonValue<M> auto& stValue) const
	{
		return Compare("<>", stValue);
	}
	[[nodiscard]] Predicate<C> operator<(const DbComparisonValue<M> auto& stValue) const
	{
		return Compare("<", stValue);
	}
	[[nodiscard]] Predicate<C> operator<=(const DbComparisonValue<M> auto& stValue) const
	{
		return Compare("<=", stValue);
	}
	[[nodiscard]] Predicate<C> operator>(const DbComparisonValue<M> auto& stValue) const
	{
		return Compare(">", stValue);
	}
	[[nodiscard]] Predicate<C> operator>=(const DbComparisonValue<M> auto& stValue) const
	{
		return Compare(">=", stValue);
	}
};

template <typename C>
class TableQuery
{
	Client m_stClient;
	std::string m_sTable;
	std::optional<Predicate<C>> m_stPredicate;

	static OI::Coro::TaskResult<int32_t> Read(TableQuery stQuery, std::vector<C>& vRows, Error& stError)
	{
		if (!ValidTableName(stQuery.m_sTable) || (stQuery.m_stPredicate && stQuery.m_stPredicate->m_sSql.empty()))
		{
			stError = {};
			stError.sStage = "build_statement";
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		std::string sSql = std::string("SELECT ") + C::DbColumnList() + " FROM " + QuoteName(stQuery.m_sTable);
		std::vector<Parameter> vParameters;
		if (stQuery.m_stPredicate)
		{
			sSql += " WHERE " + stQuery.m_stPredicate->m_sSql;
			vParameters = std::move(stQuery.m_stPredicate->m_vParameters);
		}
		Result stResult;
		const int32_t iCode = co_await stQuery.m_stClient.Call(std::move(sSql), std::move(vParameters), stResult, stError);
		if (iCode != OI_OK)
		{
			co_return iCode;
		}
		const int32_t iRead = FromRows(stResult, vRows);
		if (iRead != OI_OK)
		{
			stError.sStage = "decode_row";
		}
		co_return iRead;
	}

  public:
	TableQuery(Client stClient, std::string sTable)
	    : m_stClient(std::move(stClient)), m_sTable(std::move(sTable))
	{
	}

	[[nodiscard]] TableQuery Where(Predicate<C> stPredicate) const
	{
		TableQuery stNext(m_stClient, m_sTable);
		if (m_stPredicate)
		{
			stNext.m_stPredicate = *m_stPredicate && stPredicate;
		}
		else
		{
			stNext.m_stPredicate = std::move(stPredicate);
		}
		return stNext;
	}

	[[nodiscard]] OI::Coro::TaskResult<int32_t> ToList(std::vector<C>& vRows, Error& stError) const
	{
		return Read(*this, vRows, stError);
	}
};

template <typename C>
TableQuery<C> Client::Set(std::string sTable) const
{
	return TableQuery<C>(*this, std::move(sTable));
}
}
