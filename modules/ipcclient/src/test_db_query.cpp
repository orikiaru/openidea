#include "test_db.h"
#include "oi_rpcdata_dbnullablesample.h"
#include "oi_db_table.h"
#include "oi_log.h"
#include <cstdlib>
#include <cstring>

OI::Coro::TaskResult<int32_t> TestDb::CheckNullable(OI::Db::Client& stMysql)
{
	using Row = OI::RpcData::DbNullableSample;
	int32_t iBad = 0;
	OI::Db::Error stError;
	Row stNull;
	stNull.iZone = 5;
	stNull.iId = 3;
	Row stValue = stNull;
	stValue.sName = "";
	stValue.iCount = 0;
	stValue.vTags.emplace();
	Row stDecoded = stValue;
	Expect(iBad, stDecoded.FromDbMap({{"sName", std::nullopt}}) && !stDecoded.sName && stDecoded.iCount == 0, "NULL clears just one mapped column");
	Expect(iBad, !stDecoded.FromDbMap({{"iZone", std::nullopt}}) && stDecoded.iZone == 5, "primary key remains non-null");
	Expect(iBad, stDecoded.FromJson(stNull.ToJson()) && !stDecoded.iCount && !stDecoded.vTags, "JSON null roundtrip");
	Expect(iBad, stDecoded.FromJson(stValue.ToJson()) && stDecoded.iCount == 0 && stDecoded.sName == "" && stDecoded.vTags, "JSON zero roundtrip");
	for (const auto* pRow : {&stNull, &stValue})
	{
		OI::Base::BytesStream stWire;
		pRow->serialize(stWire);
		stDecoded.deserialize(stWire);
		Expect(iBad, stDecoded.sName == pRow->sName && stDecoded.iCount == pRow->iCount && stDecoded.vTags == pRow->vTags, "PB distinguishes absent and empty fields");
	}
	auto iCode = co_await stMysql.CreateTable<Row>(stError);
	Expect(iBad, iCode == OI_OK, "create nullable sample");
	const auto stRows = stMysql.Set<Row>().OrderBy(&Row::iId);
	std::vector<Row> vRows;
	for (const auto* pRow : {&stNull, &stValue, &stNull})
	{
		iCode = co_await stMysql.Upsert(*pRow, stError);
		Expect(iBad, iCode == OI_OK, "upsert nullable composite key");
		iCode = co_await stRows.ToList(vRows, stError);
		Expect(iBad, iCode == OI_OK && vRows.size() == 1 && vRows.front().iZone == 5 && vRows.front().iId == 3 && vRows.front().sName == pRow->sName && vRows.front().iCount == pRow->iCount && vRows.front().vTags == pRow->vTags, "nullable upsert read back");
	}
	iCode = co_await stMysql.Update(stValue, stError, &Row::iCount);
	Expect(iBad, iCode == OI_OK, "partial update zero");
	iCode = co_await stRows.ToList(vRows, stError);
	Expect(iBad, iCode == OI_OK && vRows.size() == 1 && !vRows.front().sName && vRows.front().iCount == 0, "unselected column untouched");
	iCode = co_await stMysql.Update(stNull, stError, &Row::iCount);
	Expect(iBad, iCode == OI_OK, "partial update explicit NULL");
	Row stNew = stNull;
	stNew.iId = 4;
	const std::vector<Row> vConflict{stNew, stValue};
	iCode = co_await stMysql.Insert(vConflict, stError);
	Expect(iBad, iCode == OI_ERR_EXIST && stError.iNativeCode == 1062, "second insert fails with duplicate");
	auto fnAbort = [&stNew, &stValue](OI::Db::Client stTx) -> OI::Coro::TaskResult<int32_t>
	{
		OI::Db::Error stWriteError;
		stWriteError.ThrowIfFailed(co_await stTx.Insert(stNew, stWriteError));
		stWriteError.ThrowIfFailed(co_await stTx.Upsert(stValue, stWriteError));
		co_return 703;
	};
	iCode = co_await stMysql.ExecuteTransaction(fnAbort);
	Expect(iBad, iCode == 703, "nullable transaction reaches business rollback");
	iCode = co_await stRows.ToList(vRows, stError);
	Expect(iBad, iCode == OI_OK && vRows.size() == 1 && !vRows.front().iCount && !vRows.front().sName, "batch and transaction reverted");
	iCode = co_await stMysql.Upsert(vConflict, stError);
	Expect(iBad, iCode == OI_OK, "batch upsert");
	std::vector<std::optional<int32_t>> vCounts;
	iCode = co_await stRows.Select(&Row::iCount).ToList(vCounts, stError);
	Expect(iBad, iCode == OI_OK && vCounts == std::vector<std::optional<int32_t>>{0, std::nullopt}, "nullable projection after batch");
	OI::Db::UpdateSet<Row> stTooLarge;
	stTooLarge.SetProperty(&Row::iCount, UINT64_MAX);
	const auto stOne = stMysql.Set<Row>().Where(OI::Db::Cond(&Row::iId) == 3);
	Expect(iBad, stOne.ToUpdateSql(stTooLarge).sSql.empty(), "nullable numeric overflow rejected");
	const auto stCount = OI::Db::Cond(&Row::iCount);
	const std::optional<int64_t> stWide = 4294967296LL;
	uint64_t iMatches = 1;
	iCode = co_await stOne.Where(stCount == *stWide).Count(iMatches, stError);
	Expect(iBad, iCode == OI_OK && iMatches == 0, "wide comparison cannot match zero");
	const auto stWideRows = stOne.Where(stCount == stWide);
	iCode = co_await stWideRows.Count(iMatches, stError);
	Expect(iBad, iCode == OI_OK && iMatches == 0, "optional comparison preserves the parameter width");
	const std::vector<std::optional<int64_t>> vWide{stWide, std::nullopt};
	iCode = co_await stOne.Where(stCount.In(vWide)).Count(iMatches, stError);
	Expect(iBad, iCode == OI_OK && iMatches == 0, "optional IN preserves wide values and NULL");
	OI::Db::UpdateSet<Row> stRename;
	stRename.SetProperty(&Row::sName, std::string("wrong row"));
	uint64_t iAffected = 77;
	iCode = co_await stWideRows.ExecuteUpdate(stRename, iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 0, "wide filter must not update zero");
	OI::Db::UpdateSet<Row> stOverflow;
	stOverflow.SetProperty(&Row::iCount, std::optional<int64_t>{4294967297LL});
	Expect(iBad, stOne.ToUpdateSql(stOverflow).sSql.empty(), "wrapped overflow cannot build an update");
	iAffected = 77;
	iCode = co_await stOne.ExecuteUpdate(stOverflow, iAffected, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && iAffected == 77, "wrapped overflow rejected before execution");
	iCode = co_await stOne.ToList(vRows, stError);
	Expect(iBad, iCode == OI_OK && vRows.size() == 1 && vRows.front().iCount == 0 && vRows.front().sName == "", "invalid writes leave the original row intact");
	OI::Db::UpdateSet<Row> stBoundary;
	stBoundary.SetProperty(&Row::iCount, std::optional<uint64_t>{INT32_MAX});
	iCode = co_await stOne.ExecuteUpdate(stBoundary, iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 1, "in-range unsigned optional accepted");
	iCode = co_await stOne.ToList(vRows, stError);
	Expect(iBad, iCode == OI_OK && vRows.size() == 1 && vRows.front().iCount == INT32_MAX, "signed boundary stored exactly");
	OI::Db::UpdateSet<Row> stEmpty;
	stEmpty.SetProperty(&Row::iCount, std::optional<int64_t>{});
	OI::Db::UpdateSet<Row> stClear;
	stClear.SetProperty(&Row::iCount, std::nullopt);
	const auto stEmptySql = stOne.ToUpdateSql(stEmpty);
	const auto stClearSql = stOne.ToUpdateSql(stClear);
	Expect(iBad, !stEmptySql.sSql.empty() && stEmptySql.sSql == stClearSql.sSql && stEmptySql.vParameters == stClearSql.vParameters, "empty optional binds like explicit NULL");
	iCode = co_await stOne.ExecuteUpdate(stEmpty, iAffected, stError);
	Expect(iBad, iCode == OI_OK && iAffected == 1, "typed update binds explicit NULL");
	bool bFound = false;
	iCode = co_await stOne.Where(OI::Db::Cond(&Row::iCount).IsNull() && OI::Db::Cond(&Row::sName).Contains("")).Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && bFound, "typed NULL and nullable text predicates");
	LOG_TRACE("mysql nullable columns bad=%d", iBad);
	co_return iBad;
}

OI::Coro::TaskResult<int32_t> TestDb::CheckQueryMapping(OI::Db::Client& stMysql)
{
	using OI::RpcData::DbChild;
	using OI::RpcData::DbSample;
	struct NameRow
	{
		int64_t iId = 0;
		std::optional<std::string> sName;
	};
	int32_t iBad = 0;
	OI::Db::Error stError;
	const OI::Db::RowMapping<NameRow> stMapping{{"id", &NameRow::iId}, {"sName", &NameRow::sName}};
	const auto stPeer = stMysql.Set<DbSample>("oi_query_peer", "names").OrderBy(&DbSample::iId);
	const auto stColumns = stPeer.Select(&DbSample::iId, &DbSample::sName);
	std::vector<NameRow> vNames;
	auto iCode = co_await stMysql.QueryRows(stColumns.ToSql(), stMapping, vNames, stError);
	Expect(iBad, iCode == OI_OK && vNames.size() == 3 && vNames[0].iId == 6101 && vNames[0].sName == "peer" && vNames[1].iId == 6102 && !vNames[1].sName && vNames[2].iId == 6103 && vNames[2].sName == "",
	    "plain DTO distinguishes NULL, empty and populated values");
	const auto stSingle = stPeer.Select(&DbSample::sName);
	std::vector<std::optional<std::string>> vOptional;
	iCode = co_await stSingle.ToList(vOptional, stError);
	const std::vector<std::optional<std::string>> vExpected{"peer", std::nullopt, ""};
	Expect(iBad, iCode == OI_OK && vOptional == vExpected, "nullable single column preserves NULL");
	std::vector<std::string> vStrict{"keep"};
	iCode = co_await stSingle.ToList(vStrict, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && vStrict == std::vector<std::string>{"keep"}, "strict projection rejects NULL atomically");

	const OI::Db::RowMapping<DbChild> stChild{{"id", &DbChild::iNumber}, {"sName", &DbChild::sText}};
	std::vector<DbChild> vChildren;
	const auto stFiltered = stPeer.Where(OI::Db::Cond(&DbSample::iId) == 6101).Select(&DbSample::sName, &DbSample::iId);
	iCode = co_await stMysql.QueryRows(stFiltered.ToSql(), stChild, vChildren, stError);
	Expect(iBad, iCode == OI_OK && vChildren.size() == 1 && vChildren.front().iNumber == 6101 && vChildren.front().sText == "peer",
	    "non-db rpcdata maps bound result by alias independent of column order");
	iCode = co_await stMysql.QueryRows(stColumns.ToSql(), stChild, vChildren, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && stError.sStage == "decode_row" && vChildren.size() == 1 && vChildren.front().iNumber == 6101,
	    "later NULL cannot publish partial DTOs");
	iCode = co_await stMysql.QueryRows(stPeer.Select(&DbSample::iId).ToSql(), stMapping, vNames, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && stError.sMessage.find("missing") != std::string::npos && vNames.size() == 3,
	    "missing optional column is not a NULL cell");
	OI::Db::BoundSql stMalformed{"SELECT 'oops' AS id, NULL AS sName", {}};
	iCode = co_await stMysql.QueryRows(std::move(stMalformed), stMapping, vNames, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && vNames.size() == 3, "malformed field preserves DTO output");
	bool bDuplicate = false;
	try
	{
		const OI::Db::RowMapping<NameRow> stBad{{"id", &NameRow::iId}, {"id", &NameRow::sName}};
	}
	catch (const std::invalid_argument&)
	{
		bDuplicate = true;
	}
	Expect(iBad, bDuplicate, "duplicate aliases rejected before reading rows");
	std::optional<int32_t> stValue = 42;
	for (const auto& stInput : std::array<std::optional<int32_t>, 3>{std::nullopt, 0, -7})
	{
		std::vector<OI::Db::Parameter> vParameters{OI::Db::EncodeDbValue(stInput)};
		iCode = co_await stMysql.Scalar("SELECT ? AS value_test", std::move(vParameters), stValue, stError);
		Expect(iBad, iCode == OI_OK && stValue == stInput, "optional scalar binding round trips NULL and numbers");
	}
	iCode = co_await stMysql.Scalar("SELECT 'bad' AS value_test", {}, stValue, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && stValue == -7, "invalid scalar is not treated as NULL");
	LOG_TRACE("mysql mapped query bad=%d", iBad);
	co_return iBad;
}

OI::Coro::TaskResult<int32_t> TestDb::CheckQueryOperators(OI::Db::Client& stMysql, OI::Db::Client& stSmall, const std::string& sTable, const std::vector<OI::RpcData::DbSample>& vSeed)
{
	using OI::Db::Cond;
	using OI::RpcData::DbSample;
	OI::Db::Error stError;
	int32_t iBad = 0;
	const std::vector<int64_t> vIds{6101, 6102, 6103, 6104};
	int32_t iCode = OI_OK;
	const auto stFilter = Cond(&DbSample::iId).In(vIds);
	const auto stAll = stMysql.Set<DbSample>(sTable).Where(stFilter);
	const auto stSmallSet = stSmall.Set<DbSample>(sTable).Where(stFilter);
	const auto stSorted = stSmallSet.OrderByDescending(&DbSample::iCount).ThenBy(&DbSample::iId);
	const auto stPage = stSorted.Skip(1).Take(2);
	// 同一客户端最多两行、32 KiB。基准查询必须撞预算，分页、聚合和投影必须在 MySQL 完成。
	std::vector<DbSample> vFull{vSeed.front()};
	iCode = co_await stPage.ToList(vFull, stError);
	Expect(iBad, iCode != OI_OK && stError.sStage == "result_limit" && vFull.size() == 1 && vFull.front().iId == 6101, "full row exceeds result budget");
	uint64_t iCount = 99;
	iCode = co_await stSmallSet.Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 4, "server counts all four rows under two-row budget");
	iCode = co_await stPage.Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 2, "count respects page");
	bool bFound = false;
	iCode = co_await stSmallSet.Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && bFound, "server checks existence");
	iCode = co_await stSorted.Skip(4).Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && !bFound, "offset beyond last produces false");
	iCode = co_await stSorted.Skip(2).Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 2, "offset without take");

	using Summary = std::tuple<std::string, int64_t>;
	const std::vector<Summary> vExpected{{vSeed[3].sName, 6104}, {vSeed[0].sName, 6101}};
	std::vector<Summary> vSummary;
	iCode = co_await stPage.Select(&DbSample::sName, &DbSample::iId).ToList(vSummary, stError);
	Expect(iBad, iCode == OI_OK && vSummary == vExpected, "stable page projects only name and aliased id in caller order");
	std::vector<int64_t> vRead;
	iCode = co_await stPage.OrderBy(&DbSample::iId).Select(&DbSample::iId).ToList(vRead, stError);
	Expect(iBad, iCode == OI_OK && vRead == std::vector<int64_t>{6101, 6104}, "order after take reorders only the page");
	iCode = co_await stPage.Where(Cond(&DbSample::iId) == 6103).Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 0, "where after page does not pull in a row outside the page");
	const auto stNested = stSorted.Take(3).Where(Cond(&DbSample::iCount) == 7).Skip(1).Take(1);
	iCode = co_await stNested.Select(&DbSample::iId).ToList(vRead, stError);
	Expect(iBad, iCode == OI_OK && vRead == std::vector<int64_t>{6104}, "nested page preserves order and parameter order");
	iCode = co_await stSorted.Take(2).Skip(3).Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 0, "skip past prior take");
	iCode = co_await stSorted.Take(-1).Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && !bFound, "negative take is empty");
	iCode = co_await stSorted.Skip(-1).Take(1).Select(&DbSample::iId).ToList(vRead, stError);
	Expect(iBad, iCode == OI_OK && vRead == std::vector<int64_t>{6103}, "negative skip preserves first row");

	const auto stPrefix = stSmallSet.Where(Cond(&DbSample::sName).StartsWith("Q%_!"));
	iCode = co_await stPrefix.OrderBy(&DbSample::iCount).ThenByDescending(&DbSample::iId).Select(&DbSample::iId).ToList(vRead, stError);
	Expect(iBad, iCode == OI_OK && vRead == std::vector<int64_t>{6101, 6104}, "literal prefix escapes percent underscore and escape byte");
	const auto stContains = stAll.Where(Cond(&DbSample::sName).Contains("%_!a"));
	iCode = co_await stContains.Select(&DbSample::iId).ToList(vRead, stError);
	Expect(iBad, iCode == OI_OK && vRead == std::vector<int64_t>{6101}, "literal contains escapes wildcards inside the value");
	const auto stSuffix = stAll.Where(Cond(&DbSample::sName).EndsWith("%_!beta"));
	iCode = co_await stSuffix.Select(&DbSample::iId).ToList(vRead, stError);
	Expect(iBad, iCode == OI_OK && vRead == std::vector<int64_t>{6104}, "literal suffix anchors the end");
	iCode = co_await stAll.Where(Cond(&DbSample::sName).EndsWith("alpha!")).Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && !bFound, "literal escape byte at end");
	iCode = co_await stAll.Where(Cond(&DbSample::sName).Contains("")).Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 4, "empty substring matches every non-null name");
	Expect(iBad, stAll.Where(Cond(&DbSample::sCache).Contains("x")).ToSql().sSql.empty(), "unmapped contains rejected");
	const auto stPeer = stMysql.Set<DbSample>("oi_query_peer", "names");
	Expect(iBad, stPeer.ToSql().sSql.find("FROM `oi_query_peer`.`names`") != std::string::npos, "separately quoted database and table");
	for (const std::string sInvalid : {"", "a.b", "bad`name", "x y"})
	{
		const auto stBadSchema = stMysql.Set<DbSample>(sInvalid, "names");
		const auto stBadTable = stMysql.Set<DbSample>("oi_query_peer", sInvalid);
		Expect(iBad, stBadSchema.ToSql().sSql.empty() && stBadTable.ToCountSql().sSql.empty(), "invalid qualified source rejected");
	}
	Expect(iBad, stMysql.Set<DbSample>("oi_query_peer.names").ToSql().sSql.empty(), "single identifier still rejects dots");
	const char* pIsolated = std::getenv("OI_TEST_MYSQL_ISOLATED");
	if (pIsolated && std::strcmp(pIsolated, "1") == 0)
	{
		iBad += co_await CheckQueryMapping(stMysql);
		iBad += co_await CheckNullable(stMysql);
		const auto stAcross = stAll.Join(stPeer.Where(Cond(&DbSample::sName).Contains("ee")), &DbSample::iId, &DbSample::iId);
		iCode = co_await stAcross.SelectLeft(&DbSample::iId).ToList(vRead, stError);
		Expect(iBad, iCode == OI_OK && vRead == std::vector<int64_t>{6101}, "join reads the separate schema on the same connection");
		OI::Db::Transaction stTx;
		iCode = co_await stMysql.BeginTransaction(stTx, stError);
		Expect(iBad, iCode == OI_OK, "begin qualified query");
		if (iCode == OI_OK)
		{
			const auto stQualified = stTx.Set<DbSample>("oi_query_peer", "names");
			iCode = co_await stQualified.Where(Cond(&DbSample::sName).IsNull()).Count(iCount, stError);
			Expect(iBad, iCode == OI_OK && iCount == 1, "qualified query in transaction");
			iCode = co_await stTx.Rollback(stError);
			Expect(iBad, iCode == OI_OK, "finish qualified query");
		}
	}
	const auto stEmpty = stAll.Where(Cond(&DbSample::iId).In({}));
	iCode = co_await stEmpty.Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && !bFound, "empty IN matches no rows");
	std::vector<int32_t> vFlags;
	iCode = co_await stPage.Select(&DbSample::bActive).ToList(vFlags, stError);
	Expect(iBad, iCode == OI_OK && vFlags == std::vector<int32_t>{1, 1}, "boolean projection owns integer flags");
	using Packed = std::tuple<decltype(DbSample::mJsonFlags), decltype(DbSample::vNumbers)>;
	std::vector<Packed> vPacked;
	const auto stOne = stAll.Where(Cond(&DbSample::iId) == 6103);
	iCode = co_await stOne.Select(&DbSample::mJsonFlags, &DbSample::vNumbers).ToList(vPacked, stError);
	Expect(iBad, iCode == OI_OK && vPacked.size() == 1 && std::get<0>(vPacked.front()) == vSeed[2].mJsonFlags && std::get<1>(vPacked.front()) == vSeed[2].vNumbers, "projection decodes JSON and PB with schema codecs");

	std::optional<DbSample> stFirst;
	iCode = co_await stAll.OrderBy(&DbSample::iCount).ThenByDescending(&DbSample::iId).FirstOrDefault(stFirst, stError);
	Expect(iBad, iCode == OI_OK && stFirst && stFirst->iId == 6102, "ordered first on tied sort");
	iCode = co_await stOne.SingleOrDefault(stFirst, stError);
	Expect(iBad, iCode == OI_OK && stFirst && stFirst->iId == 6103, "single matches one");
	iCode = co_await stAll.SingleOrDefault(stFirst, stError);
	Expect(iBad, iCode == OI_ERR_EXIST && stError.sStage == "multiple_rows" && stFirst && stFirst->iId == 6103, "single rejects two and retains output");
	iCode = co_await stEmpty.SingleOrDefault(stFirst, stError);
	Expect(iBad, iCode == OI_OK && !stFirst, "single empty resets optional");

	std::vector<int64_t> vPages;
	for (int32_t iOffset = 0; iOffset <= 4; iOffset += 2)
	{
		iCode = co_await stSorted.Skip(iOffset).Take(2).Select(&DbSample::iId).ToList(vRead, stError);
		Expect(iBad, iCode == OI_OK, "page retrieval succeeds");
		vPages.insert(vPages.end(), vRead.begin(), vRead.end());
	}
	Expect(iBad, vPages == std::vector<int64_t>{6103, 6104, 6101, 6102} && vRead.empty(), "all pages preserve ties, exactly once, then empty");
	LOG_TRACE("mysql query operators bad=%d", iBad);
	co_return iBad;
}

OI::Coro::TaskResult<int32_t> TestDb::CheckQueryFailures(OI::Db::Client& stMysql, const std::string& sTable, const std::vector<OI::RpcData::DbSample>& vSeed)
{
	using OI::Db::Cond;
	using OI::RpcData::DbSample;
	const auto stRange = Cond(&DbSample::iId).In({6101, 6102, 6103, 6104});
	const auto stAll = stMysql.Set<DbSample>(sTable).Where(stRange);
	int32_t iBad = 0;
	int32_t iCode = OI_OK;
	OI::Db::Error stError;
	std::optional<DbSample> stFirst;
	uint64_t iCount = 77;
	iCode = co_await stAll.ThenBy(&DbSample::iId).Count(iCount, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && iCount == 77, "then by requires order by");
	iCode = co_await stAll.OrderBy(&DbSample::sCache).Count(iCount, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iCount == 77, "unmapped order preserves count");
	iCode = co_await stAll.Where(Cond(&DbSample::sCache).In({})).Count(iCount, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iCount == 77, "empty IN still rejects unmapped field");
	std::vector<std::tuple<int64_t, int64_t>> vDuplicate{{9, 8}};
	iCode = co_await stAll.Select(&DbSample::iId, &DbSample::iId).ToList(vDuplicate, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && vDuplicate == std::vector<std::tuple<int64_t, int64_t>>{{9, 8}}, "duplicate projection rejected and preserves output");

	auto stOriginal = stAll;
	auto stMoved = std::move(stOriginal);
	iCode = co_await stMoved.Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 4, "moved query retains filters");
	iCode = co_await stOriginal.Count(iCount, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && iCount == 4, "moved-from query preserves output");
	auto stSource = stMysql;
	auto stOwner = std::move(stSource);
	OI::Db::Batch stBatch;
	stBatch.Add("SELECT 1");
	std::vector<OI::Db::Result> vResults(1);
	vResults.front().iAffected = 51;
	iCode = co_await stSource.Transaction(std::move(stBatch), vResults, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && vResults.size() == 1 && vResults.front().iAffected == 51, "moved-from transaction preserves output");
	iCode = co_await stSource.Close();
	Expect(iBad, iCode == OI_OK, "closing an empty client has no pending resources");
	iCode = co_await stOwner.Scalar("SELECT 13", {}, iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 13, "closing the moved-from client preserves transferred pool");

	OI::Db::Result stResult;
	std::vector<OI::Db::Parameter> vBroken{OI::Db::Parameter::Binary("bad"), vSeed.back().iId};
	iCode = co_await stMysql.Call("UPDATE " + OI::Db::QuoteName(sTable) + " SET vNumbers=? WHERE id=?", std::move(vBroken), stResult, stError);
	Expect(iBad, iCode == OI_OK && stResult.iAffected == 1, "one stored PB field corrupted for decode check");
	const auto stLastPair = stAll.Where(Cond(&DbSample::iCount) == 7).OrderBy(&DbSample::iId);
	stFirst = vSeed.front();
	iCode = co_await stLastPair.SingleOrDefault(stFirst, stError);
	Expect(iBad, iCode == OI_ERR_EXIST && stError.sStage == "multiple_rows" && stFirst && stFirst->iId == 6101, "single checks cardinality before field decode");
	iCode = co_await stLastPair.Where(Cond(&DbSample::iId) == 6104).FirstOrDefault(stFirst, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && stError.sStage == "decode_row" && stFirst && stFirst->iId == 6101, "single damaged row preserves output");
	std::vector<std::vector<int32_t>> vNumbers{{99}};
	iCode = co_await stLastPair.Select(&DbSample::vNumbers).ToList(vNumbers, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && stError.sStage == "decode_row" && vNumbers == std::vector<std::vector<int32_t>>{{99}}, "late bad projection preserves all previous output");
	iCode = co_await stMysql.Update(sTable, vSeed.back(), stError, &DbSample::vNumbers);
	Expect(iBad, iCode == OI_OK, "restore damaged PB before next scenario");
	LOG_TRACE("mysql query failures bad=%d", iBad);
	co_return iBad;
}
