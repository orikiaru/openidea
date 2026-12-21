#pragma once
#include "oi_db_driver.h"
#include "oi_db_row.h"
#include <cmath>
#include <iterator>
#include <tuple>

namespace OI::Db
{
// 表名由调用方给，拼进 SQL 前只认字母、数字、下划线，最长 64。
// Accept only letters, digits and underscores in caller-supplied table names, up to 64 characters.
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

enum class JoinSide
{
	Left,
	Right
};
enum class JoinProjection
{
	Both,
	Left,
	Right
};

template <typename C>
class Predicate;

class QueryPlan
{
	template <typename C>
	friend class TableQuery;
	template <typename, typename, bool, JoinProjection>
	friend class JoinedQuery;

	struct Step
	{
		BoundSql stFilter;
		std::string sOrder;
		uint64_t iOffset = 0;
		std::optional<uint64_t> stLimit;
		bool Paged() const noexcept
		{
			return iOffset != 0 || stLimit.has_value();
		}
	};

	std::string m_sQuotedTable;
	std::vector<Step> m_vPages;
	Step m_stStep;
	bool m_bValid;
	bool m_bForUpdate = false;
	explicit QueryPlan(std::string sTable);
	QueryPlan(const std::string& sDatabase, const std::string& sTable);
	Step& AfterPage();
	void Filter(std::string sCondition, std::vector<Parameter> vParameters);
	void Sort(const char* pColumn, bool bDescending, bool bAppend);
	void Limit(int32_t iCount);
	void Offset(int32_t iCount);
	BoundSql ReadSql(const std::string& sColumns, bool bOrdered = true) const;
	BoundSql ReadFrom(const std::string& sColumns, BoundSql stSource, bool bOrdered) const;
	BoundSql WriteSql(const Picked* pAssignments) const;
	static BoundSql CountSql(BoundSql stSql);
	static BoundSql AnySql(BoundSql stSql);
	template <typename T>
	static OI::Coro::TaskResult<int32_t> ReadAggregate(const Client& stClient, BoundSql stSql, T& stValue, Error& stError)
	{
		if (stSql.sSql.empty())
		{
			return Invalid(stError);
		}
		return stClient.Scalar(std::move(stSql.sSql), std::move(stSql.vParameters), stValue, stError);
	}
	static OI::Coro::TaskResult<int32_t> Invalid(Error& stError);
	static OI::Coro::TaskResult<int32_t> Write(Client stClient, BoundSql stSql, uint64_t& iAffected, Error& stError);
};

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
	std::string m_sNames;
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
			m_sNames += ",";
		}
		m_sColumns += std::string(pSide) + "." + QuoteName(pField->pColumn) + " AS " + sAlias;
		m_sNames += sAlias;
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
	const std::string& Names() const
	{
		return m_sNames;
	}
	bool Decode(const Row& stRaw, Value& stValue) const
	{
		C stRow{};
		for (const auto& stColumn : m_vColumns)
		{
			const auto it = stRaw.mCells.find(stColumn.sAlias);
			if (it == stRaw.mCells.end() || !stColumn.pField->Decode(it->second, stRow))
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

template <typename L, typename R, bool Left, JoinProjection Projection = JoinProjection::Both>
class JoinedQuery
{
	template <typename C>
	friend class TableQuery;
	template <typename, typename, bool, JoinProjection>
	friend class JoinedQuery;
	using LeftRow = typename L::RowType;
	using RightRow = typename R::RowType;
	using RightValue = typename R::Value;
	using RightOutput = std::conditional_t<Left, std::optional<RightValue>, RightValue>;
	using Projected = std::conditional_t<Projection == JoinProjection::Both, std::pair<typename L::Value, RightOutput>, std::conditional_t<Projection == JoinProjection::Left, typename L::Value, RightOutput>>;
	using Output = std::conditional_t<std::same_as<Projected, bool>, int32_t, Projected>;
	Client m_stClient;
	BoundSql m_stSource;
	const char* m_pRightKey;
	L m_stLeft;
	R m_stRight;
	QueryPlan m_stPlan{"oi_join"};
	std::vector<std::string> m_vPlanColumns;

	JoinedQuery(Client stClient, BoundSql stSource, const char* pRightKey, L stLeft = L("l"), R stRight = R("r"))
	    : m_stClient(std::move(stClient)), m_stSource(std::move(stSource)), m_pRightKey(pRightKey), m_stLeft(std::move(stLeft)), m_stRight(std::move(stRight))
	{
	}

	bool DecodeRight(const Row& stRow, RightOutput& stValue) const
	{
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
			return m_stRight.Decode(stRow, stValue.emplace());
		}
		else
		{
			return m_stRight.Decode(stRow, stValue);
		}
	}

	bool Decode(const Row& stRow, Projected& stOutput) const
	{
		if constexpr (Projection == JoinProjection::Left)
		{
			return m_stLeft.Decode(stRow, stOutput);
		}
		else if constexpr (Projection == JoinProjection::Right)
		{
			return DecodeRight(stRow, stOutput);
		}
		else
		{
			return m_stLeft.Decode(stRow, stOutput.first) && DecodeRight(stRow, stOutput.second);
		}
	}

	std::string PlanColumn(JoinSide iSide, const char* pColumn)
	{
		std::string sColumn = iSide == JoinSide::Left ? "l." : "r.";
		sColumn += QuoteName(pColumn);
		auto it = std::find(m_vPlanColumns.begin(), m_vPlanColumns.end(), sColumn);
		const auto iIndex = std::distance(m_vPlanColumns.begin(), it);
		if (it == m_vPlanColumns.end())
		{
			m_vPlanColumns.push_back(std::move(sColumn));
		}
		return "oi_sort" + std::to_string(iIndex);
	}
	template <typename C, typename M>
	JoinedQuery Sort(M C::*pMember, JoinSide iSide, bool bDescending, bool bAppend) const
	{
		auto stNext = *this;
		const char* pColumn = ColumnOf(pMember);
		if (!pColumn || (iSide == JoinSide::Left && !std::same_as<C, LeftRow>) || (iSide == JoinSide::Right && !std::same_as<C, RightRow>))
		{
			stNext.m_stPlan.Sort(nullptr, bDescending, bAppend);
			return stNext;
		}
		const auto sAlias = stNext.PlanColumn(iSide, pColumn);
		stNext.m_stPlan.Sort(sAlias.c_str(), bDescending, bAppend);
		return stNext;
	}
	template <typename C>
	JoinedQuery Filter(JoinSide iSide, Predicate<C> stPredicate) const
	{
		auto stNext = *this;
		std::string sCondition;
		size_t iBegin = 0;
		for (const auto& stUse : stPredicate.m_vColumns)
		{
			sCondition.append(stPredicate.m_sSql, iBegin, stUse.iOffset - iBegin);
			sCondition += QuoteName(stNext.PlanColumn(iSide, stUse.pName));
			iBegin = stUse.iOffset + stUse.iLength;
		}
		sCondition.append(stPredicate.m_sSql, iBegin);
		stNext.m_stPlan.Filter(std::move(sCondition), std::move(stPredicate.m_vParameters));
		return stNext;
	}

	template <JoinProjection P, typename A, typename B>
	auto Project(A stLeft, B stRight) const
	{
		JoinedQuery<A, B, Left, P> stNext(m_stClient, m_stSource, m_pRightKey, std::move(stLeft), std::move(stRight));
		stNext.m_stPlan = m_stPlan;
		stNext.m_vPlanColumns = m_vPlanColumns;
		return stNext;
	}

  public:
	[[nodiscard]] BoundSql ToSql() const
	{
		if (m_stSource.sSql.empty())
		{
			return {};
		}
		std::string sColumns;
		std::string sNames;
		if constexpr (Projection != JoinProjection::Right)
		{
			sColumns = m_stLeft.Columns();
			sNames = m_stLeft.Names();
			if (sColumns.empty())
			{
				return {};
			}
		}
		if constexpr (Projection != JoinProjection::Left)
		{
			if (m_stRight.Columns().empty())
			{
				return {};
			}
			if (!sColumns.empty())
			{
				sColumns += ",";
				sNames += ",";
			}
			sColumns += m_stRight.Columns();
			sNames += m_stRight.Names();
			if constexpr (Left)
			{
				sColumns += ",r." + QuoteName(m_pRightKey) + " AS oi_match";
				sNames += ",oi_match";
			}
		}
		for (size_t iIndex = 0; iIndex < m_vPlanColumns.size(); ++iIndex)
		{
			sColumns += "," + m_vPlanColumns[iIndex] + " AS oi_sort" + std::to_string(iIndex);
		}
		BoundSql stSource{"(SELECT " + sColumns + m_stSource.sSql + ") AS oi_join", m_stSource.vParameters};
		return m_stPlan.ReadFrom(sNames, std::move(stSource), true);
	}

  private:
	static OI::Coro::TaskResult<int32_t> Read(JoinedQuery stQuery, std::vector<Output>& vOutput, Error& stError)
	{
		auto stSql = stQuery.ToSql();
		if (stSql.sSql.empty())
		{
			co_return co_await QueryPlan::Invalid(stError);
		}
		Result stResult;
		const int32_t iCode = co_await stQuery.m_stClient.Call(std::move(stSql.sSql), std::move(stSql.vParameters), stResult, stError);
		if (iCode != OI_OK)
		{
			co_return iCode;
		}
		std::vector<Output> vDecoded;
		vDecoded.reserve(stResult.vRows.size());
		for (const auto& stRow : stResult.vRows)
		{
			Projected stValue{};
			if (!stQuery.Decode(stRow, stValue))
			{
				stError.sStage = "decode_row";
				co_return OI_ERR_DECODE;
			}
			vDecoded.push_back(std::move(stValue));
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
		return Project<JoinProjection::Both>(LeftColumns("l", stLeft), RightColumns("r", stRight));
	}
	template <typename A, typename B>
	[[nodiscard]] auto Select(A LeftRow::*pLeft, B RightRow::*pRight) const
	{
		return Select(std::make_tuple(pLeft), std::make_tuple(pRight));
	}
	template <typename... M>
	[[nodiscard]] auto SelectLeft(M LeftRow::*... pMembers) const
	{
		return Project<JoinProjection::Left>(JoinColumns<LeftRow, M...>("l", std::make_tuple(pMembers...)), m_stRight);
	}
	template <typename... M>
	[[nodiscard]] auto SelectRight(M RightRow::*... pMembers) const
	{
		return Project<JoinProjection::Right>(m_stLeft, JoinColumns<RightRow, M...>("r", std::make_tuple(pMembers...)));
	}
	template <typename C, typename... M>
	    requires(!std::same_as<LeftRow, RightRow> && (std::same_as<C, LeftRow> || std::same_as<C, RightRow>) && sizeof...(M) > 0)
	[[nodiscard]] auto Select(M C::*... pMembers) const
	{
		if constexpr (std::same_as<C, LeftRow>)
		{
			return SelectLeft(pMembers...);
		}
		else
		{
			return SelectRight(pMembers...);
		}
	}
	template <typename C, typename M>
	    requires(!std::same_as<LeftRow, RightRow> && (std::same_as<C, LeftRow> || std::same_as<C, RightRow>))
	[[nodiscard]] JoinedQuery OrderBy(M C::*pMember) const
	{
		return OrderBy(pMember, std::same_as<C, LeftRow> ? JoinSide::Left : JoinSide::Right);
	}
	template <typename C, typename M>
	[[nodiscard]] JoinedQuery OrderBy(M C::*pMember, JoinSide iSide) const
	{
		return Sort(pMember, iSide, false, false);
	}
	template <typename C, typename M>
	    requires(!std::same_as<LeftRow, RightRow> && (std::same_as<C, LeftRow> || std::same_as<C, RightRow>))
	[[nodiscard]] JoinedQuery OrderByDescending(M C::*pMember) const
	{
		return OrderByDescending(pMember, std::same_as<C, LeftRow> ? JoinSide::Left : JoinSide::Right);
	}
	template <typename C, typename M>
	[[nodiscard]] JoinedQuery OrderByDescending(M C::*pMember, JoinSide iSide) const
	{
		return Sort(pMember, iSide, true, false);
	}
	template <typename C, typename M>
	    requires(!std::same_as<LeftRow, RightRow> && (std::same_as<C, LeftRow> || std::same_as<C, RightRow>))
	[[nodiscard]] JoinedQuery ThenBy(M C::*pMember) const
	{
		return ThenBy(pMember, std::same_as<C, LeftRow> ? JoinSide::Left : JoinSide::Right);
	}
	template <typename C, typename M>
	[[nodiscard]] JoinedQuery ThenBy(M C::*pMember, JoinSide iSide) const
	{
		return Sort(pMember, iSide, false, true);
	}
	template <typename C, typename M>
	    requires(!std::same_as<LeftRow, RightRow> && (std::same_as<C, LeftRow> || std::same_as<C, RightRow>))
	[[nodiscard]] JoinedQuery ThenByDescending(M C::*pMember) const
	{
		return ThenByDescending(pMember, std::same_as<C, LeftRow> ? JoinSide::Left : JoinSide::Right);
	}
	template <typename C, typename M>
	[[nodiscard]] JoinedQuery ThenByDescending(M C::*pMember, JoinSide iSide) const
	{
		return Sort(pMember, iSide, true, true);
	}
	[[nodiscard]] JoinedQuery WhereLeft(Predicate<LeftRow> stPredicate) const
	{
		return Filter(JoinSide::Left, std::move(stPredicate));
	}
	[[nodiscard]] JoinedQuery WhereRight(Predicate<RightRow> stPredicate) const
	{
		return Filter(JoinSide::Right, std::move(stPredicate));
	}
	[[nodiscard]] JoinedQuery Skip(int32_t iCount) const
	{
		auto stNext = *this;
		stNext.m_stPlan.Offset(iCount);
		return stNext;
	}
	[[nodiscard]] JoinedQuery Take(int32_t iCount) const
	{
		auto stNext = *this;
		stNext.m_stPlan.Limit(iCount);
		return stNext;
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ToList(std::vector<Output>& vOutput, Error& stError) const
	{
		return Read(*this, vOutput, stError);
	}
	[[nodiscard]] BoundSql ToCountSql() const
	{
		return QueryPlan::CountSql(ToSql());
	}
	[[nodiscard]] BoundSql ToAnySql() const
	{
		return QueryPlan::AnySql(ToSql());
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Count(uint64_t& iCount, Error& stError) const
	{
		return QueryPlan::ReadAggregate(m_stClient, ToCountSql(), iCount, stError);
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Any(bool& bFound, Error& stError) const
	{
		return QueryPlan::ReadAggregate(m_stClient, ToAnySql(), bFound, stError);
	}
};

enum class Comparison
{
	Equal,
	NotEqual,
	Less,
	LessOrEqual,
	Greater,
	GreaterOrEqual
};

template <typename C, typename K>
class GroupQuery
{
	template <typename R>
	friend class TableQuery;
	Client m_stClient;
	BoundSql m_stSource;
	BoundSql m_stHaving;
	K C::*m_pKey;

	GroupQuery(Client stClient, BoundSql stSource, K C::*pKey)
	    : m_stClient(std::move(stClient)), m_stSource(std::move(stSource)), m_pKey(pKey)
	{
	}
	BoundSql AggregateSql(const std::string& sAggregate) const
	{
		const auto* pField = FindField(m_pKey);
		if (!pField || sAggregate.empty() || m_stSource.sSql.empty())
		{
			return {};
		}
		const auto sKey = "g." + QuoteName(pField->pColumn);
		BoundSql stSql{"SELECT " + sKey + " AS oi_key," + sAggregate + " AS oi_value FROM (" + m_stSource.sSql + ") AS g GROUP BY " + sKey, m_stSource.vParameters};
		if (!m_stHaving.sSql.empty())
		{
			stSql.sSql += " HAVING " + m_stHaving.sSql;
			stSql.vParameters.insert(stSql.vParameters.end(), m_stHaving.vParameters.begin(), m_stHaving.vParameters.end());
		}
		return stSql;
	}
	template <typename M>
	static std::string SumExpression(M C::*pMember)
	{
		const char* pColumn = ColumnOf(pMember);
		if (!pColumn)
		{
			return {};
		}
		return "SUM(g." + QuoteName(pColumn) + ")";
	}
	GroupQuery Having(std::string sExpression, Comparison iComparison, Parameter stThreshold) const
	{
		constexpr std::string_view vOperators[] = {"=", "<>", "<", "<=", ">", ">="};
		auto stNext = *this;
		const auto iIndex = static_cast<size_t>(iComparison);
		if (sExpression.empty() || iIndex >= std::size(vOperators) || (stThreshold.is_real() && !std::isfinite(stThreshold.dReal)))
		{
			stNext.m_stSource = {};
			return stNext;
		}
		if (!stNext.m_stHaving.sSql.empty())
		{
			stNext.m_stHaving.sSql += " AND ";
		}
		stNext.m_stHaving.sSql += sExpression;
		stNext.m_stHaving.sSql += vOperators[iIndex];
		stNext.m_stHaving.sSql += "?";
		stNext.m_stHaving.vParameters.push_back(std::move(stThreshold));
		return stNext;
	}
	template <typename V>
	static OI::Coro::TaskResult<int32_t> Read(Client stClient, K C::*pKey, BoundSql stSql, std::vector<std::pair<K, V>>& vOutput, Error& stError)
	{
		if (stSql.sSql.empty())
		{
			stError = {};
			stError.sStage = "build_statement";
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		const auto* pField = FindField(pKey);
		Result stResult;
		const int32_t iCode = co_await stClient.Call(std::move(stSql.sSql), std::move(stSql.vParameters), stResult, stError);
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
			if (itKey == stRaw.mCells.end() || !pField->Decode(itKey->second, stRow) ||
			    itValue == stRaw.mCells.end() || !itValue->second || !DecodeDbValue(*itValue->second, stValue))
			{
				stError.sStage = "decode_row";
				co_return OI_ERR_DECODE;
			}
			vDecoded.emplace_back(std::move(stRow.*pKey), stValue);
		}
		vOutput = std::move(vDecoded);
		co_return OI_OK;
	}
	template <typename M>
	using SumValue = std::conditional_t<std::is_floating_point_v<M>, double, std::conditional_t<std::is_signed_v<M>, int64_t, uint64_t>>;

  public:
	template <std::integral V>
	    requires(!std::same_as<V, bool> && sizeof(V) <= sizeof(uint64_t))
	[[nodiscard]] GroupQuery HavingCount(Comparison iComparison, V iThreshold) const
	{
		return Having("COUNT(*)", iComparison, EncodeDbValue(iThreshold));
	}
	template <typename M, typename V>
	    requires(std::is_arithmetic_v<M> && ((std::integral<V> && !std::same_as<V, bool> && sizeof(V) <= sizeof(uint64_t)) || std::same_as<V, float> || std::same_as<V, double>))
	[[nodiscard]] GroupQuery HavingSum(M C::*pMember, Comparison iComparison, V stThreshold) const
	{
		return Having(SumExpression(pMember), iComparison, EncodeDbValue(stThreshold));
	}
	[[nodiscard]] BoundSql ToCountSql() const
	{
		return AggregateSql("COUNT(*)");
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Count(std::vector<std::pair<K, uint64_t>>& vOutput, Error& stError) const
	{
		return Read(m_stClient, m_pKey, ToCountSql(), vOutput, stError);
	}
	template <typename M>
	    requires std::is_arithmetic_v<M>
	[[nodiscard]] BoundSql ToSumSql(M C::*pMember) const
	{
		return AggregateSql(SumExpression(pMember));
	}
	template <typename M>
	    requires std::is_arithmetic_v<M>
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Sum(M C::*pMember, std::vector<std::pair<K, SumValue<M>>>& vOutput, Error& stError) const
	{
		return Read(m_stClient, m_pKey, ToSumSql(pMember), vOutput, stError);
	}
};
}
