#include "test_db.h"
#include "oi_db_table.h"
#include "oi_log.h"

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
