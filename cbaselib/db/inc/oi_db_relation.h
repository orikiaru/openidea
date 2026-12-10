#pragma once
#include "oi_db_driver.h"
#include "oi_db_row.h"
#include <iterator>
#include <tuple>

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

template <typename C, typename... M>
class JoinColumns
{
	struct Column
	{
		const Field<C>* pField;
		std::string sAlias;
	};
	std::tuple<M C::*...> m_stMembers;
	std::vector<Column> m_vColumns;
	std::string m_sColumns;
	bool Add(const char* pSide, const Field<C>* pField)
	{
		if (!pField)
		{
			return false;
		}
		for (const auto& stColumn : m_vColumns)
		{
			if (stColumn.pField == pField)
			{
				return false;
			}
		}
		auto sAlias = pSide + std::to_string(m_vColumns.size());
		if (!m_sColumns.empty())
		{
			m_sColumns += ",";
		}
		m_sColumns += std::string(pSide) + "." + QuoteName(pField->pColumn) + " AS " + sAlias;
		m_vColumns.push_back({pField, std::move(sAlias)});
		return true;
	}
	template <size_t... I>
	bool AddMembers(const char* pSide, std::index_sequence<I...>)
	{
		return (Add(pSide, FindField(std::get<I>(m_stMembers))) && ...);
	}

  public:
	using RowType = C;
	using Value = std::conditional_t<sizeof...(M) == 0, C, std::conditional_t<sizeof...(M) == 1, std::tuple_element_t<0, std::tuple<M..., C>>, std::tuple<M...>>>;

  private:
	template <size_t... I>
	Value Extract(C& stRow, std::index_sequence<I...>) const
	{
		return Value{std::move(stRow.*std::get<I>(m_stMembers))...};
	}

  public:
	explicit JoinColumns(const char* pSide, std::tuple<M C::*...> stMembers = {})
	    : m_stMembers(stMembers)
	{
		if constexpr (sizeof...(M) == 0)
		{
			for (const auto& stField : C::DbFields())
			{
				Add(pSide, &stField);
			}
		}
		else if (!AddMembers(pSide, std::index_sequence_for<M...>{}))
		{
			m_sColumns.clear();
		}
	}

	const std::string& Columns() const
	{
		return m_sColumns;
	}
	bool Decode(const Row& stRaw, Value& stValue) const
	{
		C stRow{};
		for (const auto& stColumn : m_vColumns)
		{
			const auto it = stRaw.mCells.find(stColumn.sAlias);
			if (it == stRaw.mCells.end() || !it->second || !stColumn.pField->fnDecode(*it->second, stRow))
			{
				return false;
			}
		}
		if constexpr (sizeof...(M) == 0)
		{
			stValue = std::move(stRow);
		}
		else
		{
			stValue = Extract(stRow, std::index_sequence_for<M...>{});
		}
		return true;
	}
};

template <typename L, typename R, bool Left>
class JoinedQuery
{
	template <typename C>
	friend class TableQuery;
	template <typename, typename, bool>
	friend class JoinedQuery;
	using LeftRow = typename L::RowType;
	using RightRow = typename R::RowType;
	using RightValue = typename R::Value;
	using Output = std::pair<typename L::Value, std::conditional_t<Left, std::optional<RightValue>, RightValue>>;
	Client m_stClient;
	BoundSql m_stSource;
	const char* m_pRightKey;
	L m_stLeft;
	R m_stRight;

	JoinedQuery(Client stClient, BoundSql stSource, const char* pRightKey, L stLeft = L("l"), R stRight = R("r"))
	    : m_stClient(std::move(stClient)), m_stSource(std::move(stSource)), m_pRightKey(pRightKey), m_stLeft(std::move(stLeft)), m_stRight(std::move(stRight))
	{
	}

	bool Decode(const Row& stRow, Output& stOutput) const
	{
		if (!m_stLeft.Decode(stRow, stOutput.first))
		{
			return false;
		}
		if constexpr (Left)
		{
			const auto it = stRow.mCells.find("oi_match");
			if (it == stRow.mCells.end())
			{
				return false;
			}
			if (!it->second)
			{
				return true;
			}
			return m_stRight.Decode(stRow, stOutput.second.emplace());
		}
		else
		{
			return m_stRight.Decode(stRow, stOutput.second);
		}
	}

	static OI::Coro::TaskResult<int32_t> Read(JoinedQuery stQuery, std::vector<Output>& vOutput, Error& stError)
	{
		const auto& sLeft = stQuery.m_stLeft.Columns();
		const auto& sRight = stQuery.m_stRight.Columns();
		if (stQuery.m_stSource.sSql.empty() || sLeft.empty() || sRight.empty())
		{
			stError = {};
			stError.sStage = "build_statement";
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		std::string sSql = "SELECT " + sLeft + "," + sRight;
		if constexpr (Left)
		{
			sSql += ",r." + QuoteName(stQuery.m_pRightKey) + " AS oi_match";
		}
		sSql += stQuery.m_stSource.sSql;
		Result stResult;
		const int32_t iCode = co_await stQuery.m_stClient.Call(std::move(sSql), std::move(stQuery.m_stSource.vParameters), stResult, stError);
		if (iCode != OI_OK)
		{
			co_return iCode;
		}
		std::vector<Output> vDecoded;
		vDecoded.reserve(stResult.vRows.size());
		for (const auto& stRow : stResult.vRows)
		{
			if (!stQuery.Decode(stRow, vDecoded.emplace_back()))
			{
				stError.sStage = "decode_row";
				co_return OI_ERR_DECODE;
			}
		}
		vOutput = std::move(vDecoded);
		co_return OI_OK;
	}

  public:
	template <typename... A, typename... B>
	    requires(sizeof...(A) > 0 && sizeof...(B) > 0)
	[[nodiscard]] auto Select(std::tuple<A LeftRow::*...> stLeft, std::tuple<B RightRow::*...> stRight) const
	{
		using LeftColumns = JoinColumns<LeftRow, A...>;
		using RightColumns = JoinColumns<RightRow, B...>;
		return JoinedQuery<LeftColumns, RightColumns, Left>(m_stClient, m_stSource, m_pRightKey, LeftColumns("l", stLeft), RightColumns("r", stRight));
	}
	template <typename A, typename B>
	[[nodiscard]] auto Select(A LeftRow::*pLeft, B RightRow::*pRight) const
	{
		return Select(std::make_tuple(pLeft), std::make_tuple(pRight));
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ToList(std::vector<Output>& vOutput, Error& stError) const
	{
		return Read(*this, vOutput, stError);
	}
};

template <typename C, typename K>
class GroupQuery
{
	template <typename R>
	friend class TableQuery;
	Client m_stClient;
	BoundSql m_stSource;
	K C::*m_pKey;

	GroupQuery(Client stClient, BoundSql stSource, K C::*pKey)
	    : m_stClient(std::move(stClient)), m_stSource(std::move(stSource)), m_pKey(pKey)
	{
	}
	template <typename V>
	static OI::Coro::TaskResult<int32_t> Read(GroupQuery stQuery, std::string sAggregate, std::vector<std::pair<K, V>>& vOutput, Error& stError)
	{
		const auto* pField = FindField(stQuery.m_pKey);
		if (!pField || sAggregate.empty() || stQuery.m_stSource.sSql.empty())
		{
			stError = {};
			stError.sStage = "build_statement";
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		const auto sKey = "g." + QuoteName(pField->pColumn);
		auto sSql = "SELECT " + sKey + " AS oi_key," + sAggregate + " AS oi_value FROM (" + stQuery.m_stSource.sSql + ") AS g GROUP BY " + sKey;
		Result stResult;
		const int32_t iCode = co_await stQuery.m_stClient.Call(std::move(sSql), std::move(stQuery.m_stSource.vParameters), stResult, stError);
		if (iCode != OI_OK)
		{
			co_return iCode;
		}
		std::vector<std::pair<K, V>> vDecoded;
		vDecoded.reserve(stResult.vRows.size());
		for (const auto& stRaw : stResult.vRows)
		{
			const auto itKey = stRaw.mCells.find("oi_key");
			const auto itValue = stRaw.mCells.find("oi_value");
			C stRow{};
			V stValue{};
			if (itKey == stRaw.mCells.end() || !itKey->second || !pField->fnDecode(*itKey->second, stRow) ||
			    itValue == stRaw.mCells.end() || !itValue->second || !DecodeDbValue(*itValue->second, stValue))
			{
				stError.sStage = "decode_row";
				co_return OI_ERR_DECODE;
			}
			vDecoded.emplace_back(std::move(stRow.*stQuery.m_pKey), stValue);
		}
		vOutput = std::move(vDecoded);
		co_return OI_OK;
	}
	template <typename M>
	using SumValue = std::conditional_t<std::is_floating_point_v<M>, double, std::conditional_t<std::is_signed_v<M>, int64_t, uint64_t>>;

  public:
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Count(std::vector<std::pair<K, uint64_t>>& vOutput, Error& stError) const
	{
		return Read(*this, "COUNT(*)", vOutput, stError);
	}
	template <typename M>
	    requires std::is_arithmetic_v<M>
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Sum(M C::*pMember, std::vector<std::pair<K, SumValue<M>>>& vOutput, Error& stError) const
	{
		const char* pColumn = ColumnOf(pMember);
		std::string sAggregate;
		if (pColumn)
		{
			sAggregate = "SUM(g." + QuoteName(pColumn) + ")";
		}
		return Read(*this, std::move(sAggregate), vOutput, stError);
	}
};
}
