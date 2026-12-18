#include "test_db.h"
#include "framework_protocol/oi_rpcdata_servicelease.h"
#include "oi_db_table.h"
#include "oi_log.h"

OI::Coro::TaskResult<int32_t> TestDb::CheckJoinedFilters(OI::Db::Client& stMysql, const std::string& sTable, const std::string& sPeers)
{
	using OI::Db::Cond;
	using Owner = OI::RpcData::DbSample;
	using Peer = OI::RpcData::ServiceLease;
	OI::Db::Error stError;
	int32_t iBad = 0;
	const auto stOwners = stMysql.Set<Owner>(sTable).Where(Cond(&Owner::iId).In({6101, 6102, 6103}));
	const auto stPeers = stMysql.Set<Peer>(sPeers);
	const auto stLeft = stOwners.LeftJoin(stPeers, &Owner::iId, &Peer::iId);
	const auto stMissing = stLeft.WhereRight(Cond(&Peer::iId).IsNull()).SelectLeft(&Owner::iId);
	const auto stSql = stMissing.ToSql();
	const std::string sExpected = "SELECT l0 FROM (SELECT l.`id` AS l0,r.`id` AS oi_sort0 FROM (SELECT * FROM " + OI::Db::QuoteName(sTable) +
	                              " WHERE `id` IN (?,?,?)) AS l LEFT JOIN (SELECT * FROM " + OI::Db::QuoteName(sPeers) + ") AS r ON l.`id`=r.`id`) AS oi_join WHERE `oi_sort0` IS NULL";
	const std::vector<OI::Db::Parameter> vArgs{6101, 6102, 6103};
	Expect(iBad, stSql.sSql == sExpected && stSql.vParameters == vArgs, "missing-child SQL filters the right join key after joining");
	std::vector<int64_t> vIds;
	int32_t iCode = co_await stMissing.ToList(vIds, stError);
	Expect(iBad, iCode == OI_OK && vIds == std::vector<int64_t>{6103}, "only the owner with no children survives IS NULL");

	const auto stOn = Cond(&Peer::sZone) == "on";
	const auto stNamed = Cond(&Peer::sName).StartsWith("re");
	const auto stMatches = stLeft.WhereRight((stOn && stNamed) || Cond(&Peer::iId).IsNull()).WhereLeft(Cond(&Owner::iId) >= 6101).OrderBy(&Owner::iId);
	iCode = co_await stMatches.SelectLeft(&Owner::iId).ToList(vIds, stError);
	Expect(iBad, iCode == OI_OK && vIds == std::vector<int64_t>{6101, 6103}, "compound right predicate preserves NULL branch and left column binding");
	const auto stPage = stLeft.OrderBy(&Owner::iId).Take(2);
	uint64_t iCount = 99;
	bool bFound = false;
	iCode = co_await stLeft.Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 4, "left join counts both expanded and unmatched rows");
	const auto stInner = stOwners.Join(stPeers.Where(stOn), &Owner::iId, &Peer::iId);
	iCode = co_await stInner.SelectLeft(&Owner::iId).Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 2, "inner projection counts duplicate owner after source filter");
	iCode = co_await stMissing.Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && bFound, "unmatched owner exists");
	const auto stUnmatched = stLeft.WhereRight(Cond(&Peer::iId).IsNull()).SelectRight(&Peer::sName);
	iCode = co_await stUnmatched.Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 1, "count rows even when projected value is NULL");
	iCode = co_await stPage.WhereRight(Cond(&Peer::iId).IsNull()).Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && !bFound, "post-page filter cannot pull an unmatched row into EXISTS");
	const auto stWindow = stMatches.Skip(1).Take(1).SelectLeft(&Owner::iId);
	iCode = co_await stWindow.Count(iCount, stError);
	Expect(iBad, iCode == OI_OK && iCount == 1, "count filtered and paged projection");
	iCode = co_await stInner.Skip(2).Any(bFound, stError);
	Expect(iBad, iCode == OI_OK && !bFound, "skip all joined rows");
	const auto stCountSql = stMissing.ToCountSql();
	const auto stAnySql = stMissing.ToAnySql();
	Expect(iBad, stCountSql.sSql == "SELECT COUNT(*) FROM (" + sExpected + ") AS oi_count" && stCountSql.vParameters == vArgs,
	    "count export preserves source SQL and bindings");
	Expect(iBad, stAnySql.sSql == "SELECT EXISTS(" + sExpected + ") AS oi_found" && stAnySql.vParameters == vArgs,
	    "exists export preserves source SQL and bindings");
	const auto stInvalid = stInner.SelectLeft(&Owner::sCache);
	iCount = 91;
	iCode = co_await stInvalid.Count(iCount, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && iCount == 91, "invalid aggregate preserves output");
	Expect(iBad, stInvalid.ToAnySql().sSql.empty(), "invalid joined selection cannot export EXISTS");
	iCode = co_await stPage.WhereRight(Cond(&Peer::iId).IsNull()).SelectLeft(&Owner::iId).ToList(vIds, stError);
	Expect(iBad, iCode == OI_OK && vIds.empty(), "filter after Take cannot reach an unmatched owner outside the page");
	iCode = co_await stLeft.WhereRight(Cond(&Peer::iId).IsNotNull()).WhereLeft(Cond(&Owner::iId) == 6102).SelectLeft(&Owner::iId).ToList(vIds, stError);
	Expect(iBad, iCode == OI_OK && vIds == std::vector<int64_t>{6102}, "real child previously excluded by a right-source filter is matched here");
	iCode = co_await stLeft.WhereLeft(Cond(&Owner::sCache).IsNull()).SelectLeft(&Owner::iId).ToList(vIds, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && vIds == std::vector<int64_t>{6102}, "unmapped filter cannot broaden a joined query");
	const auto stSelf = stPeers.Join(stPeers, &Peer::iId, &Peer::iId).WhereLeft(Cond(&Peer::sName) == "red").WhereRight(Cond(&Peer::sName) == "");
	std::vector<std::pair<std::string, std::string>> vPair;
	iCode = co_await stSelf.Select(&Peer::sName, &Peer::sName).ToList(vPair, stError);
	const std::vector<std::pair<std::string, std::string>> vExpectedPair{{"red", ""}};
	Expect(iBad, iCode == OI_OK && vPair == vExpectedPair, "self-join filters keep identically named columns on their respective sides");
	LOG_TRACE("mysql post-join filters bad=%d", iBad);
	co_return iBad;
}

OI::Coro::TaskResult<int32_t> TestDb::CheckGroupFilters(OI::Db::Client& stMysql, const std::string& sPeers)
{
	using Peer = OI::RpcData::ServiceLease;
	using OI::Db::Comparison;
	using OI::Db::Cond;
	OI::Db::Error stError;
	int32_t iBad = 0;
	std::vector<Peer> vSeed;
	for (int32_t iCount : {2, 3, 4})
	{
		for (int32_t iIndex = 0; iIndex < iCount; ++iIndex)
		{
			Peer stPeer{};
			stPeer.iId = 8200 + iCount;
			stPeer.sName = std::to_string(iIndex);
			vSeed.push_back(std::move(stPeer));
		}
	}
	int32_t iCode = co_await stMysql.Insert(sPeers, vSeed, stError);
	Expect(iBad, iCode == OI_OK, "seed distinct groups of two, three and four rows");
	const auto stGroups = stMysql.Set<Peer>(sPeers).Where(Cond(&Peer::iId) >= 8202 && Cond(&Peer::iId) <= 8204).GroupBy(&Peer::iId);
	const auto stAtLeastThree = stGroups.HavingCount(Comparison::GreaterOrEqual, 3);
	const auto stSql = stAtLeastThree.ToCountSql();
	const std::string sExpected = "SELECT g.`id` AS oi_key,COUNT(*) AS oi_value FROM (SELECT * FROM " + OI::Db::QuoteName(sPeers) +
	                              " WHERE (`id`>=? AND `id`<=?)) AS g GROUP BY g.`id` HAVING COUNT(*)>=?";
	const std::vector<OI::Db::Parameter> vArgs{8202, 8204, 3};
	Expect(iBad, stSql.sSql == sExpected && stSql.vParameters == vArgs, "HAVING follows GROUP BY with source parameters before threshold");
	std::vector<std::pair<int32_t, uint64_t>> vCounts;
	iCode = co_await stAtLeastThree.Count(vCounts, stError);
	std::sort(vCounts.begin(), vCounts.end());
	const std::vector<std::pair<int32_t, uint64_t>> vExpected{{8203, 3}, {8204, 4}};
	Expect(iBad, iCode == OI_OK && vCounts == vExpected, "count threshold rejects two and includes three and four");
	iCode = co_await stAtLeastThree.HavingSum(&Peer::iId, Comparison::Less, 32816).Count(vCounts, stError);
	const std::vector<std::pair<int32_t, uint64_t>> vThree{{8203, 3}};
	Expect(iBad, iCode == OI_OK && vCounts == vThree, "chained HAVING compares sum independently of projected count");
	std::vector<std::pair<int32_t, int64_t>> vSums;
	iCode = co_await stGroups.HavingCount(Comparison::Equal, 2).Sum(&Peer::iId, vSums, stError);
	const std::vector<std::pair<int32_t, int64_t>> vTwo{{8202, 16404}};
	Expect(iBad, iCode == OI_OK && vSums == vTwo, "count filter can project sum and leaves original grouping reusable");
	iCode = co_await stGroups.HavingCount(static_cast<Comparison>(-1), 0).Count(vCounts, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && vCounts == vThree, "invalid aggregate comparison preserves output");
	iCode = co_await stGroups.HavingSum(&Peer::iId, Comparison::Less, std::numeric_limits<double>::infinity()).Count(vCounts, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && vCounts == vThree, "nonfinite aggregate threshold cannot produce a statement");
	LOG_TRACE("mysql group filters bad=%d", iBad);
	co_return iBad;
}

OI::Coro::TaskResult<int32_t> TestDb::CheckVersionedUpdate(OI::Db::Client& stMysql, OI::Db::Client& stObserver, const std::string& sTable)
{
	using Row = OI::RpcData::DbSample;
	OI::Db::Error stError;
	int32_t iBad = 0;
	Row stSeed{};
	stSeed.iId = 8301;
	stSeed.sName = "original";
	stSeed.iCount = 7;
	int32_t iCode = co_await stMysql.Insert(sTable, stSeed, stError);
	Expect(iBad, iCode == OI_OK, "insert known version and value");
	Row stFirst{};
	stFirst.iId = stSeed.iId;
	iCode = co_await stMysql.Select(sTable, stFirst, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_OK && stFirst.sName == "original" && stFirst.iCount == 7, "first client reads original version");
	Row stStale{};
	stStale.iId = stSeed.iId;
	iCode = co_await stObserver.Select(sTable, stStale, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_OK && stStale.sName == "original" && stStale.iCount == 7, "independent client reads the same version before either saves");

	stFirst.sName = "winner";
	OI::Db::BoundSql stSql;
	iCode = OI::Db::BuildVersionedUpdate(sTable, stFirst, stSql, &Row::iCount, &Row::sName);
	const auto sExpected = "UPDATE " + OI::Db::QuoteName(sTable) + " SET `sName`=?,`iCount`=`iCount`+1 WHERE `id`=? AND `iCount`=?";
	const std::vector<OI::Db::Parameter> vArgs{"winner", int64_t{8301}, uint32_t{7}};
	Expect(iBad, iCode == OI_OK && stSql.sSql == sExpected && stSql.vParameters == vArgs && stSql.stExpectedAffected == 1, "versioned SQL binds value, primary key and original version and requires one write");
	iCode = co_await stMysql.UpdateVersioned(sTable, stFirst, &Row::iCount, stError, &Row::sName);
	Expect(iBad, iCode == OI_OK && stFirst.iCount == 7, "first save changes one row and keeps the caller's original version");
	stStale.sName = "stale";
	iCode = co_await stObserver.UpdateVersioned(sTable, stStale, &Row::iCount, stError, &Row::sName);
	Expect(iBad, iCode == OI_ERR_DB_AFFECTED_ROWS && stError.sStage == "affected_rows" && stError.sMessage == "statement=1 expected=1 actual=0", "stale save reports the zero-row concurrency conflict");
	Row stSaved{};
	stSaved.iId = 8301;
	iCode = co_await stObserver.Select(sTable, stSaved, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_OK && stSaved.sName == "winner" && stSaved.iCount == 8, "winner and exactly one version increment persist");

	OI::Db::Transaction stTx;
	iCode = co_await stMysql.BeginTransaction(stTx, stError);
	Expect(iBad, iCode == OI_OK, "begin versioned transaction");
	stSaved.sName = "rolled back";
	iCode = co_await stTx.Context().UpdateVersioned(sTable, stSaved, &Row::iCount, stError);
	Expect(iBad, iCode == OI_OK, "all-column update handles the version separately");
	Row stInTransaction{};
	stInTransaction.iId = 8301;
	iCode = co_await stTx.Context().Select(sTable, stInTransaction, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_OK && stInTransaction.sName == "rolled back" && stInTransaction.iCount == 9, "observe successful write on its transaction connection before triggering conflict");
	iCode = co_await stTx.Context().UpdateVersioned(sTable, stStale, &Row::iCount, stError, &Row::sName);
	Expect(iBad, iCode == OI_ERR_DB_AFFECTED_ROWS && stError.sStage == "affected_rows", "conflict in the transaction follows its rollback path");
	iCode = co_await stTx.Commit(stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "transaction_closed", "conflicted transaction cannot commit its prior write");
	iCode = co_await stObserver.Select(sTable, stSaved, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_OK && stSaved.sName == "winner" && stSaved.iCount == 8, "conflict rolls back the earlier successful update in the same transaction");

	stSaved.sName = "batch winner";
	OI::Db::BoundSql stBatchUpdate;
	iCode = OI::Db::BuildVersionedUpdate(sTable, stSaved, stBatchUpdate, &Row::iCount, &Row::sName);
	Expect(iBad, iCode == OI_OK && stBatchUpdate.stExpectedAffected == 1, "build batch write for the current version");
	OI::Db::Batch stConflictBatch;
	stConflictBatch.Add(stBatchUpdate);
	stConflictBatch.Add(stSql); // The original write still expects version seven.
	std::vector<OI::Db::Result> vBatchResults(1);
	vBatchResults.front().iAffected = 77;
	iCode = co_await stMysql.Transaction(std::move(stConflictBatch), vBatchResults, stError);
	Expect(iBad, iCode == OI_ERR_DB_AFFECTED_ROWS && stError.sStage == "affected_rows" && stError.sMessage == "statement=2 expected=1 actual=0",
	    "batch reports the stale second statement after the first write succeeds");
	Expect(iBad, vBatchResults.size() == 1 && vBatchResults.front().iAffected == 77, "failed batch preserves caller results");
	iCode = co_await stObserver.Select(sTable, stSaved, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_OK && stSaved.sName == "winner" && stSaved.iCount == 8, "independent reader sees the first batch write rolled back");

	OI::Db::Batch stRetryBatch;
	stRetryBatch.Add(std::move(stBatchUpdate));
	iCode = co_await stMysql.Transaction(std::move(stRetryBatch), vBatchResults, stError);
	Expect(iBad, iCode == OI_OK && vBatchResults.size() == 1 && vBatchResults.front().iAffected == 1, "same current-version write can commit after rollback");
	iCode = co_await stObserver.Select(sTable, stSaved, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_OK && stSaved.sName == "batch winner" && stSaved.iCount == 9, "independent reader sees the committed name and one version increment");

	auto stAtLimit = stSaved;
	stAtLimit.iCount = (std::numeric_limits<uint32_t>::max)();
	iCode = OI::Db::BuildVersionedUpdate(sTable, stAtLimit, stSql, &Row::iCount, &Row::sName);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stSql.sSql == sExpected && stSql.vParameters == vArgs, "exhausted version fails without replacing built SQL");
	iCode = co_await stMysql.UpdateVersioned(sTable, stFirst, &Row::iId, stError, &Row::sName);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement", "primary key cannot be used as incrementing version");
	iCode = co_await stMysql.UpdateVersioned(sTable, stFirst, &Row::iCount, stError, &Row::iCount);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement", "explicit assignment of version is rejected");
	OI::Db::Result stDeleted;
	iCode = co_await stMysql.Delete(sTable, stSaved, stDeleted, stError);
	Expect(iBad, iCode == OI_OK && stDeleted.iAffected == 1, "delete the previously observed row");
	iCode = co_await stObserver.UpdateVersioned(sTable, stSaved, &Row::iCount, stError, &Row::sName);
	Expect(iBad, iCode == OI_ERR_DB_AFFECTED_ROWS && stError.sMessage == "statement=1 expected=1 actual=0", "save of a deleted row with its last known version reports a zero-row conflict");
	iCode = co_await stObserver.Select(sTable, stSaved, stError, &Row::sName, &Row::iCount);
	Expect(iBad, iCode == OI_ERR_NOT_FOUND, "versioned save cannot resurrect a deleted row");
	LOG_TRACE("mysql versioned update bad=%d", iBad);
	co_return iBad;
}
