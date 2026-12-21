#pragma once
#include "oi_bytes_stream.h"
#include "oi_db.h"
#include "oi_errno.h"
#include <algorithm>
#include <array>
#include <charconv>
#include <cmath>
#include <initializer_list>
#include <limits>
#include <map>
#include <system_error>
#include <type_traits>
#include <utility>

namespace OI::Db
{
// 数值列按 MySQL 以文本取回的十进制写回。空文本、空白、正号和尾随字符都拒绝。
// Write numeric columns back using MySQL's decimal text. Reject empty values, whitespace, leading plus signs and trailing characters.
template <typename T>
bool FromDbInteger(const std::string& sBytes, T& stOutput)
{
	static_assert(std::is_integral_v<T> && !std::is_same_v<T, bool>);
	if (sBytes.empty())
	{
		return false;
	}
	const char* pBegin = sBytes.data();
	const char* pEnd = pBegin + sBytes.size();
	if constexpr (std::is_signed_v<T>)
	{
		int64_t iValue = 0;
		const std::from_chars_result stParsed = std::from_chars(pBegin, pEnd, iValue);
		if (stParsed.ec != std::errc() || stParsed.ptr != pEnd)
		{
			return false;
		}
		if constexpr (!std::is_same_v<T, int64_t>)
		{
			if (iValue < (std::numeric_limits<T>::min)() || iValue > (std::numeric_limits<T>::max)())
			{
				return false;
			}
		}
		stOutput = static_cast<T>(iValue);
		return true;
	}
	else
	{
		uint64_t iValue = 0;
		const std::from_chars_result stParsed = std::from_chars(pBegin, pEnd, iValue);
		if (stParsed.ec != std::errc() || stParsed.ptr != pEnd)
		{
			return false;
		}
		if constexpr (!std::is_same_v<T, uint64_t>)
		{
			if (iValue > static_cast<uint64_t>((std::numeric_limits<T>::max)()))
			{
				return false;
			}
		}
		stOutput = static_cast<T>(iValue);
		return true;
	}
}

inline bool FromDbBool(const std::string& sBytes, bool& bOutput)
{
	if (sBytes.size() == 1 && sBytes[0] == static_cast<uint8_t>('0'))
	{
		bOutput = false;
		return true;
	}
	if (sBytes.size() == 1 && sBytes[0] == static_cast<uint8_t>('1'))
	{
		bOutput = true;
		return true;
	}
	return false;
}

template <typename T>
bool FromDbReal(const std::string& sBytes, T& stOutput)
{
	static_assert(std::is_same_v<T, float> || std::is_same_v<T, double>);
	if (sBytes.empty())
	{
		return false;
	}
	const char* pBegin = sBytes.data();
	const char* pEnd = pBegin + sBytes.size();
	T stValue = 0;
	const auto stParsed = std::from_chars(pBegin, pEnd, stValue, std::chars_format::general);
	if (stParsed.ptr != pEnd)
	{
		return false;
	}
	if constexpr (std::is_same_v<T, float>)
	{
		// 保留旧接口对极小有限 double 舍入到带符号零的行为。
		// Preserve the legacy rounding of tiny finite doubles to signed zero.
		if (stParsed.ec == std::errc::result_out_of_range)
		{
			double dTiny = 0;
			if (FromDbReal(sBytes, dTiny) && std::abs(dTiny) <= std::numeric_limits<float>::denorm_min() / 2.0)
			{
				stOutput = std::signbit(dTiny) ? -0.0f : 0.0f;
				return true;
			}
		}
	}
	if (stParsed.ec != std::errc() || !std::isfinite(stValue))
	{
		return false;
	}
	stOutput = stValue;
	return true;
}

inline bool ParseDbDouble(const std::string& sBytes, double& dOutput)
{
	return FromDbReal(sBytes, dOutput);
}

inline bool FromDbText(const std::string& sBytes, std::string& sOutput)
{
	sOutput = sBytes;
	return true;
}

inline bool FromDbText(const std::string& sBytes, ::OI::Base::Bytes& stOutput)
{
	stOutput = ::OI::Base::Bytes(sBytes.empty() ? nullptr : sBytes.data(), sBytes.size());
	return true;
}

// 头一层的 vector、map、rpcdata 不拆列。blob 是这条值自己的 PB：序号固定为 0。
// 所有类型均为一条完整字段，空容器也带数量头。
// Store each top-level vector, map or rpcdata in one column as a PB blob with field number 0.
// Every value encodes a complete field, including a count header for empty containers.
template <typename T>
std::string ToDbBlob(const T& stValue)
{
	::OI::Base::BytesStream stStream;
	stStream.WritePb(0, stValue);
	if (stStream.Size() == 0)
	{
		return {};
	}
	return std::string(stStream.Data(), stStream.Size());
}

template <typename T>
bool FromDbBlob(const std::string& sBytes, T& stOutput)
{
	try
	{
		::OI::Base::BytesStream stStream(sBytes.empty() ? nullptr : sBytes.data(), sBytes.size());
		T stDecoded{};
		uint32_t iSequence = 0;
		uint32_t iSize = 0;
		stStream.ReadPbHeader(iSequence, iSize);
		if (iSequence != 0)
		{
			return false;
		}
		stStream.ReadPb(iSize, stDecoded);
		if (stStream.RemainSize() != 0)
		{
			return false;
		}
		stOutput = std::move(stDecoded);
		return true;
	}
	catch (const ::OI::Base::ParserException&)
	{
		return false;
	}
}

// 头一层字段按类型绑定：整数、bool 绑成 int64_t / uint64_t，浮点绑成 double，
// string 和 Bytes 原样，vector、map、rpcdata 收成 PB blob。
// Bind top-level integers and booleans as int64_t or uint64_t and floating-point values as double.
// Keep string and Bytes unchanged and encode vectors, maps and rpcdata as PB blobs.
template <typename M>
Parameter EncodeDbValue(const M& stValue)
{
	if constexpr (std::is_same_v<M, bool>)
	{
		return stValue;
	}
	else if constexpr (std::is_integral_v<M> && std::is_signed_v<M>)
	{
		return static_cast<int64_t>(stValue);
	}
	else if constexpr (std::is_integral_v<M>)
	{
		return static_cast<uint64_t>(stValue);
	}
	else if constexpr (std::is_floating_point_v<M>)
	{
		return static_cast<double>(stValue);
	}
	else if constexpr (std::is_same_v<M, std::string>)
	{
		return stValue;
	}
	else if constexpr (std::is_same_v<M, ::OI::Base::Bytes>)
	{
		return Parameter::Binary(std::string(stValue.Data(), stValue.Size()));
	}
	else
	{
		return Parameter::Binary(ToDbBlob(stValue));
	}
}

template <typename M>
bool DecodeDbValue(const std::string& sBytes, M& stOutput)
{
	if constexpr (std::is_same_v<M, bool>)
	{
		return FromDbBool(sBytes, stOutput);
	}
	else if constexpr (std::is_integral_v<M>)
	{
		return FromDbInteger(sBytes, stOutput);
	}
	else if constexpr (std::is_floating_point_v<M>)
	{
		return FromDbReal(sBytes, stOutput);
	}
	else if constexpr (std::is_same_v<M, std::string> || std::is_same_v<M, ::OI::Base::Bytes>)
	{
		return FromDbText(sBytes, stOutput);
	}
	else
	{
		return FromDbBlob(sBytes, stOutput);
	}
}

template <typename T>
bool DecodeDbCell(const std::optional<std::string>& stCell, T& stOutput)
{
	return stCell && DecodeDbValue(*stCell, stOutput);
}

template <typename T>
bool DecodeDbCell(const std::optional<std::string>& stCell, std::optional<T>& stOutput)
{
	if (!stCell)
	{
		stOutput.reset();
		return true;
	}
	T stValue{};
	if (!DecodeDbValue(*stCell, stValue))
	{
		return false;
	}
	stOutput = std::move(stValue);
	return true;
}

template <typename T>
Parameter EncodeDbValue(const std::optional<T>& stValue)
{
	if (!stValue)
	{
		return nullptr;
	}
	return EncodeDbValue(*stValue);
}

// 只读结果的别名独立于表元数据和 RPC 线上格式。
// Read-only result aliases are independent of table metadata and the RPC wire format.
template <typename C>
class RowMapping
{
  public:
	struct Column
	{
		std::string sName;
		std::function<bool(const std::optional<std::string>&, C&)> fnDecode;

		template <typename M>
		Column(std::string sAlias, M C::*pMember)
		    : sName(std::move(sAlias))
		{
			if (sName.empty() || !pMember)
			{
				throw std::invalid_argument("invalid result column");
			}
			fnDecode = [pMember](const std::optional<std::string>& stCell, C& stRow)
			{
				return DecodeDbCell(stCell, stRow.*pMember);
			};
		}
	};

	explicit RowMapping(std::initializer_list<Column> vColumns)
	    : m_vColumns(vColumns)
	{
		if (m_vColumns.empty())
		{
			throw std::invalid_argument("empty result mapping");
		}
		for (size_t iIndex = 0; iIndex < m_vColumns.size(); ++iIndex)
		{
			for (size_t iPrior = 0; iPrior < iIndex; ++iPrior)
			{
				if (m_vColumns[iIndex].sName == m_vColumns[iPrior].sName)
				{
					throw std::invalid_argument("duplicate result column");
				}
			}
		}
	}

	C operator()(const Row& stRow) const
	{
		C stOutput{};
		for (const auto& stColumn : m_vColumns)
		{
			const auto it = stRow.mCells.find(stColumn.sName);
			if (it == stRow.mCells.end())
			{
				throw RowDecodeError(stRow.pSource.get(), stColumn.sName, "missing");
			}
			if (!stColumn.fnDecode(it->second, stOutput))
			{
				throw RowDecodeError(stRow.pSource.get(), stColumn.sName, it->second ? "invalid" : "null");
			}
		}
		return stOutput;
	}

  private:
	friend class Client;
	std::vector<Column> m_vColumns;

	static OI::Coro::TaskResult<int32_t> Read(Client stClient, BoundSql stSql, RowMapping stMapping, std::vector<C>& vRows, Error& stError)
	{
		if (stSql.sSql.empty() || stSql.stExpectedAffected)
		{
			stError = {};
			stError.sStage = "build_statement";
			co_return OI_ERR_INVALID_ARGUMENT;
		}
		Result stResult;
		const auto iCode = co_await stClient.Call(std::move(stSql.sSql), std::move(stSql.vParameters), stResult, stError);
		if (iCode != OI_OK)
		{
			co_return iCode;
		}
		co_return stResult.DecodeRows(vRows, stError, std::move(stMapping));
	}
};

template <typename C>
OI::Coro::TaskResult<int32_t> Client::QueryRows(BoundSql stSql, RowMapping<C> stMapping, std::vector<C>& vRows, Error& stError) const
{
	return RowMapping<C>::Read(*this, std::move(stSql), std::move(stMapping), vRows, stError);
}

// 建表时的默认列类型，和 EncodeDbValue 的绑定对应。string、Bytes 按字节存，
// vector、map、rpcdata 的 PB blob 也是 LONGBLOB；要别的类型由协议写 [dbtype]。
// Default column types match EncodeDbValue bindings. Store string and Bytes as raw bytes.
// PB blobs for vectors, maps and rpcdata also use LONGBLOB. Override with [dbtype] in the protocol.
template <typename M>
constexpr const char* DefaultSqlType()
{
	if constexpr (std::is_same_v<M, bool>)
	{
		return "TINYINT";
	}
	else if constexpr (std::is_integral_v<M>)
	{
		constexpr bool bSigned = std::is_signed_v<M>;
		if constexpr (sizeof(M) == 1)
		{
			return bSigned ? "TINYINT" : "TINYINT UNSIGNED";
		}
		else if constexpr (sizeof(M) == 2)
		{
			return bSigned ? "SMALLINT" : "SMALLINT UNSIGNED";
		}
		else if constexpr (sizeof(M) == 4)
		{
			return bSigned ? "INT" : "INT UNSIGNED";
		}
		else
		{
			static_assert(sizeof(M) == 8);
			return bSigned ? "BIGINT" : "BIGINT UNSIGNED";
		}
	}
	else if constexpr (std::is_floating_point_v<M>)
	{
		return "DOUBLE";
	}
	else
	{
		return "LONGBLOB";
	}
}

// 同一行的字段使用统一描述，遍历不再展开异构 tuple。
// Use one descriptor format for all fields of a row to avoid expanding heterogeneous tuples during traversal.
template <typename C>
struct Field
{
	const char* pColumn;
	Parameter (*fnEncode)(const C&);
	bool (*fnDecode)(const std::string&, C&);
	const char* pSqlType;
	bool bKey;
	bool bAutoIncrement = false;
	const char* pSqlDefault = "";
	void (*fnSetNull)(C&) = nullptr;

	bool Decode(const std::optional<std::string>& stCell, C& stRow) const
	{
		if (stCell)
		{
			return fnDecode(*stCell, stRow);
		}
		if (!fnSetNull)
		{
			return false;
		}
		fnSetNull(stRow);
		return true;
	}
};

template <typename C>
constexpr size_t FieldCount()
{
	return C::DbFieldCount;
}

// Insert 和 Upsert 把自增字段的零值绑成 SQL NULL，显式 ID 保留原始整型精度。
// Insert and Upsert bind zero in an auto-increment field as SQL NULL. Explicit IDs retain their full integer precision.
inline Parameter InsertParameter(Parameter stValue, bool bAutoIncrement)
{
	if (bAutoIncrement && ((stValue.is_signed() && stValue.iSigned == 0) || (stValue.is_unsigned() && stValue.iUnsigned == 0)))
	{
		return nullptr;
	}
	return stValue;
}

template <typename C>
void AppendRowParameters(const C& stRow, std::vector<Parameter>& vParameters)
{
	for (const auto& stField : C::DbFields())
	{
		vParameters.push_back(InsertParameter(stField.fnEncode(stRow), stField.bAutoIncrement));
	}
}

// 未知列跳过；已知列重复、NULL 或解码失败时保持原对象。
// Skip unknown columns. Preserve the object on duplicate known columns, NULL or decoding errors.
template <typename C>
bool FromRow(C& stRow, const std::vector<std::string>& vColumns, const std::vector<std::optional<std::string>>& vRow)
{
	if (vColumns.size() != vRow.size())
	{
		return false;
	}
	C stDecoded(stRow);
	std::vector<uint8_t> vSeen(C::DbFields().size(), 0);
	for (size_t iColumn = 0; iColumn < vColumns.size(); ++iColumn)
	{
		size_t iField = 0;
		for (const auto& stField : C::DbFields())
		{
			if (vColumns[iColumn] == stField.pColumn)
			{
				if (vSeen[iField] || !stField.Decode(vRow[iColumn], stDecoded))
				{
					return false;
				}
				vSeen[iField] = 1;
				break;
			}
			++iField;
		}
	}
	stRow = std::move(stDecoded);
	return true;
}

// 整份结果按列名读成数组。任一行列数不对、重复列、NULL 或解码失败时返回 OI_ERR_DECODE，vRows 不变。
// Decode all rows by column name. Wrong column counts, duplicate columns, NULL or decoding errors return OI_ERR_DECODE and preserve vRows.
template <typename C>
int32_t FromRows(const Result& stResult, std::vector<C>& vRows)
{
	std::vector<C> vDecoded;
	vDecoded.reserve(stResult.vRows.size());
	for (const auto& stResultRow : stResult.vRows)
	{
		C stRow;
		if (!stRow.FromDbMap(stResultRow.mCells))
		{
			return OI_ERR_DECODE;
		}
		vDecoded.push_back(std::move(stRow));
	}
	vRows = std::move(vDecoded);
	return OI_OK;
}

using ParameterMap = std::map<std::string, Parameter>;

template <typename C>
ParameterMap ToParameterMap(const C& stRow)
{
	ParameterMap mParameters;
	for (const auto& stField : C::DbFields())
	{
		mParameters[stField.pColumn] = stField.fnEncode(stRow);
	}
	return mParameters;
}

// 只更新提供的数据库列，全部成功后再提交。
// Update only the supplied database columns and commit the changes after all succeed.
template <typename C>
bool FromCellMap(C& stRow, const CellMap& mCells)
{
	C stDecoded(stRow);
	for (const auto& stField : C::DbFields())
	{
		const auto it = mCells.find(stField.pColumn);
		if (it != mCells.end() && !stField.Decode(it->second, stDecoded))
		{
			return false;
		}
	}
	stRow = std::move(stDecoded);
	return true;
}

// 单行单列结果按数据库字段规则解码，失败时保留调用方原值。
// Decode a single cell using database field rules. Preserve the caller's value on failure.
template <typename T>
OI::Coro::TaskResult<int32_t> Client::ReadScalar(Client stClient, std::string sSql, std::vector<Parameter> vParameters, T& stValue, Error& stError)
{
	Result stResult;
	const int32_t iCode = co_await stClient.Call(std::move(sSql), std::move(vParameters), stResult, stError);
	if (iCode != OI_OK)
	{
		co_return iCode;
	}
	if (stResult.vRows.size() != 1 || stResult.vRows.front().mCells.size() != 1)
	{
		stError.sStage = "scalar_shape";
		co_return OI_ERR_DECODE;
	}
	const auto& stCell = stResult.vRows.front().mCells.begin()->second;
	T stDecoded{};
	if (!DecodeDbCell(stCell, stDecoded))
	{
		stError.sStage = "scalar_value";
		co_return OI_ERR_DECODE;
	}
	stValue = std::move(stDecoded);
	co_return OI_OK;
}

template <typename T>
OI::Coro::TaskResult<int32_t> Client::Scalar(std::string sSql, std::vector<Parameter> vParameters, T& stValue, Error& stError) const
{
	return ReadScalar(*this, std::move(sSql), std::move(vParameters), stValue, stError);
}

template <typename C, typename M>
const Field<C>* FindField(M C::*pMember)
{
	return C::DbFindField(pMember);
}

template <typename C, typename M>
const char* ColumnOf(M C::*pMember)
{
	const Field<C>* pField = FindField(pMember);
	return pField ? pField->pColumn : nullptr;
}

// 按成员指针挑出的几列，顺序就是传入顺序。表名和其余 SQL 仍由调用方写。
// Select columns in member-pointer order. The caller supplies the table name and remaining SQL.
struct Picked
{
	std::vector<std::string> vColumns;
	std::string sColumns;
	std::string sMarks;
	std::string sAssignments;
	std::string sConditions;
	std::vector<Parameter> vParameters;
};

template <typename C, typename M>
int32_t PickOne(const C& stRow, Picked& stPicked, M C::*pMember)
{
	const Field<C>* pField = FindField(pMember);
	if (!pField)
	{
		return OI_ERR_INVALID_ARGUMENT;
	}
	const std::string sColumn = pField->pColumn;
	if (std::find(stPicked.vColumns.begin(), stPicked.vColumns.end(), sColumn) != stPicked.vColumns.end())
	{
		return OI_ERR_INVALID_ARGUMENT;
	}
	const bool bFirst = stPicked.vColumns.empty();
	const std::string sQuoted = QuoteName(sColumn);
	stPicked.sColumns += (bFirst ? "" : ",") + sQuoted;
	stPicked.sMarks += bFirst ? "?" : ",?";
	stPicked.sAssignments += (bFirst ? "" : ",") + sQuoted + "=?";
	stPicked.sConditions += (bFirst ? "" : " AND ") + sQuoted + "=?";
	stPicked.vColumns.push_back(sColumn);
	stPicked.vParameters.push_back(pField->fnEncode(stRow));
	return OI_OK;
}

// 例：Pick(stRow, stSet, &Row::sName) 和 Pick(stRow, stWhere, &Row::iId) 拼成
// "UPDATE t SET " + stSet.sAssignments + " WHERE " + stWhere.sConditions，参数先 stSet 后 stWhere。
// 任一成员不是数据库字段或重复时返回 OI_ERR_INVALID_ARGUMENT，stPicked 不变。
// For example, combine Pick(stRow, stSet, &Row::sName) and Pick(stRow, stWhere, &Row::iId)
// into an UPDATE with stSet.sAssignments and stWhere.sConditions. Bind stSet parameters before stWhere.
// Return OI_ERR_INVALID_ARGUMENT for unmapped or duplicate members and leave stPicked unchanged.
template <typename C, typename... M>
int32_t Pick(const C& stRow, Picked& stPicked, M C::*... pMembers)
{
	static_assert(sizeof...(M) > 0);
	Picked stResult;
	int32_t iCode = OI_OK;
	(void)(((iCode = PickOne(stRow, stResult, pMembers)) == OI_OK) && ...);
	if (iCode != OI_OK)
	{
		return iCode;
	}
	stPicked = std::move(stResult);
	return OI_OK;
}
}
