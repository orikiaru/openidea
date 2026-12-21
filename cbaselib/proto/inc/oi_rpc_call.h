#pragma once

#include "oi_bytes_stream.h"
#include "oi_session_manager.h"
#include "oi_singleton.h"
#include "oi_lock.h"
#include <array>
#include <atomic>
#include <coroutine>
#include <exception>
#include <functional>
#include <list>
#include <map>
#include <memory>
#include <optional>
#include <unordered_map>
#include <utility>
namespace OI
{
namespace Rpc
{
class ProtoSessionManager;

// 请求的提交目标。应用客户端和路由连接共用发送/撤销逻辑，连接不再冒充管理器。
// Request submission target. Clients and routes share send and cancellation logic without treating connections as managers.
struct RpcSender
{
	// 这条调用所属的会话管理器。
	// Session manager for this call.
	::OI::Net::SessionManager* pManager = nullptr;
	// fnSubmit / fnDrop 的第一个参数，一般是管理器或路由自己。
	// First argument to fnSubmit and fnDrop, usually the manager or route itself.
	void* pContext = nullptr;
	// 连接就绪后把调用号和包体发出去。
	// Send the call ID and payload once connected.
	void (*fnSubmit)(void*, uint64_t, const ::OI::Base::Bytes&) = nullptr;
	// 调用取消或失败时丢掉还没发出的那一份。
	// Discard any unsent copy if the call fails or is cancelled.
	void (*fnDrop)(void*, uint64_t) = nullptr;
	::OI::Net::SessionManager& Manager() const
	{
		return *pManager;
	}
	void SubmitCall(uint64_t iCallId, const ::OI::Base::Bytes& stData)
	{
		fnSubmit(pContext, iCallId, stData);
	}
	void DropPendingCall(uint64_t iCallId)
	{
		fnDrop(pContext, iCallId);
	}
};

struct RpcAdmissionLease
{
	std::pair<::OI::Net::SessionManager*, sid_t> stKey;
	size_t iBytes = 0;
	bool bAcquired = false;
	RpcAdmissionLease() = default;
	RpcAdmissionLease(const RpcAdmissionLease&) = delete;
	RpcAdmissionLease(RpcAdmissionLease&& stOther) noexcept
	    : stKey(stOther.stKey), iBytes(stOther.iBytes), bAcquired(std::exchange(stOther.bAcquired, false))
	{
	}
	~RpcAdmissionLease();
};

// 处理函数拿到的游标已经越过调用号；额度和会话租约随根协程闭包存活。
// The handler cursor is past the call ID. The admission and session leases live with the root coroutine closure.
struct RpcDelivery
{
	::OI::Net::SessionManager* pManager = nullptr;
	sid_t iSessionId = INVALID_SID;
	uint64_t iRawCallId = 0;
	RpcAdmissionLease stLease;
	std::shared_ptr<void> pOwner;
};
using RpcHandleFn = std::function<void(::OI::Base::BytesStream&, RpcDelivery&&)>;

// 调用方给出的超时不是正数时，打错误日志并改用 30 秒。省略参数仍走各接口自己的默认 180 秒。
// Log a nonpositive timeout and substitute 30 seconds. Omitting the argument retains the API's 180-second default.
constexpr int64_t kFallbackRpcTimeoutMilliseconds = 30000;
int64_t NormalizeRpcTimeoutMilliseconds(int64_t iTimeoutMilliseconds);

// 分片逐个取快照，用于诊断；有并发请求时不保证全局同一时刻的一致性。
// Snapshot one shard at a time for diagnostics. Concurrent requests can prevent a consistent global snapshot.
struct RpcWaitStats
{
	// 还在等回包的调用数。
	// Calls awaiting replies.
	size_t iCalls = 0;
	// 挂在超时链上的节点数。
	// Nodes on timeout lists.
	size_t iExpirations = 0;
	// 超时分桶里非空的桶数。
	// Nonempty timeout buckets.
	size_t iBuckets = 0;
	// 按会话索引的调用数。
	// Calls indexed by session.
	size_t iSessionEntries = 0;
	// 有在途调用的会话数。
	// Sessions with calls in flight.
	size_t iSessionBuckets = 0;
};
// 进程里所有在途 RPC 调用的等待表和请求额度。调用号按分片加锁，任意线程可调；超时由每跳的 OnTickUpdate 扫。
// Process-wide RPC wait table and admission limits. Call IDs use per-shard locks for access from any thread. OnTickUpdate checks deadlines every tick.
class RpcCallManager
{
	DECLARE_SINGLETON(RpcCallManager)

  public:
	// 返回调用号；停服后返回 0，不再登记。回包、超时或 Wake 只有一个能完成调用。
	// 回包回调携带实际匹配的 sid，日志不得用可能已重连的当前会话替代来源。
	// Return a call ID, or 0 after shutdown when registration stops. Only one of reply, timeout and Wake can complete a call.
	// Reply callbacks carry the matching sid. Log that source even if the current session has reconnected.
	uint64_t Bind(::OI::Net::SessionManager* pManager,
	    sid_t iSessionId,
	    proto_type_t iResponseId,
	    std::coroutine_handle<> stHandle,
	    int32_t* pResult,
	    int64_t iTimeoutMilliseconds,
	    std::function<bool(::OI::Base::BytesStream&, sid_t)> fnDecode,
	    std::function<void()> fnResume,
	    std::shared_ptr<std::atomic<int32_t>> pGuard = {},
	    RpcSender* pSender = nullptr);
	bool Wake(uint64_t iCallId, int32_t iCode, ::OI::Base::BytesStream* pBody);
	// 取走等待项且不调用完成回调。已经在回调里的，等 WaitGuard 归零。
	// Remove the waiter without invoking completion. If a callback is running, wait until WaitGuard reaches zero.
	void Abandon(uint64_t iCallId);
	static void WaitGuard(const std::shared_ptr<std::atomic<int32_t>>& pGuard);
	// 这条会话上的在途调用全部回 OI_ERR_CONNECT。
	// Complete all outstanding calls on this session with OI_ERR_CONNECT.
	void FailSession(::OI::Net::SessionManager* pManager, sid_t iSessionId);
	// 连接还没好，这条调用先别发。调用号已经不在表里返回 false。
	// Defer sending until connected. Return false if the call ID has left the table.
	bool MarkAwaitingConnect(uint64_t iCallId);
	// 连接好了，把调用记到这个会话上，并清掉等待连接标记。调用号不在返回 false。
	// On connection, associate the call with this session and clear the waiting flag. Return false if the call ID is absent.
	bool ClaimSend(uint64_t iCallId, sid_t iSessionId);
	// 回包按调用号交给 Bind 登记的等待项，请求交给 pManager 自己处理表里该协议号的处理协程。都没有就把包丢掉。
	// Match replies by call ID to waiters registered with Bind. Dispatch requests by protocol ID to pManager's handler coroutine. Drop unmatched packets.
	bool Deliver(proto_type_t iId, ::OI::Base::BytesStream& stBody, ProtoSessionManager* pManager, sid_t iSessionId);
	// 各分片在途调用的合计。并发请求下不是同一时刻的快照。
	// Sum outstanding calls across shards. With concurrent requests the counts can reflect different instants.
	RpcWaitStats WaitStats();
	// 这条会话上已发出、还在等回包的调用数。等连接的不算。
	// Calls sent on this session and still awaiting replies. Excludes calls waiting for connection.
	size_t SessionCalls(::OI::Net::SessionManager* pManager, sid_t iSessionId);
	// 读取进程级 RPC 在途限制；非法配置令模块初始化失败。
	// Read the process-wide RPC limit. Invalid configuration fails module initialization.
	int32_t InitAdmission();
	// RpcAdmissionLease 析构时归还额度。
	// The RpcAdmissionLease destructor returns the quota.
	void ReleaseAdmission(const RpcAdmissionLease& stLease);
	// 记录失败阶段和调用关联信息；日志失败不能打断原来的错误回执/收尾。
	// Log the failure stage and call identifiers. Logging failures must not interrupt the original error reply or cleanup.
	static void ReportError(::OI::Coro::Token iToken, uint64_t iCallId, sid_t iSessionId,
	    proto_type_t iProtocolId, const char* pStage, std::exception_ptr stError) noexcept;
	// 发出已编码的回包。发送失败或抛异常都关这条会话。
	// Send the encoded reply. Close the session on send failure or exception.
	static void SendReply(::OI::Coro::Token iToken, ::OI::Net::SessionManager* pManager, sid_t iSessionId,
	    uint64_t iCallId, proto_type_t iResponseId, const ::OI::Base::Bytes& stFrame);
	// 只带调用号和 OI_ERR_FAIL 的回执。连这个都编不出来就关会话。
	// Reply with only the call ID and OI_ERR_FAIL. Close the session if even this cannot be encoded.
	static void SendFailureReply(::OI::Coro::Token iToken, ::OI::Net::SessionManager* pManager, sid_t iSessionId,
	    uint64_t iCallId, proto_type_t iResponseId);
	// 每跳扫一遍到期的调用。
	// Check for expired calls every tick.
	::OI::Coro::Task OnTickUpdate(uint64_t iNowMilliseconds);

  private:
	RpcCallManager() = default;

	using SessionKey = std::pair<::OI::Net::SessionManager*, sid_t>;
	struct Expire
	{
		int64_t iDeadlineMilliseconds;
		uint64_t iCallId;
	};
	using ExpireBuckets = std::map<int64_t, std::list<Expire>>;
	struct Slot
	{
		RpcSender* pSender = nullptr;
		::OI::Net::SessionManager* pManager;
		sid_t iSessionId;
		std::coroutine_handle<> stHandle;
		int32_t* pResult;
		std::function<bool(::OI::Base::BytesStream&, sid_t)> fnDecode;
		std::function<void()> fnResume;
		proto_type_t iResponseId;
		uint64_t iCallId;
		bool bAwaitingConnect;
		bool bGuardArmed = false;
		std::shared_ptr<std::atomic<int32_t>> pGuard;
		bool bHasExpiry = false;
		bool bIndexed = false;
		std::list<uint64_t>::iterator stSessionIndex;
		ExpireBuckets::iterator stExpiryBucket;
		std::list<Expire>::iterator stExpiry;
	};
	// 按绝对截止时间所在刻度分桶；槽持索引，完成时 O(1) 摘除节点。
	// Bucket by absolute deadline tick. Each slot stores an index for O(1) removal on completion.
	struct Shard
	{
		::OI::Thread::Mutex stMutex;
		std::unordered_map<uint64_t, Slot> mSlots;
		ExpireBuckets mExpire;
		std::map<SessionKey, std::list<uint64_t>> mSessions;
	};
	struct AdmissionUsage
	{
		size_t iCount = 0;
		size_t iBytes = 0;
	};
	static constexpr uint64_t kShardCount = 64;
	static constexpr int64_t kBucketMilliseconds = 200;

	Shard& ShardOf(uint64_t iCallId);
	static std::list<uint64_t>::iterator AddSessionIndex(Shard& stShard, const Slot& stSlot, sid_t iSessionId);
	static void RemoveSessionIndex(Shard& stShard, Slot& stSlot);
	static void ArmGuard(Slot& stSlot);
	static void RemoveExpiry(Shard& stShard, Slot& stSlot);
	static void FinishSlot(Slot& stSlot, int32_t iCode, ::OI::Base::BytesStream* pBody);
	bool TakeSlot(uint64_t iCallId, Slot& stOutput, ::OI::Net::SessionManager* pManager = nullptr, sid_t iSessionId = 0, proto_type_t iResponseId = 0);
	void Sweep();
	void Stop();
	// 调用者持 m_stAdmissionLocker。第一次用到时读配置，非法抛 invalid_argument，下次再读。
	// The caller holds m_stAdmissionLocker. Read configuration on first use. Invalid values throw invalid_argument and trigger a retry on next use.
	void LoadAdmissionLocked();
	std::optional<RpcAdmissionLease> AcquireAdmission(::OI::Net::SessionManager* pManager, sid_t iSessionId, size_t iBytes);

	std::array<Shard, kShardCount> m_vShards;
	std::atomic<uint64_t> m_iCallSeq{1};
	std::atomic<bool> m_bStopHandlerRegistered{false};
	::OI::Thread::Mutex m_stAdmissionLocker;
	bool m_bAdmissionLoaded = false;
	AdmissionUsage m_stAdmissionTotal;
	std::map<SessionKey, AdmissionUsage> m_mAdmissionSessions;
	size_t m_iMaxCount = 65536;
	size_t m_iMaxBytes = 64 * 1024 * 1024;
	size_t m_iSessionMaxCount = 4096;
	size_t m_iSessionMaxBytes = 16 * 1024 * 1024;
};

}
}
