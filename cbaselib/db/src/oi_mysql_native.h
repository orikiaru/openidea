#pragma once
#include "oi_db_driver.h"

namespace OI::Mysql
{
// MySQL 专用内部入口。脚本回归通过原生会话执行文本命令，并用二进制协议读取 FLOAT 等列。
class NativeConnection : public Db::Connection
{
  public:
	virtual int32_t ExecuteText(std::string_view sSql, Db::Result& stResult, Db::Error& stError) = 0;
	virtual int32_t ReadProcedure(const Db::BoundSql& stSql, Db::Result& stResult, Db::Error& stError) = 0;
	virtual int32_t ReadTableImage(const Db::BoundSql& stSql, Db::Result& stResult, Db::Error& stError) = 0;
};
}
