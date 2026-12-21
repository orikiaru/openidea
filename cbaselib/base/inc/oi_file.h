#pragma once
#include <string>
#include "oi_errno.h"

// 路径只做两件事：在不在，以及把中间目录补齐。
// Path helpers check for existence and create missing directories.
namespace OI
{
namespace File
{
// 文件或目录当前是否存在。空路径返回 false。
// Whether a file or directory exists. An empty path returns false.
bool Exists(const std::string& sPath);
// 把路径上缺的目录补齐。成功返回 OI_OK，失败保留系统错误码。
// Create missing directories along the path. Return OI_OK on success or the system error code on failure.
int32_t MakeDirs(const std::string& sPath);
}
}
