#include "test_db.h"
#include "framework_protocol/oi_rpcdata_servicelease.h"
#include "oi_db_table.h"
#include "oi_log.h"

OI::Coro::TaskResult<int32_t> TestDb::CheckQueryRelations(OI::Db::Client& stMysql, OI::Db::Client& stSmall, const std::string& sTable, const std::string& sPeers)
{
	using OI::Db::Cond;
	using OI::RpcData::DbSample;
	using OI::RpcData::ServiceLease;
	OI::Db::Error stError;
	int32_t iBad = 0;
	std::vector<ServiceLease> vPeers;
	for (const auto& [iId, sName, sZone] : std::array<std::tuple<int32_t, std::string, std::string>, 4>{{{6101, "red", "on"}, {6101, "", "on"}, {6102, "hidden", "off"}, {9000, "right-only", "on"}}})
	{
		ServiceLease stPeer{};
		stPeer.iId = iId;
		stPeer.sName = sName;
		stPeer.sZone = sZone;
		vPeers.push_back(std::move(stPeer));
	}
	int32_t iCode = co_await stMysql.Insert(sPeers, vPeers, stError);
	if (iCode != OI_OK)
	{
		LOG_ERROR("mysql join seed failed code=%d stage=%s", iCode, stError.sStage.c_str());
		co_return 1;
	}
	const auto stOwners = stMysql.Set<DbSample>(sTable).Where(Cond(&DbSample::iId).In({6101, 6102, 6103}));
	const auto stPeers = stMysql.Set<ServiceLease>(sPeers).Where(Cond(&ServiceLease::sZone) == "on");
	const auto stJoin = stOwners.Join(stPeers, &DbSample::iId, &ServiceLease::iId);
	const auto stLeft = stOwners.LeftJoin(stPeers, &DbSample::iId, &ServiceLease::iId);
	std::vector<std::pair<int64_t, std::string>> vMatches;
	iCode = co_await stJoin.Select(&DbSample::iId, &ServiceLease::sName).ToList(vMatches, stError);
	std::sort(vMatches.begin(), vMatches.end());
	const std::vector<std::pair<int64_t, std::string>> vExpected{{6101, ""}, {6101, "red"}};
	Expect(iBad, iCode == OI_OK && vMatches == vExpected, "inner join returns both matching children and neither unmatched side");

	const auto stPeerKey = std::make_tuple(&ServiceLease::iId, &ServiceLease::sName);
	std::vector<std::pair<std::string, std::string>> vSelf;
	iCode = co_await stPeers.Join(stPeers, stPeerKey, stPeerKey).Select(&ServiceLease::sName, &ServiceLease::sName).ToList(vSelf, stError);
	std::sort(vSelf.begin(), vSelf.end());
	const std::vector<std::pair<std::string, std::string>> vExpectedSelf{{"", ""}, {"red", "red"}, {"right-only", "right-only"}};
	Expect(iBad, iCode == OI_OK && vSelf == vExpectedSelf, "composite self join matches both keys even when first key repeats");

	using LeftItem = std::pair<int64_t, std::optional<std::string>>;
	std::vector<LeftItem> vItems;
	iCode = co_await stLeft.Select(&DbSample::iId, &ServiceLease::sName).ToList(vItems, stError);
	std::sort(vItems.begin(), vItems.end());
	const std::vector<LeftItem> vExpectedLeft{{6101, ""}, {6101, "red"}, {6102, std::nullopt}, {6103, std::nullopt}};
	Expect(iBad, iCode == OI_OK && vItems == vExpectedLeft, "left join preserves filtered-out child and missing child, distinguishes empty from absent");

	std::vector<std::pair<DbSample, std::optional<ServiceLease>>> vFull;
	iCode = co_await stLeft.ToList(vFull, stError);
	std::vector<LeftItem> vFullKeys;
	for (const auto& [stOwner, stPeer] : vFull)
	{
		std::optional<std::string> stName;
		if (stPeer)
		{
			Expect(iBad, stPeer->iId == stOwner.iId && stPeer->sZone == "on", "both full schemas decode their own id and zone");
			stName = stPeer->sName;
		}
		Expect(iBad, stOwner.sArticle.size() == 65536 && stOwner.mJsonFlags == MakeFullRow().mJsonFlags, "left fields retain JSON and payload");
		vFullKeys.emplace_back(stOwner.iId, std::move(stName));
	}
	std::sort(vFullKeys.begin(), vFullKeys.end());
	Expect(iBad, iCode == OI_OK && vFullKeys == vExpectedLeft, "whole-row left join preserves both sides and multiplicity");

	const auto stSmallOwners = stSmall.Set<DbSample>(sTable).Where(Cond(&DbSample::iId) == 6101);
	const auto stSmallPeers = stSmall.Set<ServiceLease>(sPeers).Where(Cond(&ServiceLease::sZone) == "on").OrderByDescending(&ServiceLease::sName).Take(2);
	using LeftFields = std::tuple<int64_t, std::string>;
	using RightFields = std::tuple<int32_t, std::string>;
	std::vector<std::pair<LeftFields, RightFields>> vNames;
	const auto stColumns = stSmallOwners.Join(stSmallPeers, &DbSample::iId, &ServiceLease::iId)
	                           .Select(std::make_tuple(&DbSample::iId, &DbSample::sName), std::make_tuple(&ServiceLease::iId, &ServiceLease::sName));
	iCode = co_await stColumns.ToList(vNames, stError);
	const std::vector<std::pair<LeftFields, RightFields>> vExpectedNames{{{6101, "Q%_!alpha"}, {6101, "red"}}};
	Expect(iBad, iCode == OI_OK && vNames == vExpectedNames, "paged right source preserves bound order and only selected columns cross byte budget");
	iCode = co_await stOwners.Join(stSmallPeers, &DbSample::iId, &ServiceLease::iId).Select(&DbSample::iId, &ServiceLease::sName).ToList(vMatches, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && stError.sStage == "build_statement" && vMatches == vExpected, "join rejects distinct client pool");
	iCode = co_await stOwners.Join(stPeers, &DbSample::sCache, &ServiceLease::sName).Select(&DbSample::iId, &ServiceLease::sName).ToList(vMatches, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && vMatches == vExpected, "unmapped join key does not broaden query");
	const auto stInvalid = std::make_tuple(&DbSample::iId, &DbSample::sCache);
	iCode = co_await stOwners.LeftJoin(stPeers, stInvalid, stPeerKey).Select(&DbSample::iId, &ServiceLease::sName).ToList(vItems, stError);
	Expect(iBad, iCode == OI_ERR_INVALID_ARGUMENT && vItems == vExpectedLeft, "invalid last composite key does not fall back to a partial match");

	const auto stPage = stOwners.OrderBy(&DbSample::iId).Skip(1).Take(2);
	std::vector<std::pair<uint32_t, uint64_t>> vCounts;
	iCode = co_await stPage.GroupBy(&DbSample::iCount).Count(vCounts, stError);
	std::sort(vCounts.begin(), vCounts.end());
	const std::vector<std::pair<uint32_t, uint64_t>> vExpectedCounts{{5, 1}, {7, 1}};
	Expect(iBad, iCode == OI_OK && vCounts == vExpectedCounts, "group count consumes filtered page");
	std::vector<std::pair<uint32_t, int64_t>> vSums;
	iCode = co_await stOwners.GroupBy(&DbSample::iCount).Sum(&DbSample::iSecret, vSums, stError);
	std::sort(vSums.begin(), vSums.end());
	const std::vector<std::pair<uint32_t, int64_t>> vExpectedSums{{5, -4294967296LL}, {7, -2147483648LL}};
	Expect(iBad, iCode == OI_OK && vSums == vExpectedSums, "group sum widens signed integers");
	iCode = co_await stOwners.GroupBy(&DbSample::iCount).Sum(&DbSample::iToken, vCounts, stError);
	Expect(iBad, iCode == OI_ERR_DECODE && stError.sStage == "decode_row" && vCounts == vExpectedCounts, "unrepresentable unsigned SUM preserves output");
	iCode = co_await stOwners.Take(0).GroupBy(&DbSample::iCount).Count(vCounts, stError);
	Expect(iBad, iCode == OI_OK && vCounts.empty(), "empty grouped input produces no groups");
	LOG_TRACE("mysql query relations bad=%d", iBad);
	int32_t iPageBad = 0;
	const auto stByOwner = stLeft.OrderBy(&DbSample::iId).ThenByDescending(&ServiceLease::sName);
	std::vector<int32_t> vFlags;
	iCode = co_await stByOwner.Select(&DbSample::bActive).ToList(vFlags, stError);
	Expect(iPageBad, iCode == OI_OK && vFlags == std::vector<int32_t>{1, 1, 0, 1}, "left boolean column returns integer flags including unmatched owners");
	const auto stAllPeers = stMysql.Set<ServiceLease>(sPeers);
	const auto stByPeer = stAllPeers.Join(stOwners, &ServiceLease::iId, &DbSample::iId).OrderBy(&ServiceLease::iId);
	iCode = co_await stByPeer.SelectRight(&DbSample::bActive).ToList(vFlags, stError);
	Expect(iPageBad, iCode == OI_OK && vFlags == std::vector<int32_t>{1, 1, 0}, "inner join right boolean column returns integer flags");
	const auto stOptionalOwner = stAllPeers.LeftJoin(stOwners, &ServiceLease::iId, &DbSample::iId).OrderBy(&ServiceLease::iId);
	std::vector<std::optional<bool>> vOptionalFlags;
	iCode = co_await stOptionalOwner.SelectRight(&DbSample::bActive).ToList(vOptionalFlags, stError);
	const std::vector<std::optional<bool>> vExpectedFlags{true, true, false, std::nullopt};
	Expect(iPageBad, iCode == OI_OK && vOptionalFlags == vExpectedFlags, "right boolean column distinguishes false from a missing row");
	std::vector<std::pair<int32_t, bool>> vPeerFlags;
	iCode = co_await stByPeer.Select(&ServiceLease::iId, &DbSample::bActive).ToList(vPeerFlags, stError);
	const std::vector<std::pair<int32_t, bool>> vExpectedPeerFlags{{6101, true}, {6101, true}, {6102, false}};
	Expect(iPageBad, iCode == OI_OK && vPeerFlags == vExpectedPeerFlags, "two-sided projection retains the boolean field type");
	std::vector<int64_t> vOwners;
	iCode = co_await stByOwner.Skip(1).Take(2).Select(&DbSample::iId).ToList(vOwners, stError);
	const std::vector<int64_t> vExpectedOwners{6101, 6102};
	Expect(iPageBad, iCode == OI_OK && vOwners == vExpectedOwners, "page counts joined rows including two children of first owner");
	std::vector<std::optional<std::string>> vChildren;
	iCode = co_await stByOwner.SelectRight(&ServiceLease::sName).Take(3).Skip(1).ToList(vChildren, stError);
	const std::vector<std::optional<std::string>> vExpectedChildren{std::string(), std::nullopt};
	Expect(iPageBad, iCode == OI_OK && vChildren == vExpectedChildren, "right-only left join distinguishes empty string from absent row");
	const auto stExport = stByOwner.SelectRight(&ServiceLease::sName).Take(3).Skip(1).ToSql();
	OI::Db::Result stRaw;
	iCode = co_await stMysql.Call(stExport.sSql, stExport.vParameters, stRaw, stError);
	Expect(iPageBad, iCode == OI_OK && stRaw.vRows.size() == 2 && stRaw.vRows.front().at("r0").as_string().empty() && stRaw.vRows.back().at("r0").is_null(), "replay exported joined page preserves empty string and missing row");
	iCode = co_await stByOwner.Take(3).OrderByDescending(&DbSample::iId).Take(1).SelectLeft(&DbSample::iId).ToList(vOwners, stError);
	Expect(iPageBad, iCode == OI_OK && vOwners == std::vector<int64_t>{6102}, "ordering after Take only reorders the already selected joined page");
	const auto stSelf = stPeers.Join(stPeers, &ServiceLease::iId, &ServiceLease::iId);
	std::vector<std::string> vRightNames;
	iCode = co_await stSelf.OrderBy(&ServiceLease::sName, OI::Db::JoinSide::Left).ThenByDescending(&ServiceLease::sName, OI::Db::JoinSide::Right).Take(2).SelectRight(&ServiceLease::sName).ToList(vRightNames, stError);
	const std::vector<std::string> vExpectedRight{"red", ""};
	Expect(iPageBad, iCode == OI_OK && vRightNames == vExpectedRight, "self join sorts left and right columns independently");
	iCode = co_await stJoin.OrderBy(&DbSample::sCache).Select(&ServiceLease::sName).ToList(vRightNames, stError);
	Expect(iPageBad, iCode == OI_ERR_INVALID_ARGUMENT && vRightNames == vExpectedRight, "unmapped sort key fails without replacing output");
	iCode = co_await stJoin.Take(0).SelectRight(&ServiceLease::sName).ToList(vRightNames, stError);
	Expect(iPageBad, iCode == OI_OK && vRightNames.empty(), "joined empty page remains empty");
	LOG_TRACE("mysql joined projection and paging bad=%d", iPageBad);
	co_return iBad + iPageBad;
}
