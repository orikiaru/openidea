#pragma once
#include "oi_db_driver.h"
#include "oi_db_relation.h"
#include <tuple>

namespace OI::Db
{
// 条件只持有由字段描述生成的 SQL 片段和已绑定的值。空片段表示构造失败。
// Conditions own only SQL fragments generated from field descriptors and their bound values. An empty fragment signals failure.
template <typename C>
class Predicate
{
	template <typename R, typename M>
	friend class Cond;
	friend class TableQuery<C>;
	template <typename, typename, bool, JoinProjection>
	friend class JoinedQuery;

	struct ColumnUse
	{
		size_t iOffset;
		size_t iLength;
		const char* pName;
	};
	std::vector<ColumnUse> m_vColumns;
	std::string m_sSql;
	std::vector<Parameter> m_vParameters;

	Predicate() = default;
	explicit Predicate(std::string sSql)
	    : m_sSql(std::move(sSql))
	{
	}
	Predicate(const char* pColumn, std::string sSuffix)
	    : m_sSql(QuoteName(pColumn))
	{
		m_vColumns.push_back({0, m_sSql.size(), pColumn});
		m_sSql += sSuffix;
	}
	Predicate(const char* pColumn, std::string sSuffix, Parameter stValue)
	    : Predicate(pColumn, std::move(sSuffix))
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
		for (const auto& stUse : m_vColumns)
		{
			stJoined.m_vColumns.push_back({1 + stUse.iOffset, stUse.iLength, stUse.pName});
		}
		const size_t iRightOffset = 1 + m_sSql.size() + std::string_view(pOperator).size();
		for (const auto& stUse : stOther.m_vColumns)
		{
			stJoined.m_vColumns.push_back({iRightOffset + stUse.iOffset, stUse.iLength, stUse.pName});
		}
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

template <typename T>
struct ColumnValue
{
	using Type = T;
};

template <typename T>
struct ColumnValue<std::optional<T>>
{
	using Type = T;
};

template <typename T>
using ColumnValueType = typename ColumnValue<T>::Type;

template <typename V, typename M>
concept DbComparisonValue = (std::is_arithmetic_v<M> && DbNumericParameter<V>) ||
                            (!std::is_arithmetic_v<M> && std::is_convertible_v<const V&, M> && !std::is_null_pointer_v<V> &&
                                (!std::is_arithmetic_v<ColumnValueType<M>> || DbNumericParameter<ColumnValueType<V>> || std::same_as<V, std::nullopt_t>));

template <typename C, typename M>
class FieldArithmetic
{
	template <typename, typename>
	friend class Cond;
	template <typename>
	friend class UpdateSet;
	M C::*m_pMember;
	char m_iOperator;
	Parameter m_stOperand;
	FieldArithmetic(M C::*pMember, char iOperator, Parameter stOperand)
	    : m_pMember(pMember), m_iOperator(iOperator), m_stOperand(std::move(stOperand))
	{
	}
};

template <typename C, typename M>
class Cond
{
	M C::*m_pMember;

	template <typename V>
	std::optional<Parameter> Encode(const Field<C>& stField, const V& stValue) const
	{
		if constexpr (std::is_arithmetic_v<ColumnValueType<M>> && DbNumericParameter<ColumnValueType<V>>)
		{
			// 比较时绑定原始数值，包括有值的 optional 中的数值。
			// Comparisons bind the original number, including an engaged optional.
			return EncodeDbValue(stValue);
		}
		else
		{
			if constexpr (std::is_pointer_v<V> && std::is_same_v<ColumnValueType<M>, std::string>)
			{
				if (!stValue)
				{
					return std::nullopt;
				}
			}
			try
			{
				C stRow{};
				stRow.*m_pMember = stValue;
				return stField.fnEncode(stRow);
			}
			catch (const std::invalid_argument&)
			{
				return std::nullopt;
			}
		}
	}

	template <typename V>
	Predicate<C> Compare(const char* pOperator, const V& stValue) const
	{
		const auto* pField = FindField(m_pMember);
		if (!pField)
		{
			return {};
		}
		auto stBound = Encode(*pField, stValue);
		if (!stBound)
		{
			return {};
		}
		return {pField->pColumn, std::string(pOperator) + "?", std::move(*stBound)};
	}

	template <typename Range>
	Predicate<C> MakeIn(const Range& vValues) const
	{
		const auto* pField = FindField(m_pMember);
		if (!pField)
		{
			return {};
		}
		if (vValues.size() == 0)
		{
			return Predicate<C>("0=1");
		}
		Predicate<C> stFilter(pField->pColumn, " IN (");
		stFilter.m_vParameters.reserve(vValues.size());
		for (const auto& stValue : vValues)
		{
			auto stBound = Encode(*pField, stValue);
			if (!stBound)
			{
				return {};
			}
			stFilter.m_sSql += stFilter.m_vParameters.empty() ? "?" : ",?";
			stFilter.m_vParameters.push_back(std::move(*stBound));
		}
		stFilter.m_sSql += ")";
		return stFilter;
	}

  public:
	template <DbNumericParameter V>
	    requires(std::is_arithmetic_v<M> && !std::same_as<M, bool> && !std::same_as<V, bool>)
	[[nodiscard]] FieldArithmetic<C, M> operator+(V stValue) const
	{
		return {m_pMember, '+', EncodeDbValue(stValue)};
	}
	template <DbNumericParameter V>
	    requires(std::is_arithmetic_v<M> && !std::same_as<M, bool> && !std::same_as<V, bool>)
	[[nodiscard]] FieldArithmetic<C, M> operator-(V stValue) const
	{
		return {m_pMember, '-', EncodeDbValue(stValue)};
	}
	explicit Cond(M C::*pMember)
	    : m_pMember(pMember)
	{
	}

	[[nodiscard]] Predicate<C> IsNull() const
	{
		const char* pColumn = ColumnOf(m_pMember);
		if (!pColumn)
		{
			return {};
		}
		return {pColumn, " IS NULL"};
	}
	[[nodiscard]] Predicate<C> IsNotNull() const
	{
		const char* pColumn = ColumnOf(m_pMember);
		if (!pColumn)
		{
			return {};
		}
		return {pColumn, " IS NOT NULL"};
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
	template <DbComparisonValue<M> V>
	[[nodiscard]] Predicate<C> In(const std::vector<V>& vValues) const
	{
		return MakeIn(vValues);
	}
	template <DbComparisonValue<M> V = M>
	[[nodiscard]] Predicate<C> In(std::initializer_list<V> vValues) const
	{
		return MakeIn(vValues);
	}
	[[nodiscard]] Predicate<C> StartsWith(const std::string& sPrefix) const
	    requires std::same_as<ColumnValueType<M>, std::string>
	{
		return MatchLiteral(sPrefix, false, true);
	}
	[[nodiscard]] Predicate<C> Contains(const std::string& sText) const
	    requires std::same_as<ColumnValueType<M>, std::string>
	{
		return MatchLiteral(sText, true, true);
	}
	[[nodiscard]] Predicate<C> EndsWith(const std::string& sSuffix) const
	    requires std::same_as<ColumnValueType<M>, std::string>
	{
		return MatchLiteral(sSuffix, true, false);
	}

  private:
	Predicate<C> MatchLiteral(const std::string& sText, bool bLeadingWildcard, bool bTrailingWildcard) const
	{
		const char* pName = ColumnOf(m_pMember);
		if (!pName)
		{
			return {};
		}
		std::string sPattern;
		if (bLeadingWildcard)
		{
			sPattern += '%';
		}
		for (const char iChar : sText)
		{
			if (iChar == '%' || iChar == '_' || iChar == '!')
			{
				sPattern += '!';
			}
			sPattern += iChar;
		}
		if (bTrailingWildcard)
		{
			sPattern += '%';
		}
		return {pName, " LIKE ? ESCAPE '!'", std::move(sPattern)};
	}
};

template <typename C, typename M>
bool AppendPickedName(std::vector<std::string>& vNames, M C::*pMember)
{
	const Field<C>* pField = FindField(pMember);
	if (!pField)
	{
		return false;
	}
	const std::string sName = pField->pColumn;
	if (std::find(vNames.begin(), vNames.end(), sName) != vNames.end())
	{
		return false;
	}
	vNames.push_back(sName);
	return true;
}

// 成员指针换成列名，按传入顺序。不是数据库字段或重复时返回 false。
// Resolve member pointers to column names in input order. Return false for duplicates or unmapped members.
template <typename C, typename... M>
bool PickedNames(std::vector<std::string>& vNames, M C::*... pMembers)
{
	return (AppendPickedName(vNames, pMembers) && ...);
}

// SET 表达式只接受已映射的成员和绑定值。MySQL 按从左到右的顺序赋值，
// 因此表达式不能读取已经被前一项覆盖的列。
// SET expressions only take mapped members and bound values. MySQL assigns
// left-to-right, so an expression cannot read a column already overwritten.
template <typename C>
class UpdateSet
{
	friend class TableQuery<C>;
	Picked m_stAssignments;
	std::vector<std::string> m_vNames;
	bool m_bValid = true;

	template <typename M, typename V>
	static bool FitsNumber(V stValue)
	{
		if constexpr (std::same_as<M, bool>)
		{
			return stValue == 0 || stValue == 1;
		}
		else if constexpr (std::is_floating_point_v<M>)
		{
			const auto dValue = static_cast<double>(stValue);
			return std::isfinite(dValue) && std::abs(dValue) <= (std::numeric_limits<M>::max)();
		}
		else if constexpr (std::is_floating_point_v<V>)
		{
			// 最大 64 位整数转 double 会向上舍入，用二的幂作为开区间上界。
			// Converting the largest 64-bit integer to double rounds up. Use a power of two as the exclusive upper bound.
			const auto dLimit = std::ldexp(1.0, std::numeric_limits<M>::digits);
			const auto dLower = std::is_signed_v<M> ? -dLimit : 0.0;
			return stValue >= dLower && stValue < dLimit && std::trunc(stValue) == stValue;
		}
		else
		{
			using Wide = std::conditional_t<std::is_signed_v<V>, int64_t, uint64_t>;
			return std::in_range<M>(static_cast<Wide>(stValue));
		}
	}

	template <typename M>
	bool Target(M C::*pMember)
	{
		const auto* pField = FindField(pMember);
		if (!m_bValid || !pField || pField->bKey || !AppendPickedName(m_vNames, pMember))
		{
			m_bValid = false;
			return false;
		}
		if (!m_stAssignments.sAssignments.empty())
		{
			m_stAssignments.sAssignments += ",";
		}
		m_stAssignments.sAssignments += QuoteName(pField->pColumn) + "=";
		return true;
	}

  public:
	template <typename M, typename V = M>
	    requires DbComparisonValue<V, M>
	UpdateSet& SetProperty(M C::*pMember, V stValue)
	{
		if constexpr (std::is_arithmetic_v<ColumnValueType<M>> && !std::same_as<V, ColumnValueType<V>>)
		{
			if (!stValue)
			{
				return SetProperty(pMember, std::nullopt);
			}
			return SetProperty(pMember, *stValue);
		}
		if constexpr (std::is_arithmetic_v<ColumnValueType<M>> && DbNumericParameter<V>)
		{
			if (!FitsNumber<ColumnValueType<M>>(stValue))
			{
				m_bValid = false;
				return *this;
			}
		}
		else if constexpr (std::same_as<ColumnValueType<M>, std::string> && std::is_pointer_v<V>)
		{
			if (!stValue)
			{
				m_bValid = false;
				return *this;
			}
		}
		if (Target(pMember))
		{
			C stRow{};
			if constexpr (std::is_arithmetic_v<ColumnValueType<M>> && DbNumericParameter<V>)
			{
				stRow.*pMember = static_cast<ColumnValueType<M>>(stValue);
			}
			else
			{
				stRow.*pMember = static_cast<M>(std::move(stValue));
			}
			try
			{
				m_stAssignments.vParameters.push_back(FindField(pMember)->fnEncode(stRow));
				m_stAssignments.sAssignments += "?";
			}
			catch (const std::invalid_argument&)
			{
				m_bValid = false;
			}
		}
		return *this;
	}
	template <typename M>
	UpdateSet& SetProperty(M C::*pMember, FieldArithmetic<C, M> stExpression)
	{
		const char* pSource = ColumnOf(stExpression.m_pMember);
		if (!pSource || std::find(m_vNames.begin(), m_vNames.end(), pSource) != m_vNames.end())
		{
			m_bValid = false;
		}
		if (Target(pMember))
		{
			m_stAssignments.sAssignments += QuoteName(pSource) + stExpression.m_iOperator + "?";
			m_stAssignments.vParameters.push_back(std::move(stExpression.m_stOperand));
		}
		return *this;
	}
};

template <typename C, typename... M>
class TableProjection;

template <typename C>
class TableQuery
{
	template <typename R>
	friend class TableQuery;

	template <bool Left, typename R, typename... M, typename... N>
	auto Combine(const TableQuery<R>& stOther, std::tuple<M C::*...> stLeftKeys, std::tuple<N R::*...> stRightKeys) const
	{
		static_assert(sizeof...(M) != 0 && sizeof...(M) == sizeof...(N), "Join needs corresponding keys");
		static_assert((((DbNumericParameter<ColumnValueType<M>> && DbNumericParameter<ColumnValueType<N>>) || (std::same_as<ColumnValueType<M>, std::string> && std::same_as<ColumnValueType<N>, std::string>)) && ...),
		    "Join keys must both be numeric or both be strings");
		auto fnNames = [](auto... pMembers)
		{
			return std::array{ColumnOf(pMembers)...};
		};
		const auto vLeft = std::apply(fnNames, stLeftKeys);
		const auto vRight = std::apply(fnNames, stRightKeys);
		std::string sCondition;
		for (size_t iIndex = 0; iIndex < vLeft.size(); ++iIndex)
		{
			if (!vLeft[iIndex] || !vRight[iIndex])
			{
				sCondition.clear();
				break;
			}
			if (!sCondition.empty())
			{
				sCondition += " AND ";
			}
			sCondition += "l." + QuoteName(vLeft[iIndex]) + "=r." + QuoteName(vRight[iIndex]);
		}
		BoundSql stSource;
		if (!sCondition.empty() && m_stClient.SameContext(stOther.m_stClient))
		{
			auto stLeft = m_stPlan.ReadSql("*");
			auto stRight = stOther.m_stPlan.ReadSql("*");
			if (!stLeft.sSql.empty() && !stRight.sSql.empty())
			{
				const char* pJoin = Left ? " LEFT JOIN " : " INNER JOIN ";
				stSource.sSql = " FROM (" + stLeft.sSql + ") AS l" + pJoin + "(" + stRight.sSql + ") AS r ON " + sCondition;
				stSource.vParameters = std::move(stLeft.vParameters);
				stSource.vParameters.insert(stSource.vParameters.end(), std::make_move_iterator(stRight.vParameters.begin()), std::make_move_iterator(stRight.vParameters.end()));
			}
		}
		return JoinedQuery<JoinColumns<C>, JoinColumns<R>, Left>(m_stClient, std::move(stSource), vRight.front());
	}

	Client m_stClient;
	QueryPlan m_stPlan;

	template <typename M>
	TableQuery Sort(M C::*pMember, bool bDescending, bool bAppend) const
	{
		auto stNext = *this;
		stNext.m_stPlan.Sort(ColumnOf(pMember), bDescending, bAppend);
		return stNext;
	}

	static OI::Coro::TaskResult<int32_t> Read(Client stClient, BoundSql stSql, std::vector<C>& vRows, Error& stError)
	{
		Result stResult;
		const int32_t iCode = co_await stClient.Call(std::move(stSql.sSql), std::move(stSql.vParameters), stResult, stError);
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

	static OI::Coro::TaskResult<int32_t> ReadOne(TableQuery stQuery, std::optional<C>& stOutput, Error& stError, int32_t iLimit)
	{
		stQuery.m_stPlan.Limit(iLimit);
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
		if (stResult.vRows.size() > 1)
		{
			stError.sStage = "multiple_rows";
			co_return OI_ERR_EXIST;
		}
		if (stResult.vRows.empty())
		{
			stOutput.reset();
			co_return OI_OK;
		}
		C stRow{};
		if (!stRow.FromDbMap(stResult.vRows.front().mCells))
		{
			stError.sStage = "decode_row";
			co_return OI_ERR_DECODE;
		}
		stOutput = std::move(stRow);
		co_return OI_OK;
	}

	template <typename M>
	static bool Writable(M C::*pMember)
	{
		const auto* pField = FindField(pMember);
		return pField && !pField->bKey;
	}

  public:
	TableQuery(Client stClient, std::string sTable)
	    : m_stClient(std::move(stClient)), m_stPlan(std::move(sTable))
	{
	}
	TableQuery(Client stClient, const std::string& sDatabase, const std::string& sTable)
	    : m_stClient(std::move(stClient)), m_stPlan(sDatabase, sTable)
	{
	}

	[[nodiscard]] TableQuery Where(Predicate<C> stPredicate) const
	{
		auto stNext = *this;
		stNext.m_stPlan.Filter(std::move(stPredicate.m_sSql), std::move(stPredicate.m_vParameters));
		return stNext;
	}
	template <typename M>
	[[nodiscard]] TableQuery OrderBy(M C::*pMember) const
	{
		return Sort(pMember, false, false);
	}
	template <typename M>
	[[nodiscard]] TableQuery OrderByDescending(M C::*pMember) const
	{
		return Sort(pMember, true, false);
	}
	template <typename M>
	[[nodiscard]] TableQuery ThenBy(M C::*pMember) const
	{
		return Sort(pMember, false, true);
	}
	template <typename M>
	[[nodiscard]] TableQuery ThenByDescending(M C::*pMember) const
	{
		return Sort(pMember, true, true);
	}
	[[nodiscard]] TableQuery ForUpdate() const
	{
		auto stNext = *this;
		stNext.m_stPlan.m_bValid = m_stPlan.m_bValid && m_stClient.HasTransactionContext();
		stNext.m_stPlan.m_bForUpdate = true;
		return stNext;
	}
	[[nodiscard]] TableQuery Take(int32_t iCount) const
	{
		auto stNext = *this;
		stNext.m_stPlan.Limit(iCount);
		return stNext;
	}
	[[nodiscard]] TableQuery Skip(int32_t iCount) const
	{
		auto stNext = *this;
		stNext.m_stPlan.Offset(iCount);
		return stNext;
	}
	[[nodiscard]] BoundSql ToSql() const
	{
		return m_stPlan.ReadSql(C::DbColumnList());
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ToList(std::vector<C>& vRows, Error& stError) const
	{
		auto stSql = ToSql();
		if (stSql.sSql.empty())
		{
			return QueryPlan::Invalid(stError);
		}
		return Read(m_stClient, std::move(stSql), vRows, stError);
	}
	[[nodiscard]] BoundSql ToCountSql() const
	{
		return QueryPlan::CountSql(m_stPlan.ReadSql("1", false));
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Count(uint64_t& iCount, Error& stError) const
	{
		return QueryPlan::ReadAggregate(m_stClient, ToCountSql(), iCount, stError);
	}
	[[nodiscard]] BoundSql ToAnySql() const
	{
		return QueryPlan::AnySql(m_stPlan.ReadSql("1", false));
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> Any(bool& bFound, Error& stError) const
	{
		return QueryPlan::ReadAggregate(m_stClient, ToAnySql(), bFound, stError);
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> FirstOrDefault(std::optional<C>& stOutput, Error& stError) const
	{
		return ReadOne(*this, stOutput, stError, 1);
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> SingleOrDefault(std::optional<C>& stOutput, Error& stError) const
	{
		return ReadOne(*this, stOutput, stError, 2);
	}
	template <typename R, typename M, typename N>
	[[nodiscard]] auto Join(const TableQuery<R>& stOther, M C::*pLeft, N R::*pRight) const
	{
		return Combine<false>(stOther, std::make_tuple(pLeft), std::make_tuple(pRight));
	}
	template <typename R, typename... M, typename... N>
	[[nodiscard]] auto Join(const TableQuery<R>& stOther, std::tuple<M C::*...> stLeft, std::tuple<N R::*...> stRight) const
	{
		return Combine<false>(stOther, stLeft, stRight);
	}
	template <typename R, typename M, typename N>
	[[nodiscard]] auto LeftJoin(const TableQuery<R>& stOther, M C::*pLeft, N R::*pRight) const
	{
		return Combine<true>(stOther, std::make_tuple(pLeft), std::make_tuple(pRight));
	}
	template <typename R, typename... M, typename... N>
	[[nodiscard]] auto LeftJoin(const TableQuery<R>& stOther, std::tuple<M C::*...> stLeft, std::tuple<N R::*...> stRight) const
	{
		return Combine<true>(stOther, stLeft, stRight);
	}
	template <typename M>
	[[nodiscard]] GroupQuery<C, M> GroupBy(M C::*pMember) const
	{
		return GroupQuery<C, M>(m_stClient, m_stPlan.ReadSql("*"), pMember);
	}
	template <typename... M>
	    requires(sizeof...(M) > 0)
	[[nodiscard]] TableProjection<C, M...> Select(M C::*... pMembers) const;

	template <typename... M>
	    requires(sizeof...(M) > 0)
	[[nodiscard]] BoundSql ToUpdateSql(const C& stValues, M C::*... pMembers) const
	{
		Picked stAssignments;
		try
		{
			if (!(Writable(pMembers) && ...) || Pick(stValues, stAssignments, pMembers...) != OI_OK)
			{
				return {};
			}
		}
		catch (const std::invalid_argument&)
		{
			return {};
		}
		return m_stPlan.WriteSql(&stAssignments);
	}
	template <typename... M>
	    requires(sizeof...(M) > 0)
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ExecuteUpdate(const C& stValues, uint64_t& iAffected, Error& stError, M C::*... pMembers) const
	{
		return QueryPlan::Write(m_stClient, ToUpdateSql(stValues, pMembers...), iAffected, stError);
	}
	[[nodiscard]] BoundSql ToDeleteSql() const
	{
		return m_stPlan.WriteSql(nullptr);
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ExecuteDelete(uint64_t& iAffected, Error& stError) const
	{
		return QueryPlan::Write(m_stClient, ToDeleteSql(), iAffected, stError);
	}
	[[nodiscard]] BoundSql ToUpdateSql(const UpdateSet<C>& stSetters) const
	{
		if (!stSetters.m_bValid || stSetters.m_vNames.empty())
		{
			return {};
		}
		return m_stPlan.WriteSql(&stSetters.m_stAssignments);
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ExecuteUpdate(const UpdateSet<C>& stSetters, uint64_t& iAffected, Error& stError) const
	{
		return QueryPlan::Write(m_stClient, ToUpdateSql(stSetters), iAffected, stError);
	}
};

template <typename C>
TableQuery<C> Client::Set(std::string sTable) const
{
	return TableQuery<C>(*this, std::move(sTable));
}

template <typename C>
TableQuery<C> Client::Set(std::string sDatabase, std::string sTable) const
{
	return TableQuery<C>(*this, sDatabase, sTable);
}

template <typename C, typename... M>
class TableProjection
{
	friend class TableQuery<C>;

	using Tuple = std::tuple<M...>;
	using First = std::tuple_element_t<0, Tuple>;
	// 模板输出不使用 vector<bool>。单个布尔列沿用框架约定输出 0/1。
	// Avoid vector<bool> in template results. A single Boolean column returns 0 or 1 by convention.
	using Value = std::conditional_t<sizeof...(M) == 1, std::conditional_t<std::same_as<First, bool>, int32_t, First>, Tuple>;
	Client m_stClient;
	BoundSql m_stSql;
	std::tuple<M C::*...> m_stMembers;
	std::array<const Field<C>*, sizeof...(M)> m_vFields;

	TableProjection(Client stClient, BoundSql stSql, M C::*... pMembers)
	    : m_stClient(std::move(stClient)), m_stSql(std::move(stSql)), m_stMembers(pMembers...), m_vFields{FindField(pMembers)...}
	{
	}

	template <size_t... I>
	Value Extract(C& stRow, std::index_sequence<I...>) const
	{
		return Value{std::move(stRow.*std::get<I>(m_stMembers))...};
	}

	template <typename Output>
	static OI::Coro::TaskResult<int32_t> Read(TableProjection stProjection, std::vector<Output>& vOutput, Error& stError)
	{
		if (stProjection.m_stSql.sSql.empty())
		{
			stError = {};
			stError.sStage = "build_statement";
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		Result stResult;
		const int32_t iCode = co_await stProjection.m_stClient.Call(std::move(stProjection.m_stSql.sSql), std::move(stProjection.m_stSql.vParameters), stResult, stError);
		if (iCode != OI_OK)
		{
			co_return iCode;
		}
		std::vector<Output> vDecoded;
		vDecoded.reserve(stResult.vRows.size());
		for (const auto& stRaw : stResult.vRows)
		{
			if constexpr (!std::same_as<Output, Value>)
			{
				const auto it = stRaw.mCells.find(stProjection.m_vFields.front()->pColumn);
				if (it != stRaw.mCells.end() && !it->second)
				{
					vDecoded.emplace_back(std::nullopt);
					continue;
				}
			}
			C stRow{};
			for (const auto* pField : stProjection.m_vFields)
			{
				const auto it = stRaw.mCells.find(pField->pColumn);
				if (it == stRaw.mCells.end() || !pField->Decode(it->second, stRow))
				{
					stError.sStage = "decode_row";
					co_return OI_ERR_DECODE;
				}
			}
			vDecoded.push_back(stProjection.Extract(stRow, std::index_sequence_for<M...>{}));
		}
		vOutput = std::move(vDecoded);
		co_return OI_OK;
	}

  public:
	[[nodiscard]] BoundSql ToSql() const
	{
		return m_stSql;
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ToList(std::vector<Value>& vOutput, Error& stError) const
	{
		return Read(*this, vOutput, stError);
	}
	[[nodiscard]] OI::Coro::TaskResult<int32_t> ToList(std::vector<std::optional<First>>& vOutput, Error& stError) const
	    requires(sizeof...(M) == 1)
	{
		return Read(*this, vOutput, stError);
	}
};

template <typename C>
template <typename... M>
    requires(sizeof...(M) > 0)
TableProjection<C, M...> TableQuery<C>::Select(M C::*... pMembers) const
{
	std::vector<std::string> vNames;
	std::string sColumns;
	if (PickedNames(vNames, pMembers...))
	{
		for (const auto& sName : vNames)
		{
			if (!sColumns.empty())
			{
				sColumns += ",";
			}
			sColumns += QuoteName(sName);
		}
	}
	return TableProjection<C, M...>(m_stClient, m_stPlan.ReadSql(sColumns), pMembers...);
}
}
