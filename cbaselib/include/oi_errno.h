#pragma once
#include <stdint.h>

// 框架错误码。0 成功，负数失败。正数留给系统 errno 和业务。
// Framework status codes use zero for success and negative values for failure. Positive values are reserved for system errno and application codes.

enum OI_ERR
{
	OI_OK = 0,
	OI_ERR_FAIL = -1,    // 发送失败或解包失败 / Send or decode failed
	OI_ERR_TIMEOUT = -2, // 已经发出之后超时 / Timed out after sending
	OI_ERR_CONNECT = -3, // 连接失败，或连接断开 / Connection failed or was lost
	OI_ERR_BUSY = -5,    // 等待队列达到容量上限 / Wait queue full
	OI_ERR_EXIST = -4,   // 已被占用，例如同名同 id 的服务已经在线 / Already in use, e.g. an online service with the same name and ID
	OI_ERR_INVALID_ARGUMENT = -6,
	OI_ERR_NOT_FOUND = -7,
	OI_ERR_REDIS = -8,           // Redis 服务端返回错误，原生回执保留错误文本 / Redis server error. The native reply preserves the error text
	OI_ERR_REDIS_WRONGTYPE = -9, // key 的 Redis 数据类型不匹配 / Redis key type mismatch
	OI_ERR_PROTOCOL = -10,       // 回执形状不符合命令约定 / Reply shape does not match the command
	OI_ERR_DECODE = -11,         // 值不能反序列化为指定 rpcdata / Cannot decode the value as the requested rpcdata type
	OI_ERR_ENCODE = -12,
	OI_ERR_WRONG_THREAD = -13, // 单线程接口从非 poll 线程调用 / Single-threaded API called outside the poll thread
	OI_ERR_SOCKET = -14,       // 创建套接字失败，系统原因保留在日志 / Socket creation failed. See the log for the system error
	OI_ERR_BIND = -15,         // 绑定本地地址失败 / Failed to bind the local address
	OI_ERR_LISTEN = -16,       // 启动监听失败 / Failed to start listening
	OI_ERR_CANCELLED = -17,
	OI_ERR_DB = -18,               // 数据库拒绝语句，原生错误号和 SQLSTATE 见数据库错误详情。 / Statement rejected. See the database error for the native code and SQLSTATE.
	OI_ERR_DB_AFFECTED_ROWS = -19, // 事务步骤的实际影响行数与业务预期不符。 / Actual and expected affected row counts differ for a transaction step.
};

#define NET_PARSER_ERR_BEGIN (-10000)

enum PARSER_ERR_ENUM
{
	PARSER_ERR_SUCCESS = 0,
	PARSER_ERR_UNFINISH = NET_PARSER_ERR_BEGIN,
	PARSER_ERR_PROTOCOL_TYPE,
	PARSER_ERR_PROTOCOL_SIZE,
	PARSER_ERR_OTHER,
};

#define SESSION_MANAGER_ERR_BEGIN (-20000)
enum
{
	SESSION_MANAGER_NORMAL_CLOSE = SESSION_MANAGER_ERR_BEGIN,
};
