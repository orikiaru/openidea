#include "test_db.h"
#include "framework_protocol/oi_rpcdata_servicelease.h"
#include "oi_db_select.h"
#include "oi_log.h"

OI::Coro::TaskResult<int32_t> TestDb::CheckSelectExpressions(OI::Db::Client& stMysql, const std::string& sTable, const std::string& sPeers)
{
	using Q = OI::Db::SqlSelect;
	using Owner = OI::RpcData::DbSample;
	using Peer = OI::RpcData::ServiceLease;
	int32_t iBad = 0;
	OI::Db::Error stError;
	const auto stOwner = Q::Table<Owner>("a", sTable);
	const auto stPeer = Q::Table<Peer>("p", sPeers);
	const auto stOther = Q::Table<Peer>("other", sPeers);
	const auto stId = stOwner.Col(&Owner::iId);
	const auto stPeerId = stPeer.Col(&Peer::iId);
	const auto stOtherId = stOther.Col(&Peer::iId);
	const auto stName = stPeer.Col(&Peer::sName);
	const auto stKey = Q::Concat(Q::Value("key-"), stId);
	const auto stOn = (stKey == Q::Concat(Q::Value("key-"), stPeerId)) && (stPeer.Col(&Peer::sZone) == Q::Value("on"));
	const auto stLink = (stOtherId == stId) && (stOther.Col(&Peer::sName) == Q::Value("hidden"));
	const auto stBase = Q(stOwner).LeftJoin(stPeer, stOn).LeftJoin(stOther, stLink).Where(stId <= Q::Value(6103));
	struct Match
	{
		int64_t iId = 0;
		std::optional<int64_t> stPeer;
		std::optional<int64_t> stOther;
	};
	const OI::Db::RowMapping<Match> stMapping{{"id", &Match::iId}, {"peer", &Match::stPeer}, {"other_id", &Match::stOther}};
	const auto stMatches = stBase.Distinct().OrderBy(stId).Select(stId.As("id"), stPeerId.As("peer"), stOtherId.As("other_id"));
	std::vector<Match> vMatches;
	auto iCode = co_await stMysql.QueryRows(stMatches.ToSql(), stMapping, vMatches, stError);
	Expect(iBad, iCode == OI_OK && vMatches.size() == 3 && vMatches[0].iId == 6101 && vMatches[0].stPeer == 6101 && !vMatches[0].stOther && vMatches[1].iId == 6102 && !vMatches[1].stPeer && vMatches[1].stOther == 6102 && vMatches[2].iId == 6103 && !vMatches[2].stPeer && !vMatches[2].stOther, "expression joins retain missing rows and distinct removes duplicates");
	const auto stExists = Q(stPeer).Where((stPeerId == stId) && (stName == Q::Value("red"))).Exists();
	const auto stCorrelated = Q(stOwner).Where(stExists).Select(stId.As("id")).ToSql();
	uint64_t iMatched = 0;
	iCode = co_await stMysql.Scalar(stCorrelated.sSql, stCorrelated.vParameters, iMatched, stError);
	Expect(iBad, iCode == OI_OK && iMatched == 6101, "correlated EXISTS binds the outer key");
	Expect(iBad, Q(stOther).Where(stExists).Select(stOtherId.As("id")).ToSql().sSql.empty(), "unbound outer reference rejected");
	Expect(iBad, Q(stOwner).Join(stOwner, stId == stId).Select(stId.As("id")).ToSql().sSql.empty(), "duplicate source rejected");
	Expect(iBad, Q(stOwner).Select(stId.As("bad.name")).ToSql().sSql.empty(), "alias cannot contain SQL syntax");
	Expect(iBad, Q(stOwner).Select(stId.As("id"), stId.As("ID")).ToSql().sSql.empty(), "duplicate output alias rejected");
	Expect(iBad, Q(stOwner).Select(stOwner.Col(&Owner::sCache).As("bad")).ToSql().sSql.empty(), "unmapped expression rejected");
	const auto stPageId = stId.As("owner_id");
	const auto stTop = Q(stOwner).Where(stId <= Q::Value(6103)).OrderBy(stId, true).Take(2).Select(stPageId);
	Expect(iBad, stTop.Join(stPeer, stOn).ToSql().sSql.empty(), "page must be closed before a later join");
	const auto stPage = stTop.AsTable("page");
	const auto stCopiedId = stPageId;
	const auto stSelectedId = stPage.Col(stCopiedId);
	Expect(iBad, !Q(stPage).Select(stPage.Col(stPageId).As("id")).ToSql().sSql.empty(), "original projection can be referenced");
	const auto stForeign = Q::Table<Owner>("unbound", sTable);
	const auto stBalance = stForeign.Col(&Owner::iBalance).As("owner_id");
	Expect(iBad, Q(stPage).Select(stPage.Col(stBalance).As("balance")).ToSql().sSql.empty(), "unselected same-name projection rejected");
	const auto stRecreated = stId.As("owner_id");
	Expect(iBad, Q(stPage).Select(stPage.Col(stRecreated).As("id")).ToSql().sSql.empty(), "new alias with identical expression rejected");
	const auto stLabel = Q::Value("selected").As("label");
	const auto stLabelTable = Q(stOwner).Select(stLabel).AsTable("labels");
	const auto stInvalid = stOwner.Col(&Owner::sCache).As("label");
	Expect(iBad, Q(stLabelTable).Select(stLabelTable.Col(stInvalid).As("label")).ToSql().sSql.empty(), "unmapped alias cannot borrow a selected name");
	const auto stJoined = Q(stPage).LeftJoin(stPeer, stSelectedId == stPeerId).OrderBy(stSelectedId);
	const auto stText = Q::Coalesce(stName, Q::Value("missing"));
	const auto stJson = Q::CaseWhen(stPeerId.IsNull(), Q::Value("bad"), Q::Value("{\"x\":\"ok\"}"));
	const auto stExtract = Q::JsonUnquote(Q::JsonExtract(stJson, "$.x"));
	const auto stGuard = Q::JsonValid(stJson) && (Q::Length(stText) <= Q::Value(6));
	const auto stSafe = Q::CaseWhen(stGuard, stExtract, Q::Substr(stText, 1, 3));
	const auto stEpoch = Q::UnixTimestamp(Q::Value("2024-01-01 12:00:00"));
	const auto stAudit = stJoined.MaxExecutionTime(2500).Select(stSelectedId.As("id"), stSafe.As("label"), stEpoch.As("epoch")).ToSql();
	Expect(iBad, stAudit.sSql.starts_with("SELECT /*+ MAX_EXECUTION_TIME(2500) */ ") && stAudit.sSql.find("$.x") == std::string::npos && stAudit.sSql.find("LIMIT ?") < stAudit.sSql.find("LEFT JOIN"), "hint and derived LIMIT precede body lookup, JSON path bound");
	struct Audit
	{
		int64_t iId = 0;
		std::string sLabel;
		uint64_t iEpoch = 0;
	};
	const OI::Db::RowMapping<Audit> stAuditMap{{"label", &Audit::sLabel}, {"id", &Audit::iId}, {"epoch", &Audit::iEpoch}};
	std::vector<Audit> vAudit;
	iCode = co_await stMysql.QueryRows(stAudit, stAuditMap, vAudit, stError);
	if (iCode != OI_OK || vAudit.size() != 2)
	{
		LOG_ERROR("mysql audit projection code=%d stage=%s native=%u rows=%zu", iCode, stError.sStage.c_str(), stError.iNativeCode, vAudit.size());
	}
	Expect(iBad, iCode == OI_OK && vAudit.size() == 2 && vAudit[0].iId == 6102 && vAudit[0].sLabel == "ok" && vAudit[0].iEpoch > 0 && vAudit[1].iId == 6103 && vAudit[1].sLabel == "mis", "derived top rows and guarded JSON extraction");
	struct Totals
	{
		uint64_t iRows = 0;
		uint64_t iOwners = 0;
		uint64_t iMissing = 0;
		int64_t iScore = 0;
	};
	const auto stStats = stBase.Select(Q::Count().As("total"), Q::CountDistinct(stId).As("owners"), Q::CountIf(stPeerId.IsNull()).As("missing"),
	    Q::Sum(Q::CaseWhen(stPeerId.IsNull(), Q::Value(1), Q::Value(3))).As("score"));
	const OI::Db::RowMapping<Totals> stTotals{{"total", &Totals::iRows}, {"owners", &Totals::iOwners}, {"missing", &Totals::iMissing}, {"score", &Totals::iScore}};
	std::vector<Totals> vTotals;
	iCode = co_await stMysql.QueryRows(stStats.ToSql(), stTotals, vTotals, stError);
	Expect(iBad, iCode == OI_OK && vTotals.size() == 1 && vTotals[0].iRows == 4 && vTotals[0].iOwners == 3 && vTotals[0].iMissing == 2 && vTotals[0].iScore == 8,
	    "multiple aggregates share the same joined rows");
	LOG_TRACE("mysql select expressions bad=%d", iBad);
	co_return iBad;
}
