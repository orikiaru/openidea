#pragma once
#include "oi_registry.h"
#include "oi_rpc_session_manager.h"
#include <atomic>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace OI
{
namespace Base
{

// 连 registry 的客户端。应用层只在配置里写 service。
// 起服时同步登记、同步拉取一次，之后连接、补登记、心跳、整量拉取都由内部 Update 周期处理，结果写进 ServiceTable。
// 运行期选路只读本地缓存，不向 registry 发请求。收发走现成的协议管理器，只收回包，不登记请求处理。
// Registry client. Applications only need to configure the service name.
// Register and fetch once synchronously at startup. Periodic updates then handle connecting, re-registering, heartbeats and full refreshes of ServiceTable.
// Runtime routing reads only the local cache. The protocol manager receives replies without registering request handlers.
class RegistryClient : public ::OI::Rpc::ProtoSessionManager
{
	DECLARE_SINGLETON(RegistryClient)
	RegistryClient();

  public:
	virtual ~RegistryClient();
	// 起服：StartServer 成功后由框架调用，同步登记当前管理器的监听地址。无须登记时返回 OI_OK。
	// At startup the framework calls this after StartServer succeeds to register the manager's listening address synchronously. Return OI_OK if registration is unnecessary.
	int32_t Publish(const std::string& sSection, const std::string& sIp, const std::string& sPort);
	// 起服：同步强制拉一次这个名字下的全部实例，写进本地缓存，之后由周期拉取维护。会占住调用线程。
	// Publish、PullSync、Lookup 要真正等待时，在 poll 回调里（含定时器回调）调用会抛 logic_error。
	// At startup, block the caller to fetch all instances of this name into the cache. Periodic pulls keep the cache current.
	// Publish, PullSync and Lookup throw logic_error inside poll callbacks, including timers, if they would need to wait.
	int32_t PullSync(const std::string& sName, std::vector<ServiceInstance>& vList);
	// 起服：PullSync 后按实例号最小选一台。没配 [Registry] 或查不到返回错误码，调用方继续用配置里的 ip/port。
	// At startup, use the lowest instance ID after PullSync. If [Registry] is absent or lookup fails, return an error so the caller can use the configured IP and port.
	int32_t Lookup(const std::string& sName, std::string& sIp, std::string& sPort);
	// 运行期：读本地缓存，不发请求。还没拉到过返回 false，名字会加进周期拉取，下一次秒更新就拉。
	// At runtime, read the local cache without sending. If never fetched, return false and schedule this name for the next one-second update and subsequent pulls.
	bool Snapshot(const std::string& sName, std::vector<ServiceInstance>& vList);
	// 会话管理器跟着这个名字的单台走。没配 [Registry] 时什么都不做。
	// Have the session manager follow one instance of this name. Do nothing without [Registry].
	int32_t Watch(::OI::Net::SessionManager* pManager, const std::string& sName);
	// 会话管理器收整份名单，vInitial 是它已经拿到的那份。新订阅者在下一次成功拉取时收到名单，即使名单未变化。
	// The session manager receives the entire list. vInitial holds its current copy. New subscribers receive the next successful pull even if unchanged.
	int32_t WatchList(::OI::Net::SessionManager* pManager, const std::string& sName, const std::vector<ServiceInstance>& vInitial);
	// 配了 Registry.ip，或没有 registry 但写了本地 instances。名单配置不合法时也返回真，调用方再取 ConfigStatus。
	// True if Registry.ip or a standalone local instance list is configured. Even invalid lists return true, so check ConfigStatus next.
	bool Configured();
	// 本地名单是否能用。不合法返回错误码。
	// Check whether the local list is usable. Return an error code for invalid configuration.
	int32_t ConfigStatus();
	// 每秒一次，上一次没结束就跳过：没连就连，没登记就登记，到点心跳，到点或被催促时整量拉取。
	// Once per second, skip overlapping runs. Connect and register as needed, send due heartbeats and refresh the full list when due or requested.
	::OI::Coro::Task OnSecondUpdate(time_t iNow);
	const std::string GetIDString() override;

  protected:
	void OnAddSession(::OI::Net::Session* pSession) override;
	void OnDelSession(const ::OI::Net::Session* pSession) override;
	void OnConnectFailed() override;

  private:
	enum class Source
	{
		None,
		Local,
		Registry,
	};
	// 有 Registry.ip 就连 registry。没有就用本地 instances，一份都没有就是不启用。
	// Connect to Registry.ip when set, otherwise use local instances. Disable discovery if neither is configured.
	int32_t EnsureSource();
	// 成功拉取后记下要不要上报本进程地址。
	// After a successful pull, record whether to report this process's address.
	void NoteReport(bool bReport);
	// 同步拉一次，只为了知道要不要上报。调用前要已经连上。
	// Pull synchronously over an existing connection solely to determine whether to report.
	int32_t ProbeReport(const std::string& sName);
	// 读心跳和拉取间隔，打开 OnSecondUpdate。用过注册表才打开。
	// Read heartbeat and refresh intervals and enable OnSecondUpdate only once the registry is in use.
	void Activate();
	// 没连上就去连，然后等到连上或超时。
	// Connect if needed and wait for connection or timeout.
	int32_t Ensure();
	// 按配置地址发起连接。
	// Start connecting to the configured address.
	int32_t Connect();
	// 等到标志为真、连接失败或超时。单线程靠 PollWait 收包，多线程睡在条件变量上。
	// Wait for the flag, connection failure or timeout. Single-threaded mode calls PollWait to receive data. Multithreaded mode waits on a condition variable.
	int32_t WaitFlag(const std::atomic<bool>& bFlag);
	int32_t WaitDone(const std::atomic<bool>& bFlag);
	// 唤醒等在条件变量上的同步调用。
	// Wake synchronous callers waiting on the condition variable.
	void Notify();
	// 起服同步接口用：发一次带调用号的请求。完成回调只调用一次：回包、超时、发送失败或连接关闭。
	// Synchronous startup calls send one request with a call ID. Complete exactly once on reply, timeout, send failure or disconnection.
	template <typename Req>
	void CallRegistry(const Req& stRequest, int64_t iTimeoutMilliseconds,
	    std::function<void(int32_t, typename ::OI::Rpc::RpcProtoId<Req>::Response&)> fnDone);

	// 同步 Publish、PullSync 在这里等连接和回包。
	// Synchronous Publish and PullSync wait here for connection and reply.
	::OI::Thread::Mutex m_stMutex;
	::OI::Thread::MutexCond m_stCondition;
	// 保护连接状态切换。持有时不发包、不关会话、不调回调。
	// Protect connection state transitions. Never send, close sessions or invoke callbacks while holding this lock.
	::OI::Thread::Mutex m_stStateMutex;
	::OI::Thread::Mutex m_stPublishMutex;
	std::atomic<bool> m_bConnected;
	std::atomic<bool> m_bConnecting;
	// 最近一次连接失败。
	// Most recent connection failure.
	std::atomic<bool> m_bFailed;
	std::atomic<sid_t> m_iSessionId;
	bool m_bAddressReady;

	// 只在启动时追加。注册连接由进程共享，租约和接管状态属于各自的管理器。
	// Append only during startup. The process shares the registry connection, while each manager owns its lease and takeover state.
	struct Publication
	{
		ServiceInstance stService;
		std::string sManager;
		sid_t iRegisteredSession = INVALID_SID;
		bool bLost = false;
		bool bLegacyName = false;
	};
	std::vector<Publication> m_vPublications; // 由 m_stStateMutex 保护。 / Protected by m_stStateMutex.
	int32_t RegisterService(Publication& stPublication);
	::OI::Coro::Task RenewServices(sid_t iSessionIdLocal);

	std::atomic<bool> m_bActive;
	// 有新名字要拉，下一次 OnSecondUpdate 不等 pull_ms。
	// Pull a newly requested name on the next OnSecondUpdate without waiting for pull_ms.
	std::atomic<bool> m_bPullWanted;
	// 刚连上，下一次 OnSecondUpdate 马上登记和拉取。
	// Immediately register and pull on the next OnSecondUpdate after connecting.
	std::atomic<bool> m_bRefresh;
	// Activate 写完再打开 m_bActive，之后只读。
	// Activate finishes writing before setting m_bActive. Read-only thereafter.
	int32_t m_iHeartbeatMilliseconds;
	int32_t m_iPullMilliseconds;
	// 只在 OnSecondUpdate 里读写，同一时刻只有一条在跑。
	// Access only inside OnSecondUpdate. Only one invocation runs at a time.
	int64_t m_iNextHeartbeatMilliseconds;
	int64_t m_iNextPullMilliseconds;
	Source m_eSource = Source::None;
	std::atomic<bool> m_bSourceReady{false};
	int32_t m_iSourceStatus = OI_OK;
	// 拉到过回包之后，m_bReport 才有效。
	// m_bReport becomes valid only after receiving a pull reply.
	std::atomic<bool> m_bReportKnown;
	std::atomic<bool> m_bReport;
	StaticRegistry m_stStatic;
};

}
}
