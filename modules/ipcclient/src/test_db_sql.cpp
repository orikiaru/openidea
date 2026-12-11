#include "test_db.h"
#include "oi_db_table.h"
#include "oi_log.h"
#include <cstdlib>
#include <fstream>

OI::Coro::TaskResult<int32_t> TestDb::CheckSqlExport(OI::Db::Client& stMysql, const std::string& sTable)
{
	using Row = OI::RpcData::DbSample;
	using OI::Db::Cond;
	int32_t iBad = 0;
	OI::Db::Error stError;
	const auto stRows = stMysql.Set<Row>(sTable).Where(Cond(&Row::iCount) == 5).OrderBy(&Row::iId);
	const auto stPage = stRows.Skip(1).Take(1).Select(&Row::iId);
	const auto stSelect = stPage.ToSql();
	const auto sExpected = "SELECT " + OI::Db::QuoteName("id") + " FROM " + OI::Db::QuoteName(sTable) + " WHERE " + OI::Db::QuoteName("iCount") + "=? ORDER BY " + OI::Db::QuoteName("id") + " LIMIT ? OFFSET ?";
	const std::vector<OI::Db::Parameter> vExpected{5, uint64_t{1}, uint64_t{1}};
	Expect(iBad, stSelect.sSql == sExpected && stSelect.vParameters == vExpected, "projected page exports exact SQL and typed parameters in order");
	std::vector<int64_t> vIds;
	int32_t iCode = co_await stPage.ToList(vIds, stError);
	Expect(iBad, iCode == OI_OK && vIds == std::vector<int64_t>{6102}, "typed page selected second row");
	int64_t iId = 0;
	iCode = co_await stMysql.Scalar(stSelect.sSql, stSelect.vParameters, iId, stError);
	Expect(iBad, iCode == OI_OK && iId == 6102, "exported query replay agrees with typed page");
	OI::Db::Result stExplain;
	iCode = co_await stMysql.Call("EXPLAIN " + stSelect.sSql, stSelect.vParameters, stExplain, stError);
	Expect(iBad, iCode == OI_OK && !stExplain.vRows.empty(), "MySQL produced a plan for the exported page");
	const auto stGroup = stRows.GroupBy(&Row::iCount).ToCountSql();
	OI::Db::Result stRaw;
	iCode = co_await stMysql.Call(stGroup.sSql, stGroup.vParameters, stRaw, stError);
	Expect(iBad, iCode == OI_OK && stRaw.vRows.size() == 1 && stRaw.vRows.front().at("oi_value").as_uint64() == 4, "exported group count uses the original filter");
	const auto stOne = stMysql.Set<Row>(sTable).Where(Cond(&Row::iId) == 6102);
	OI::Db::UpdateSet<Row> stDebit;
	stDebit.SetProperty(&Row::iCount, Cond(&Row::iCount) - 2);
	const auto stUpdate = stOne.ToUpdateSql(stDebit);
	const std::vector<OI::Db::Parameter> vWriteArgs{2, 6102};
	Expect(iBad, stUpdate.vParameters == vWriteArgs, "assignment parameters precede predicate parameters");
	OI::Db::Transaction stTx;
	iCode = co_await stMysql.BeginTransaction(stTx, stError);
	Expect(iBad, iCode == OI_OK, "begin rollback-only SQL export check");
	iCode = co_await stTx.Context().Call(stUpdate.sSql, stUpdate.vParameters, stRaw, stError);
	Expect(iBad, iCode == OI_OK && stRaw.iAffected == 1, "replayed exported update changed one row");
	uint32_t iCount = 0;
	auto stRead = stOne.Select(&Row::iCount).ToSql();
	iCode = co_await stTx.Context().Scalar(stRead.sSql, stRead.vParameters, iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 3, "exported update calculated old column minus two");
	const auto stDelete = stOne.ToDeleteSql();
	iCode = co_await stTx.Context().Call(stDelete.sSql, stDelete.vParameters, stRaw, stError);
	Expect(iBad, iCode == OI_OK && stRaw.iAffected == 1, "exported delete changed one row");
	iCode = co_await stTx.Rollback(stError);
	Expect(iBad, iCode == OI_OK, "undo SQL export fixture writes");
	iCode = co_await stMysql.Scalar(stRead.sSql, stRead.vParameters, iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 5, "exported fixture writes rolled back");
	const auto stInvalid = stMysql.Set<Row>(sTable).ToDeleteSql();
	Expect(iBad, stInvalid.sSql.empty() && stInvalid.vParameters.empty() && stInvalid.ToMySqlScript().empty(), "invalid filter cannot export an executable delete");
	const OI::Db::BoundSql stInvalidSql{"SELECT '\xff'", {}};
	Expect(iBad, stInvalidSql.ToMySqlScript().empty(), "reject invalid UTF-8 in SQL statement text");
	const std::string sInvalidName("order\0line", 10);
	bool bRejected = false;
	try
	{
		(void)OI::Db::QuoteName(sInvalidName);
	}
	catch (const std::invalid_argument&)
	{
		bRejected = true;
	}
	Expect(iBad, bRejected, "identifier containing NUL cannot become SQL text");
	Expect(iBad, stMysql.Set<Row>(sInvalidName).ToSql().sSql.empty(), "invalid table remains a rejected query plan");
	Expect(iBad, stMysql.Set<Row>("invoice`label").Where(Cond(&Row::iId) == 1).ToDeleteSql().sSql.empty(), "typed table names retain their allowlist");

	if (const char* pPath = std::getenv("OI_TEST_MYSQL_EXPORT_FILE"))
	{
		const auto stScriptPage = stMysql.Set<Row>("oi_export_check").Where(Cond(&Row::sName) == "a?'b").OrderBy(&Row::iId).Take(1).Select(&Row::iId).ToSql();
		const std::string sRawName("a\0b\xff", 4);
		const auto stRawName = stMysql.Set<Row>("oi_export_check").Where(Cond(&Row::sName) == sRawName).Select(&Row::iId).ToSql();
		const std::string sBytes("a'\\?\0", 5);
		const OI::Db::BoundSql stTypes{"SELECT '?' AS literal,HEX(?) AS txt,HEX(?) AS binval,? IS NULL AS missing,CAST(? AS SIGNED) AS lo,CAST(? AS UNSIGNED) AS hi,?=0.125 AS frac,?=1 AS flag", {sBytes, OI::Db::Parameter::Binary(sBytes), nullptr, INT64_MIN, UINT64_MAX, 0.125, true}};
		const OI::Db::BoundSql stNoParams{"SELECT 42", {}};
		const std::string sAlias = "invoice`label";
		const OI::Db::BoundSql stAlias{"SELECT HEX(?) AS " + OI::Db::QuoteName(sAlias), {"O'Brien; #3"}};
		Expect(iBad, stAlias.sSql == "SELECT HEX(?) AS `invoice``label`", "identifier delimiter is doubled while the value remains a placeholder");
		iCode = co_await stMysql.Call(stAlias.sSql, stAlias.vParameters, stRaw, stError);
		const OI::Db::CellMap mExpected{{sAlias, "4F27427269656E3B202333"}};
		Expect(iBad, iCode == OI_OK && stRaw.vRows.size() == 1 && stRaw.vRows.front().mCells == mExpected, "read one named column with the exact bound bytes");
		iCode = co_await stMysql.Scalar(stScriptPage.sSql, stScriptPage.vParameters, iId, stError);
		Expect(iBad, iCode == OI_OK && iId == 23, "bound quoted name matches the CLI fixture row");
		iCode = co_await stMysql.Scalar(stRawName.sSql, stRawName.vParameters, iId, stError);
		Expect(iBad, iCode == OI_OK && iId == 31, "bound non-UTF-8 name matches the full VARBINARY value");
		iCode = co_await stMysql.Call(stTypes.sSql, stTypes.vParameters, stRaw, stError);
		Expect(iBad, iCode == OI_OK && stRaw.vRows.size() == 1 && stRaw.vRows.front().at("txt").as_string() == "61275C3F00", "bound mixed parameter row");
		iCode = co_await stMysql.Scalar(stNoParams.sSql, {}, iId, stError);
		Expect(iBad, iCode == OI_OK && iId == 42, "bound zero parameter query");
		const auto sScript = stScriptPage.ToMySqlScript() + stRawName.ToMySqlScript() + stTypes.ToMySqlScript() + stNoParams.ToMySqlScript() + stAlias.ToMySqlScript();
		auto fnWrite = [sPath = std::string(pPath), sScript]() -> int32_t
		{
			std::ofstream stFile(sPath, std::ios::binary);
			stFile << sScript;
			stFile.close();
			return stFile.good() ? OI_OK : OI_ERR_FAIL;
		};
		iCode = co_await OI::Coro::RunBlocking(std::move(fnWrite));
		Expect(iBad, iCode == OI_OK, "save exported scripts for independent MySQL CLI replay");
	}
	LOG_TRACE("mysql sql export bad=%d", iBad);
	co_return iBad;
}
