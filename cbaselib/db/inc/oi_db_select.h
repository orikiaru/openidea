#pragma once
#include "oi_db_query.h"
#include <typeindex>

namespace OI::Db
{
// 每个查询块有独立作用域。AsTable 在后续关联或筛选前结束当前作用域。
// A select block has one scope. AsTable closes it before a later join or filter.
class SqlSelect
{
	using SourceId = std::shared_ptr<const std::string>;
	struct Part
	{
		BoundSql stSql;
		std::vector<SourceId> vSources;
		void Append(const Part& stOther);
	};

  public:
	class Source;
	template <typename T>
	class Alias;
	template <typename T>
	class Expr
	{
		friend class SqlSelect;
		friend class Source;
		template <typename>
		friend class Expr;
		Part m_stPart;
		explicit Expr(Part stPart)
		    : m_stPart(std::move(stPart))
		{
		}
		template <typename U>
		Expr<bool> Compare(const char* pOperator, const Expr<U>& stOther) const
		{
			static_assert(std::same_as<T, U> || (std::is_arithmetic_v<T> && std::is_arithmetic_v<U>));
			return Expr<bool>(Combine("(", m_stPart, pOperator, stOther.m_stPart, ")"));
		}

	  public:
		Alias<T> As(std::string sName) const
		{
			return Alias<T>(m_stPart, std::move(sName));
		}
		template <typename U>
		Expr<bool> operator==(const Expr<U>& stOther) const
		{
			return Compare(" = ", stOther);
		}
		template <typename U>
		Expr<bool> operator!=(const Expr<U>& stOther) const
		{
			return Compare(" <> ", stOther);
		}
		template <typename U>
		Expr<bool> operator<(const Expr<U>& stOther) const
		{
			return Compare(" < ", stOther);
		}
		template <typename U>
		Expr<bool> operator<=(const Expr<U>& stOther) const
		{
			return Compare(" <= ", stOther);
		}
		template <typename U>
		Expr<bool> operator>(const Expr<U>& stOther) const
		{
			return Compare(" > ", stOther);
		}
		template <typename U>
		Expr<bool> operator>=(const Expr<U>& stOther) const
		{
			return Compare(" >= ", stOther);
		}
		Expr<bool> operator&&(const Expr<bool>& stOther) const
		    requires std::same_as<T, bool>
		{
			return Compare(" AND ", stOther);
		}
		Expr<bool> operator||(const Expr<bool>& stOther) const
		    requires std::same_as<T, bool>
		{
			return Compare(" OR ", stOther);
		}
		Expr<bool> IsNull() const
		{
			return Expr<bool>(Wrap("(", m_stPart, " IS NULL)"));
		}
	};

  private:
	struct Item
	{
		Part stValue;
		// 副本共享这个投影的身份。仅使用相同的名称无法复用该身份。
		// Copies share this projection's identity. Reusing the spelling does not.
		std::shared_ptr<const std::string> pName;
	};

  public:
	template <typename T>
	class Alias
	{
		friend class SqlSelect;
		friend class Expr<T>;
		friend class Source;
		Item m_stItem;
		Alias(Part stValue, std::string sName)
		    : m_stItem{std::move(stValue), std::make_shared<const std::string>(std::move(sName))}
		{
		}
	};

	class Source
	{
		friend class SqlSelect;
		SourceId m_pAlias;
		BoundSql m_stSql;
		std::type_index m_stType;
		std::vector<Item> m_vColumns;
		Source(std::string sAlias, BoundSql stSql, std::type_index stType);
		Part Reference(const char* pColumn) const;

	  public:
		template <typename C, typename M>
		Expr<ColumnValueType<M>> Col(M C::*pMember) const
		{
			const auto* pName = m_stType == typeid(C) ? ColumnOf(pMember) : nullptr;
			return Expr<ColumnValueType<M>>(Reference(pName));
		}
		template <typename T>
		Expr<T> Col(const Alias<T>& stAlias) const
		{
			for (const auto& stColumn : m_vColumns)
			{
				if (stColumn.pName && stColumn.pName == stAlias.m_stItem.pName)
				{
					return Expr<T>(Reference(stColumn.pName->c_str()));
				}
			}
			return Expr<T>(Part{});
		}
	};

	template <typename C>
	static Source Table(std::string sAlias, std::string sTable = C::DbTableName())
	{
		BoundSql stSql;
		if (ValidTableName(sTable))
		{
			stSql.sSql = QuoteName(sTable);
		}
		return Source(std::move(sAlias), std::move(stSql), typeid(C));
	}
	template <typename C>
	static Source Table(std::string sAlias, const std::string& sDatabase, const std::string& sTable)
	{
		BoundSql stSql;
		if (ValidTableName(sDatabase) && ValidTableName(sTable))
		{
			stSql.sSql = QuoteName(sDatabase) + "." + QuoteName(sTable);
		}
		return Source(std::move(sAlias), std::move(stSql), typeid(C));
	}

	template <typename T>
	    requires(DbNumericParameter<T> || std::same_as<T, std::string>)
	static Expr<T> Value(T stValue)
	{
		return Expr<T>(Part{{"?", {EncodeDbValue(stValue)}}, {}});
	}
	static Expr<std::string> Value(const char* pText)
	{
		if (!pText)
		{
			return Expr<std::string>(Part{});
		}
		return Value(std::string(pText));
	}
	template <typename T>
	static Expr<T> Null()
	{
		return Expr<T>(Part{{"NULL", {}}, {}});
	}
	template <typename A, typename B>
	static Expr<std::string> Concat(const Expr<A>& stLeft, const Expr<B>& stRight)
	{
		return Expr<std::string>(Combine("CONCAT(", stLeft.m_stPart, ",", stRight.m_stPart, ")"));
	}
	template <typename T>
	static Expr<T> CaseWhen(const Expr<bool>& stTest, const Expr<T>& stThen, const Expr<T>& stElse)
	{
		auto stCase = Combine("CASE WHEN ", stTest.m_stPart, " THEN ", stThen.m_stPart, "");
		return Expr<T>(Combine("", stCase, " ELSE ", stElse.m_stPart, " END"));
	}
	template <typename T>
	static Expr<T> Coalesce(const Expr<T>& stValue, const Expr<T>& stDefault)
	{
		return Expr<T>(Combine("COALESCE(", stValue.m_stPart, ",", stDefault.m_stPart, ")"));
	}
	static Expr<uint64_t> Length(const Expr<std::string>& stValue);
	static Expr<std::string> Substr(const Expr<std::string>& stValue, int32_t iStart, uint32_t iLength);
	static Expr<uint64_t> UnixTimestamp(const Expr<std::string>& stValue);
	static Expr<bool> JsonValid(const Expr<std::string>& stValue);
	static Expr<std::string> JsonExtract(const Expr<std::string>& stValue, std::string sPath);
	static Expr<std::string> JsonUnquote(const Expr<std::string>& stValue);
	static Expr<uint64_t> Count();
	template <typename T>
	static Expr<uint64_t> CountDistinct(const Expr<T>& stValue)
	{
		return Expr<uint64_t>(Wrap("COUNT(DISTINCT ", stValue.m_stPart, ")"));
	}
	template <DbNumericParameter T>
	static Expr<T> Sum(const Expr<T>& stValue)
	{
		return Expr<T>(Wrap("SUM(", stValue.m_stPart, ")"));
	}
	static Expr<uint64_t> CountIf(const Expr<bool>& stCondition);

	explicit SqlSelect(const Source& stFrom);
	SqlSelect Join(const Source& stTable, const Expr<bool>& stOn) const;
	SqlSelect LeftJoin(const Source& stTable, const Expr<bool>& stOn) const;
	SqlSelect Where(const Expr<bool>& stCondition) const;
	SqlSelect Distinct() const;
	template <typename T>
	SqlSelect OrderBy(const Expr<T>& stValue, bool bDescending = false) const
	{
		return Order(stValue.m_stPart, bDescending);
	}
	template <typename T>
	SqlSelect GroupBy(const Expr<T>& stValue) const
	{
		auto stNext = *this;
		stNext.m_bValid = m_bValid && !m_stLimit;
		stNext.m_vGroups.push_back(stValue.m_stPart);
		return stNext;
	}
	SqlSelect Take(uint64_t iCount) const;
	SqlSelect MaxExecutionTime(uint32_t iMilliseconds) const;
	template <typename... T>
	    requires(sizeof...(T) > 0)
	SqlSelect Select(const Alias<T>&... stItems) const
	{
		auto stNext = *this;
		stNext.m_vItems = {stItems.m_stItem...};
		return stNext;
	}
	Source AsTable(std::string sAlias) const;
	Expr<bool> Exists() const;
	BoundSql ToSql() const;

  private:
	Part m_stFrom;
	std::vector<SourceId> m_vLocal;
	std::vector<Item> m_vItems;
	std::vector<Part> m_vFilters;
	std::vector<Part> m_vGroups;
	std::vector<Part> m_vOrders;
	std::optional<uint64_t> m_stLimit;
	uint32_t m_iMilliseconds = 0;
	bool m_bDistinct = false;
	bool m_bValid = true;
	static Part Wrap(const char* pPrefix, Part stValue, const char* pSuffix);
	static Part Combine(const char* pPrefix, Part stLeft, const char* pSeparator, const Part& stRight, const char* pSuffix);
	SqlSelect AddJoin(const Source& stTable, const Expr<bool>& stOn, const char* pKind) const;
	SqlSelect Order(Part stValue, bool bDescending) const;
	Part Build(bool bExists) const;
};
}
