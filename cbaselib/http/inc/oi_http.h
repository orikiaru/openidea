#pragma once
#include <coroutine>
#include <cstdint>
#include "oi_http_message.h"
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace OI
{
namespace Http
{

// 一次请求。co_await 挂起，poll 线程上收完再 Schedule 回来，不在回调里 resume。
// One request. co_await suspends until the poll thread schedules completion after receipt. The callback never resumes it directly.
class Call
{
	friend class Client;

  public:
	struct Request;

  private:
	// 这一次请求的路径、正文和完成门。await 期间必须还活着。
	// Keep the request path, body and completion gate alive throughout the await.
	std::shared_ptr<Request> m_pRequest;
	explicit Call(std::shared_ptr<Request> pRequest);

  public:
	Call(Call&& stOther) noexcept;
	Call(const Call&) = delete;
	Call& operator=(const Call&) = delete;
	~Call();
	bool await_ready() const noexcept
	{
		return false;
	}
	// 返回 false 表示结果已经写好，调用方不挂起。完成方只在门已经是挂起时 Schedule。
	// False means the result is already available and the caller continues. The producer schedules only a suspended waiter.
	bool await_suspend(std::coroutine_handle<> stHandle);
	Response await_resume();
};

struct TlsOptions
{
	std::string sCaFile; // 留空使用系统信任根，也可指定 PEM 格式 CA 文件。 / Use system trust roots by default or specify a PEM CA file.
};

struct ClientOptions
{
	int32_t iTimeoutMilliseconds = 5000;
	std::string sCaFile;
};

// 绑定的客户端仅保存请求默认值。连接由进程共享的连接池持有。
// A bound client holds only request defaults. Connections belong to the process-wide pool.
class Client
{
	std::string m_sHost;
	int32_t m_iPort;
	ClientOptions m_stOptions;
	std::optional<std::string> m_stUnixPath;
	bool m_bHttps;
	bool m_bReuse;
	Call Build(const Request& stRequest, std::string_view sPath) const;

  public:
	// Linux 文件系统套接字。仅使用可信路径。Host 表示 HTTP 请求的目标主机，不用于拨号。
	// Linux filesystem socket. Only use trusted paths. Host is the HTTP authority, never a dial target.
	static Client Unix(const std::string& sSocketPath, const std::string& sHost = "localhost", int32_t iTimeoutMilliseconds = 5000, bool bReuse = true);
	static Call GetUrl(std::string_view sUrl, const ClientOptions& stOptions = {});
	static Call DeleteUrl(std::string_view sUrl, const ClientOptions& stOptions = {});
	static Call PostUrl(std::string_view sUrl, const std::string& sBody, const std::string& sContentType, const ClientOptions& stOptions = {});
	static Call SendUrl(std::string_view sUrl, const Request& stRequest, const ClientOptions& stOptions = {});
	Client(const std::string& sHost, int32_t iPort, int32_t iTimeoutMilliseconds = 5000, bool bReuse = true);
	Client(const std::string& sHost, int32_t iPort, const TlsOptions& stTls, int32_t iTimeoutMilliseconds = 5000, bool bReuse = true);

	Call Send(const Request& stRequest);

	// 发 GET。查询参数按百分号编码。
	// Send a GET with percent-encoded query parameters.
	Call Get(const std::string& sPath, const std::vector<std::pair<std::string, std::string>>& vQuery = {});
	// 发无正文的 DELETE。查询参数与 GET 一样按百分号编码。
	// Send a bodyless DELETE with query parameters encoded as for GET.
	Call Delete(const std::string& sPath, const std::vector<std::pair<std::string, std::string>>& vQuery = {});
	// 发 POST。正文按字节送出，Content-Type 用调用方给的。
	// Send the POST body as bytes with the caller's Content-Type.
	Call Post(const std::string& sPath, const std::string& sBody, const std::string& sContentType);
};

}
}
